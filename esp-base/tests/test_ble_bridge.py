"""Unit tests for the laptop BLE bridge decoder, Prometheus exporter, and HTTP endpoints."""

from __future__ import annotations

import asyncio
import json
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import sys
import tempfile
from types import SimpleNamespace
import unittest
from unittest.mock import AsyncMock, MagicMock, patch


TEST_DIR = Path(__file__).resolve().parent
REPO_ROOT = TEST_DIR.parent.parent
BRIDGE_DIR = REPO_ROOT / "monitoring" / "ble-bridge"
if str(BRIDGE_DIR) not in sys.path:
    sys.path.insert(0, str(BRIDGE_DIR))

import ble_payload  # noqa: E402
import bridge  # noqa: E402


CANONICAL_V1_VECTOR = bytes(
    [
        0x01,  # version = 1
        0x03,  # online | valid
        0x34,
        0x12,  # sequence = 0x1234
        0x12,
        0x00,  # voc = 18
        0x07,
        0x00,  # hcho = 7
        0x67,
        0x02,  # eco2 = 615
        0x28,
        0x0A,  # raw temp = 26.00 C
        0x88,
        0x13,  # raw humidity = 50.00%
        0xC4,
        0x09,  # compensated temp = 25.00 C
        0xBA,
        0x14,  # compensated humidity = 53.06%
    ]
)


class BleTargetTests(unittest.TestCase):
    def test_service_and_prefix_required_unless_explicit_device(self) -> None:
        service = [ble_payload.BLE_SERVICE_UUID.upper()]

        def matches(name, uuids=service, target=None):
            return bridge._matches_target(
                name, "AA:01", uuids, target_device=target, name_prefix="Nursery"
            )

        self.assertTrue(matches("Nursery-1234"))
        self.assertFalse(matches("Office-1234"))
        self.assertFalse(matches(None))
        self.assertFalse(matches("Nursery-1234", []))
        self.assertTrue(matches("Office-1234", target="office-1234"))
        self.assertTrue(matches(None, target="aa:01"))
        self.assertFalse(matches("Nursery-1234", target="AA:02"))
        self.assertFalse(matches("Office-1234", [], target="AA:01"))

    def test_ambiguous_scan_then_reconnect_only_to_first_connected_address(self) -> None:
        # Simulate two boards sharing a name. Do not connect to either until
        # the scan is unambiguous; subsequent scans must stick to its address.
        async def simulate():
            stop = asyncio.Event()
            adv = SimpleNamespace(local_name="Nursery", service_uuids=[ble_payload.BLE_SERVICE_UUID])
            a = (SimpleNamespace(address="AA:01"), adv)
            b = (SimpleNamespace(address="AA:02"), adv)
            both = {"b": b, "a": a}
            scanner = SimpleNamespace(discover=AsyncMock(side_effect=[both, {"a": a}, both]))
            attempts = []

            def client(device, disconnected_callback):
                attempts.append(device.address)
                context = MagicMock()
                session = context.__aenter__.return_value
                session.read_gatt_char = AsyncMock(return_value=CANONICAL_V1_VECTOR)
                session.stop_notify = AsyncMock()

                async def subscribe(*args):
                    if len(attempts) == 1:
                        disconnected_callback(session)
                    else:
                        stop.set()

                session.start_notify = subscribe
                return context

            fake_bleak = SimpleNamespace(BleakScanner=scanner, BleakClient=client)
            state = ble_payload.BridgeState()
            with patch.dict(sys.modules, bleak=fake_bleak), patch.object(
                bridge, "_sleep_or_stop", AsyncMock(side_effect=[None])
            ) as retry, patch("builtins.print"):
                await bridge.run_ble_loop(
                    state, stop, name_prefix="Nursery", target_device=None,
                    scan_timeout=1, csv_recorder=None,
                )
                retry.assert_awaited_once()
            self.assertEqual(attempts, ["AA:01", "AA:01"])
            self.assertEqual(state.snapshot()["reconnects_total"], 1)

        asyncio.run(simulate())

    def test_reconnect_discards_latest_but_preserves_history_and_loss_counters(self) -> None:
        state = ble_payload.BridgeState()
        state.set_connected(True, "Nursery", "AA:01")
        state.record_payload(CANONICAL_V1_VECTOR)
        state.set_connected(False)
        state.set_connected(True, "Nursery", "aa:01")
        waiting = state.snapshot()
        self.assertIsNone(waiting["latest"])
        self.assertTrue(waiting["stale"])
        self.assertEqual(len(waiting["history"]), 1)
        self.assertIn("baby_sensor_online NaN\n", state.render_prometheus_metrics())

        frame = bytearray(CANONICAL_V1_VECTOR)
        frame[2:4] = (3).to_bytes(2, "little")
        state.record_payload(frame, count_sequence=False)
        frame[2:4] = (6).to_bytes(2, "little")
        state.record_payload(frame)
        self.assertEqual(state.snapshot()["packets_lost_total"], 2)

        # Even an identically named replacement cannot inherit old readings.
        state.set_connected(False)
        state.set_connected(True, "Nursery", "AA:02")
        changed = state.snapshot()
        self.assertEqual(changed["history"], [])
        for key in ("latest", "sample_age_seconds", "last_updated_unix"):
            self.assertIsNone(changed[key])
        self.assertIn("baby_voc_ug_m3 NaN\n", state.render_prometheus_metrics())
        state.record_payload(CANONICAL_V1_VECTOR)
        self.assertEqual(state.snapshot()["packets_lost_total"], 2)
        self.assertEqual(state.snapshot()["packets_received_total"], 4)


