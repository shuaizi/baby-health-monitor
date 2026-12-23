"""Check the Python bridge wire format and HTTPS behavior without network access."""

import base64
import http.client
import math
from pathlib import Path
import struct
import sys
import unittest
from unittest.mock import patch

from test_remote_write import decode_snappy, protobuf_fields


BRIDGE_DIR = Path(__file__).resolve().parents[2] / "monitoring" / "ble-bridge"
if str(BRIDGE_DIR) not in sys.path:
    sys.path.insert(0, str(BRIDGE_DIR))
import remote_write  # noqa: E402


URL = "https://prometheus-test.grafana.net/api/prom/push"
JOB, INSTANCE = "baby-health-monitor", "esp32s3-01"
TS = 1790769600123
USER, TOKEN = "123", "synthetic-value"


class BridgeRemoteWriteTests(unittest.TestCase):
    def test_replay_groups_metrics_preserving_times_and_missing_values(self):
        rows = [
            (TS, {"baby_sensor_online": 1, "baby_temperature_celsius": -1.25}),
            (TS + 60000, {"baby_sensor_online": 0, "baby_temperature_celsius": math.nan}),
            (TS + 120000, {"baby_sensor_online": 1, "baby_voc_ug_m3": 42}),
        ]
        body = remote_write.encode_write(rows, JOB, INSTANCE)
        # Reuse the firmware tests' independent raw Snappy and protobuf decoders.
        actual = {}
        for number, wire, message in protobuf_fields(decode_snappy(body)):
            self.assertEqual((number, wire), (1, 2))
            labels, points = [], []
            for n, w, data in protobuf_fields(message):
                self.assertEqual(w, 2)
                fields = protobuf_fields(data)
                if n == 1:
                    self.assertEqual([(i, t) for i, t, _ in fields], [(1, 2), (2, 2)])
                    labels.append(tuple(value.decode() for _, _, value in fields))
                else:
                    self.assertEqual(n, 2)
                    self.assertEqual([(i, t) for i, t, _ in fields], [(1, 1), (2, 0)])
                    points.append((fields[1][2], fields[0][2]))
            name = labels[0][1]
            self.assertEqual(labels, [("__name__", name), ("instance", INSTANCE), ("job", JOB)])
            self.assertNotIn(name, actual)
            actual[name] = points
        self.assertEqual(actual, {
            "baby_sensor_online": [(ts, struct.pack("<d", row["baby_sensor_online"])) for ts, row in rows],
            "baby_temperature_celsius": [
                (TS, struct.pack("<d", -1.25)),
                (TS + 60000, struct.pack("<Q", 0x7FF8000000000000)),
            ],
            "baby_voc_ug_m3": [(TS + 120000, struct.pack("<d", 42))],
        })

    def test_snappy_length_boundaries(self):
        for size in (1, 60, 61, 256, 257, 65536, 65537):
            data = b"x" * size
            self.assertEqual(decode_snappy(remote_write._snappy_literal(data)), data)

    def test_invalid_snapshots_are_not_sent(self):
        point = {"baby_ble_connected": 1}
        for rows in ([], [(TS, {})], [(TS, {"1bad": 1})], [(0, point)], [(2**63, point)],
                     [(TS, point), (TS, point)], [(TS, point), (TS - 1, point)]):
            with self.subTest(rows=rows), self.assertRaises(ValueError):
                remote_write.encode_write(rows, JOB, INSTANCE)

    def test_only_grafana_push_endpoints_and_valid_credentials_and_labels(self):
        for url in (URL.replace("https:", "http:"), URL.removesuffix("/push"), URL + "?token=x",
                    URL + "#fragment", URL + "/", URL + "\n", URL.replace("://", "://user@"),
                    URL.replace(".net/", ".net:443/"), URL.replace(".net/", ".net.other.invalid/"),
                    URL.replace("prometheus-test.", ""), URL.replace("prometheus-test.", "a..")):
            with self.subTest(url=url), self.assertRaises(ValueError):
                remote_write.RemoteWriter(url, USER, TOKEN, JOB, INSTANCE)
        for args in (("notnumeric", TOKEN, JOB, INSTANCE), (USER, "", JOB, INSTANCE),
                     (USER, TOKEN + "\n", JOB, INSTANCE), (USER, TOKEN, "a" * 64, INSTANCE),
                     (USER, TOKEN, JOB, "two words")):
            with self.assertRaises(ValueError) as exc:
                remote_write.RemoteWriter(URL, *args)
            self.assertNotIn(TOKEN, str(exc.exception))

    @patch("remote_write.http.client.HTTPSConnection")
    def test_headers_no_redirects_and_no_internal_retries(self, connect):
        writer = remote_write.RemoteWriter(URL, USER, TOKEN, JOB, INSTANCE)
        self.assertNotIn(TOKEN, repr(writer))
        rows = [(TS, {"baby_voc_ug_m3": 4})]
        for status in (204, 302, 401, 429, 503):
            connect.reset_mock()
            conn = connect.return_value
            response = conn.getresponse.return_value.__enter__.return_value
            response.status = status
            self.assertEqual(writer.send(rows), status)
            connect.assert_called_once_with("prometheus-test.grafana.net", timeout=10)
            conn.set_debuglevel.assert_called_once_with(0)
            conn.request.assert_called_once()
            args, kwargs = conn.request.call_args
            self.assertEqual(args, ("POST", "/api/prom/push"))
            self.assertEqual(kwargs["body"], remote_write.encode_write(rows, JOB, INSTANCE))
            headers = kwargs["headers"]
            self.assertEqual(headers["Content-Type"], "application/x-protobuf")
            self.assertEqual(headers["Content-Encoding"], "snappy")
            self.assertEqual(headers["X-Prometheus-Remote-Write-Version"], "0.1.0")
            self.assertIn("/", headers["User-Agent"])
            self.assertEqual(headers["Authorization"], "Basic " + base64.b64encode(
                f"{USER}:{TOKEN}".encode()).decode())
            response.read.assert_not_called()
            conn.close.assert_called_once()

    @patch("remote_write.http.client.HTTPSConnection")
    def test_network_errors_redacted_and_connections_closed(self, connect):
        writer = remote_write.RemoteWriter(URL, USER, TOKEN, JOB, INSTANCE)
        for failure in (TimeoutError(TOKEN), OSError(TOKEN), http.client.BadStatusLine(TOKEN)):
            connect.reset_mock()
            conn = connect.return_value
            conn.getresponse.side_effect = failure
            with self.assertRaises(OSError) as exc:
                writer.send([(TS, {"baby_ble_connected": 1})])
            self.assertNotIn(TOKEN, str(exc.exception))
            conn.close.assert_called_once()
            conn.request.assert_called_once()
