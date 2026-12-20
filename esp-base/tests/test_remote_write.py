"""Decode production remote_write output independently with Python stdlib only.

Requires a host C compiler; does not use credentials, network, hardware or any
third-party Snappy/protobuf implementation. The decoder checks the actual wire
format rather than sharing encoder helpers or its size calculations.
"""

import math
import os
from pathlib import Path
import re
import shlex
import shutil
import struct
import subprocess
import tempfile
import unittest


TEST_DIR = Path(__file__).resolve().parent
TIMESTAMP_MS = 1790769600123


def read_varint(data, offset):
    value = 0
    for shift in range(0, 70, 7):
        if offset >= len(data):
            raise ValueError("truncated varint")
        byte = data[offset]
        offset += 1
        value |= (byte & 127) << shift
        if byte < 128:
            if value >= 2**64:
                raise ValueError("varint overflow")
            return value, offset
    raise ValueError("overlong varint")


def decode_snappy(data):
    """Decode the raw Snappy block format, including all three copy tags."""
    expected_size, offset = read_varint(data, 0)
    if expected_size > 2**32 - 1:
        raise ValueError("invalid Snappy size")
    output = bytearray()
    while offset < len(data):
        tag = data[offset]
        offset += 1
        kind = tag & 3
        if kind == 0:
            length = tag >> 2
            if length < 60:
                length += 1
            else:
                width = length - 59
                if offset + width > len(data):
                    raise ValueError("truncated literal length")
                length = int.from_bytes(data[offset:offset + width], "little") + 1
                offset += width
            if offset + length > len(data):
                raise ValueError("truncated literal")
            output.extend(data[offset:offset + length])
            offset += length
        else:
            width = {1: 1, 2: 2, 3: 4}[kind]
            if offset + width > len(data):
                raise ValueError("truncated copy offset")
            distance = int.from_bytes(data[offset:offset + width], "little")
            offset += width
            if kind == 1:
                distance |= (tag & 0xe0) << 3
                length = 4 + ((tag >> 2) & 7)
            else:
                length = 1 + (tag >> 2)
            if distance == 0 or distance > len(output):
                raise ValueError("invalid copy offset")
            for _ in range(length):
                output.append(output[-distance])
        if len(output) > expected_size:
            raise ValueError("Snappy decompression overflow")
    if len(output) != expected_size:
        raise ValueError("Snappy decompression length mismatch")
    return bytes(output)


def protobuf_fields(data):
    offset = 0
    fields = []
    while offset < len(data):
        tag, offset = read_varint(data, offset)
        number, wire = tag >> 3, tag & 7
        if number == 0:
            raise ValueError("zero protobuf field")
        if wire == 0:
            value, offset = read_varint(data, offset)
        elif wire == 1:
            if offset + 8 > len(data):
                raise ValueError("truncated fixed64")
            value = data[offset:offset + 8]
            offset += 8
        elif wire == 2:
            length, offset = read_varint(data, offset)
            if offset + length > len(data):
                raise ValueError("truncated protobuf message")
            value = data[offset:offset + length]
            offset += length
        else:
            raise ValueError(f"unexpected wire type {wire}")
        fields.append((number, wire, value))
    return fields


class RemoteWriteTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        compiler = shlex.split(os.environ.get("CC", "cc"))
        if not compiler or shutil.which(compiler[0]) is None:
            raise unittest.SkipTest("A host C compiler is required")
        cls.temp_dir = tempfile.TemporaryDirectory(prefix="remote-write-tests-")
        cls.addClassCleanup(cls.temp_dir.cleanup)
        cls.binary = Path(cls.temp_dir.name) / "remote_write_test"
        result = subprocess.run(
            compiler + [
                "-std=c11", "-Wall", "-Wextra", "-Werror",
                "-DCONFIG_BABY_HEALTH_NETWORK_MONITOR_ENABLED=1",
                "-I", str(TEST_DIR / "prometheus_mocks"),
                str(TEST_DIR / "remote_write_host_test.c"),
                str(TEST_DIR.parent / "main" / "remote_write.c"),
                str(TEST_DIR.parent / "main" / "climate_compensation.c"),
                "-o", str(cls.binary),
            ], capture_output=True, text=True, timeout=30,
        )
        if result.returncode:
            raise RuntimeError("remote_write host compilation failed:\n" + result.stderr)

    def run_scenario(self, *args):
        result = subprocess.run([str(self.binary), *map(str, args)],
                                capture_output=True, timeout=5)
        self.assertEqual(result.returncode, 0, result.stderr.decode(errors="replace"))
        return result.stdout

    def decode_request(self, compressed):
        series = {}
        for number, wire, message in protobuf_fields(decode_snappy(compressed)):
            self.assertEqual((number, wire), (1, 2))
            labels, samples = [], []
            for number, wire, field in protobuf_fields(message):
                self.assertEqual(wire, 2)
                if number == 1:
                    pair = protobuf_fields(field)
                    self.assertEqual([(n, w) for n, w, _ in pair], [(1, 2), (2, 2)])
                    name, value = (item[2].decode("utf-8") for item in pair)
                    self.assertTrue(name and value)
                    labels.append((name, value))
                elif number == 2:
                    sample = protobuf_fields(field)
                    self.assertEqual([(n, w) for n, w, _ in sample], [(1, 1), (2, 0)])
                    raw_value = sample[0][2]
                    samples.append((struct.unpack("<d", raw_value)[0], sample[1][2], raw_value))
                else:
                    self.fail(f"unexpected TimeSeries field {number}")
            self.assertEqual(labels, sorted(labels))
            self.assertEqual(len(labels), len(dict(labels)))
            self.assertEqual(len(samples), 1)
            key = tuple(labels)
            self.assertNotIn(key, series)
            series[key] = samples[0]
        self.assertTrue(series)
        return series

    def fixture_pair(self, fixture):
        hex_payload, text = self.run_scenario("fixture", fixture).split(b"\n", 1)
        series = self.decode_request(bytes.fromhex(hex_payload.decode()))
        expected = {}
        for line in text.decode().splitlines():
            if line.startswith("#"):
                continue
            match = re.fullmatch(r'(\w+)(?:\{target="(gateway|internet)"\})? (\S+)', line)
            self.assertIsNotNone(match, line)
            name, target, value = match.groups()
            labels = {"__name__": name, "instance": "esp32s3-01", "job": "baby-health-monitor"}
            if target:
                labels["target"] = target
            expected[tuple(sorted(labels.items()))] = float(value)
        self.assertEqual(len(series), 31)
        self.assertEqual(set(series), set(expected))
        for labels, (value, timestamp, bits) in series.items():
            with self.subTest(fixture=fixture, labels=labels):
                self.assertEqual(timestamp, TIMESTAMP_MS)
                text_value = expected[labels]
                if math.isnan(text_value):
                    self.assertTrue(math.isnan(value))
                    self.assertNotEqual(bits, struct.pack("<Q", 0x7ff0000000000002))
                else:
                    self.assertTrue(math.isclose(value, text_value, rel_tol=1e-8), (value, text_value))
        return series

    def test_all_31_series_match_text_exporter(self):
        self.fixture_pair("normal")

    def test_unknown_values_remain_nan_not_zero_or_stale_markers(self):
        self.fixture_pair("unknown")

    def test_failed_probe_values_match_text(self):
        self.fixture_pair("failed")

    def test_stale_probe_values_match_text(self):
        self.fixture_pair("stale")

    def test_maximum_values_and_uint64_to_float64_conversion(self):
        series = self.fixture_pair("maximum")
        for labels, (value, _, _) in series.items():
            if dict(labels)["__name__"].endswith("_total"):
                self.assertEqual(value, float(2**64 - 1))

    def test_float64_sign_precision_and_non_finite_values(self):
        for value in ("0", "-0", "-56.25", "1.2345678901234567", "1e-300", "1e300", "nan", "inf", "-inf"):
            with self.subTest(value=value):
                series = self.decode_request(self.run_scenario("scalar", value, TIMESTAMP_MS))
                self.assertEqual(len(series), 1)
                actual, timestamp, bits = next(iter(series.values()))
                self.assertEqual(timestamp, TIMESTAMP_MS)
                expected = float(value)
                if math.isfinite(expected):
                    self.assertEqual(bits, struct.pack("<d", expected))
                else:
                    self.assertTrue(math.isnan(actual))
                    self.assertEqual(bits, struct.pack("<Q", 0x7ff8000000000000))

    def test_timestamp_varint_boundaries_preserve_milliseconds(self):
        for timestamp in (1, 127, 128, 16383, 16384, TIMESTAMP_MS, 2**63 - 1):
            with self.subTest(timestamp=timestamp):
                series = self.decode_request(self.run_scenario("scalar", "1", timestamp))
                self.assertEqual(next(iter(series.values()))[1], timestamp)

    def test_raw_snappy_literal_length_boundaries(self):
        for size in (1, 59, 60, 61, 127, 128, 255, 256, 257, 65535, 65536, 65537):
            with self.subTest(size=size):
                compressed = self.run_scenario("literal", size)
                self.assertEqual(decode_snappy(compressed), bytes((i * 37 + 11) & 255 for i in range(size)))
                declared, offset = read_varint(compressed, 0)
                self.assertEqual(declared, size)
                self.assertEqual(compressed[offset] & 3, 0)
                expected_tag = ((size - 1) << 2) if size <= 60 else (
                    (59 + ((size - 1).bit_length() + 7) // 8) << 2)
                self.assertEqual(compressed[offset], expected_tag)

    def test_encoder_api_guards_and_every_truncated_buffer_capacity(self):
        self.assertEqual(self.run_scenario("api"), b"ok\n")

    def test_bounded_static_label_validation(self):
        for value in ("a", "esp32s3-01", "baby_health.monitor:1", "a" * 63):
            with self.subTest(value=value):
                self.assertEqual(self.run_scenario("label", value), b"1\n")
        for value in ("", "a" * 64, "with space", "x/y", "x\ny", 'x"y', "温度"):
            with self.subTest(value=value):
                self.assertEqual(self.run_scenario("label", value), b"0\n")

    def test_all_metrics_fit_fixed_buffer_with_maximum_configurable_labels(self):
        payload = self.run_scenario("max_labels")
        self.assertLessEqual(len(payload), 8192)
        series = self.decode_request(payload)
        self.assertEqual(len(series), 31)
        for labels in series:
            self.assertEqual(dict(labels)["job"], "j" * 63)
            self.assertEqual(dict(labels)["instance"], "i" * 63)

    def test_only_expected_https_grafana_push_url_is_accepted(self):
        url = "https://prometheus-prod-18-prod-ap-southeast-0.grafana.net/api/prom/push"
        self.assertEqual(self.run_scenario("url", url), b"1\n")
        for invalid in (
            "", url.replace("https://", "http://"), url.removesuffix("/push"),
            url + "/", url + "?x=1", url + "#fragment", url.replace("https://", "https://user:token@"),
            url.replace(".grafana.net/", ".grafana.net:443/"),
            url.replace(".grafana.net/", ".grafana.net.evil.example/"),
            "https://notgrafana.net/api/prom/push", "https://grafana.net/api/prom/push",
            "https://example.com/api/prom/push", "https://" + "a" * 250 + ".grafana.net/api/prom/push",
        ):
            with self.subTest(url=invalid):
                self.assertEqual(self.run_scenario("url", invalid), b"0\n")

    def test_retry_only_transport_429_and_5xx(self):
        for status in (-1, 0, 100, 200, 201, 204, 299, 301, 302, 307, 308, 400, 401, 403, 404, 408, 429, 499, 500, 503, 599, 600):
            with self.subTest(status=status):
                expected = status == 0 or status == 429 or 500 <= status <= 599
                self.assertEqual(self.run_scenario("policy", status), b"1\n" if expected else b"0\n")

    def test_exponential_retry_backoff_is_capped_without_integer_overflow(self):
        for failures, expected in ((0, 0), (1, 5), (2, 10), (3, 20), (4, 40), (5, 80), (6, 160), (7, 300), (8, 300), (100, 300), (2**32 - 1, 300)):
            with self.subTest(failures=failures):
                self.assertEqual(int(self.run_scenario("backoff", failures)), expected)

    def test_independent_decoder_rejects_framed_and_corrupt_snappy(self):
        for data in (b"", b"\xff\x06\x00\x00sNaPpY", b"\x04\x0cabc", b"\x01\x00ab", b"\x01\x01\x00"):
            with self.subTest(data=data):
                with self.assertRaises(ValueError):
                    decode_snappy(data)


if __name__ == "__main__":
    unittest.main()