class BleBridgePayloadTests(unittest.TestCase):
    def test_canonical_vector_matches_firmware_encoder(self) -> None:
        m = ble_payload.decode_ble_payload(CANONICAL_V1_VECTOR)
        self.assertEqual(m.version, 1)
        self.assertTrue(m.sensor_online)
        self.assertTrue(m.reading_valid)
        self.assertFalse(m.legacy_tvoc301)
        self.assertEqual(m.sequence, 0x1234)
        self.assertEqual(m.voc_ug_m3, 18)
        self.assertEqual(m.hcho_ug_m3, 7)
        self.assertEqual(m.eco2_ppm, 615)
        self.assertEqual(m.temperature_raw_c, 26.0)
        self.assertEqual(m.humidity_raw_percent, 50.0)
        self.assertEqual(m.temperature_c, 25.0)
        self.assertEqual(m.humidity_percent, 53.06)

    def test_c_encoder_and_python_decoder_roundtrip(self) -> None:
        compiler = shlex.split(os.environ.get("CC", "cc"))
        if not compiler or shutil.which(compiler[0]) is None:
            self.skipTest("A host C compiler is required")
        c_prog = r"""
        #include <stdio.h>
        #include "ble_payload.h"
        int main(void) {
            ble_raw_reading_t raw = {
                .voc_ug_m3 = 142, .hcho_ug_m3 = 19, .eco2_ppm = 935,
                .temperature_c = -3.45f, .humidity_percent = 67.89f,
            };
            ble_measurement_t m;
            uint8_t out[BLE_PAYLOAD_SIZE];
            ble_measurement_build(&raw, true, 150, &m);
            ble_payload_encode(&m, 999, out);
            fwrite(out, 1, sizeof(out), stdout);
            return 0;
        }
        """
        with tempfile.TemporaryDirectory(prefix="ble-roundtrip-") as tmp:
            c_path = Path(tmp) / "emit.c"
            bin_path = Path(tmp) / "emit"
            c_path.write_text(c_prog, encoding="utf-8")
            comp = subprocess.run(
                compiler
                + [
                    "-std=c11",
                    "-Wall",
                    "-Wextra",
                    "-Werror",
                    "-I",
                    str(TEST_DIR.parent / "main"),
                    str(c_path),
                    str(TEST_DIR.parent / "main" / "ble_payload.c"),
                    str(TEST_DIR.parent / "main" / "climate_compensation.c"),
                    "-lm",
                    "-o",
                    str(bin_path),
                ],
                capture_output=True,
                text=True,
                timeout=30,
            )
            self.assertEqual(comp.returncode, 0, comp.stderr)
            raw_bytes = subprocess.check_output([str(bin_path)], timeout=5)
            decoded = ble_payload.decode_ble_payload(raw_bytes)
            self.assertEqual(decoded.sequence, 999)
            self.assertEqual(decoded.voc_ug_m3, 142)
            self.assertEqual(decoded.hcho_ug_m3, 19)
            self.assertEqual(decoded.eco2_ppm, 935)
            self.assertAlmostEqual(decoded.temperature_raw_c, -3.45, places=2)
            self.assertAlmostEqual(decoded.temperature_c, -4.95, places=2)
            self.assertGreater(decoded.humidity_percent, decoded.humidity_raw_percent)

    def test_rejects_wrong_length_or_version(self) -> None:
        with self.assertRaises(ValueError):
            ble_payload.decode_ble_payload(b"\x01\x03\x00")
        bad_version = bytearray(CANONICAL_V1_VECTOR)
        bad_version[0] = 2
        with self.assertRaises(ValueError):
            ble_payload.decode_ble_payload(bad_version)

    def test_sequence_loss_and_wraparound(self) -> None:
        self.assertEqual(ble_payload.sequence_lost_count(None, 10), 0)
        self.assertEqual(ble_payload.sequence_lost_count(10, 10), 0)
        self.assertEqual(ble_payload.sequence_lost_count(10, 11), 0)
        self.assertEqual(ble_payload.sequence_lost_count(10, 14), 3)
        self.assertEqual(ble_payload.sequence_lost_count(0xFFFF, 0x0000), 0)
        self.assertEqual(ble_payload.sequence_lost_count(0xFFFE, 0x0001), 2)
        # Reboot/reset jump backwards does not fabricate 65k lost packets.
        self.assertEqual(ble_payload.sequence_lost_count(500, 1), 0)

    def test_max_interval_remains_fresh_between_alloy_scrapes(self) -> None:
        state = ble_payload.BridgeState()
        self.assertEqual(state.stale_after_seconds, bridge.parse_args([]).stale_seconds)
        self.assertEqual(state.stale_after_seconds, 120)
        state.set_connected(True)
        for sent in (0, 60, 120):
            state.record_payload(CANONICAL_V1_VECTOR, now_monotonic=sent)
            # A 60s Alloy scrape cycle, offset by 45s, used to see only NaNs.
            self.assertFalse(state.snapshot(sent + 45)["stale"])
            metrics = state.render_prometheus_metrics(sent + 45)
            self.assertIn("baby_sensor_online 1\n", metrics)
            self.assertIn("baby_voc_ug_m3 18\n", metrics)
        self.assertTrue(state.snapshot(240)["stale"])
        self.assertIn("baby_sensor_online NaN\n", state.render_prometheus_metrics(240))

    def test_disconnect_invalidates_metrics_immediately_but_keeps_age(self) -> None:
        state = ble_payload.BridgeState()
        state.set_connected(True)
        state.record_payload(CANONICAL_V1_VECTOR, now_monotonic=0)
        state.set_connected(False)
        self.assertTrue(state.snapshot(1)["stale"])
        metrics = state.render_prometheus_metrics(1)
        self.assertIn("baby_ble_connected 0\n", metrics)
        self.assertIn("baby_sensor_online NaN\n", metrics)
        self.assertIn("baby_voc_ug_m3 NaN\n", metrics)
        self.assertIn("baby_ble_sample_age_seconds 1\n", metrics)

    def test_metrics_staleness_and_reconnect_counters(self) -> None:
        state = ble_payload.BridgeState(stale_after_seconds=30.0)
        initial_text = state.render_prometheus_metrics(now_monotonic=100.0)
        self.assertIn("baby_ble_connected 0\n", initial_text)
        self.assertIn("baby_voc_ug_m3 NaN\n", initial_text)
        self.assertIn("baby_sensor_online NaN\n", initial_text)

        state.set_connected(True, device_name="BabyHealth-A1B2")
        state.record_payload(CANONICAL_V1_VECTOR, now_monotonic=105.0, now_unix=1700000005.0)

        # Simulate 2 dropped packets (0x1234 -> 0x1237)
        pkt2 = bytearray(CANONICAL_V1_VECTOR)
        pkt2[2], pkt2[3] = 0x37, 0x12
        state.record_payload(pkt2, now_monotonic=110.0, now_unix=1700000010.0)

        fresh_text = state.render_prometheus_metrics(now_monotonic=120.0)
        self.assertIn("baby_ble_connected 1\n", fresh_text)
        self.assertIn("baby_sensor_online 1\n", fresh_text)
        self.assertIn("baby_voc_ug_m3 18\n", fresh_text)
        self.assertIn("baby_hcho_ug_m3 7\n", fresh_text)
        self.assertIn("baby_eco2_ppm 615\n", fresh_text)
        self.assertIn("baby_temperature_celsius 25\n", fresh_text)
        self.assertIn("baby_humidity_percent 53.06\n", fresh_text)
        self.assertIn("baby_temperature_raw_celsius 26\n", fresh_text)
        self.assertIn("baby_humidity_raw_percent 50\n", fresh_text)
        self.assertIn("baby_ble_sample_age_seconds 10\n", fresh_text)
        self.assertIn("baby_ble_packets_received_total 2\n", fresh_text)
        self.assertIn("baby_ble_packets_lost_total 2\n", fresh_text)

        # Past 30s staleness window: measurements and sensor_online become NaN.
        stale_text = state.render_prometheus_metrics(now_monotonic=141.0)
        self.assertIn("baby_voc_ug_m3 NaN\n", stale_text)
        self.assertIn("baby_temperature_celsius NaN\n", stale_text)
        self.assertIn("baby_sensor_online NaN\n", stale_text)
        self.assertIn("baby_ble_packets_lost_total 2\n", stale_text)

        # Reconnect resets sequence baseline so rebooted sequence=1 adds 0 loss.
        state.set_connected(False)
        state.set_connected(True, device_name="BabyHealth-A1B2")
        pkt_reboot = bytearray(CANONICAL_V1_VECTOR)
        pkt_reboot[2], pkt_reboot[3] = 0x01, 0x00
        state.record_payload(pkt_reboot, now_monotonic=150.0, now_unix=1700000050.0)
        after_reconnect = state.render_prometheus_metrics(now_monotonic=151.0)
        self.assertIn("baby_ble_reconnects_total 1\n", after_reconnect)
        self.assertIn("baby_ble_packets_lost_total 2\n", after_reconnect)

    def test_http_endpoints_and_csv_recorder(self) -> None:
        state = ble_payload.BridgeState(stale_after_seconds=30.0)
        state.set_connected(True, device_name="BabyHealth-CAFE")
        m = state.record_payload(CANONICAL_V1_VECTOR)

        with tempfile.TemporaryDirectory(prefix="ble-http-") as tmp:
            csv_path = Path(tmp) / "readings.csv"
            recorder = bridge.CsvRecorder(csv_path)
            recorder.write(m, "BabyHealth-CAFE")
            lines = csv_path.read_text(encoding="utf-8").strip().splitlines()
            self.assertEqual(len(lines), 2)
            self.assertIn("BabyHealth-CAFE", lines[1])

        status, ctype, body = bridge.dispatch_http_get(state, "/")
        self.assertEqual(int(status), 200)
        self.assertIn("text/html", ctype)
        self.assertIn("Baby Health Monitor", body.decode("utf-8"))

        status, ctype, body = bridge.dispatch_http_get(state, "/api/latest?ts=1")
        self.assertEqual(int(status), 200)
        self.assertIn("application/json", ctype)
        snap = json.loads(body.decode("utf-8"))
        self.assertTrue(snap["connected"])
        self.assertEqual(snap["device_name"], "BabyHealth-CAFE")
        self.assertEqual(snap["latest"]["voc_ug_m3"], 18)

        status, ctype, body = bridge.dispatch_http_get(state, "/metrics")
        self.assertEqual(int(status), 200)
        self.assertIn("text/plain; version=0.0.4", ctype)
        self.assertIn("baby_voc_ug_m3 18\n", body.decode("utf-8"))

        status, _, _ = bridge.dispatch_http_get(state, "/nonexistent")
        self.assertEqual(int(status), 404)


if __name__ == "__main__":
    unittest.main()
