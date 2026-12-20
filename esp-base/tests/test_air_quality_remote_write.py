"""Sensor snapshot parity between HTTP and real Snappy/protobuf encoding."""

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

import test_remote_write as wire_decoder


TEST_DIR = Path(__file__).resolve().parent
SENSOR_NAMES = {
    "baby_voc_ug_m3", "baby_hcho_ug_m3", "baby_eco2_ppm",
    "baby_temperature_celsius", "baby_humidity_percent",
    "baby_temperature_raw_celsius", "baby_humidity_raw_percent",
}
LEGACY_NAMES = {"baby_tvoc_ug_m3", "baby_ch2o_mg_m3", "baby_co2_ppm"}


class AirQualityRemoteWriteTests(unittest.TestCase):
    network_monitor = False

    @classmethod
    def setUpClass(cls):
        compiler = shlex.split(os.environ.get("CC", "cc"))
        if not compiler or shutil.which(compiler[0]) is None:
            raise unittest.SkipTest("A host C compiler is required")
        cls.temp_dir = tempfile.TemporaryDirectory(prefix="air-quality-remote-write-")
        cls.addClassCleanup(cls.temp_dir.cleanup)
        cls.binary = Path(cls.temp_dir.name) / "air_quality_remote_write_test"
        if cls.network_monitor:
            compiler.append("-DCONFIG_BABY_HEALTH_NETWORK_MONITOR_ENABLED=1")
        result = subprocess.run(
            compiler + [
                "-std=c11", "-Wall", "-Wextra", "-Werror",
                "-I", str(TEST_DIR / "prometheus_mocks"),
                str(TEST_DIR / "air_quality_remote_write_host_test.c"),
                str(TEST_DIR.parent / "main" / "remote_write.c"),
                str(TEST_DIR.parent / "main" / "climate_compensation.c"),
                "-o", str(cls.binary),
            ], capture_output=True, text=True, timeout=30,
        )
        if result.returncode:
            raise RuntimeError("Air-quality remote_write compilation failed:\n" + result.stderr)

    def fixture_pair(self, scenario):
        result = subprocess.run([str(self.binary), scenario],
                                capture_output=True, timeout=5)
        self.assertEqual(result.returncode, 0, result.stderr.decode(errors="replace"))
        hex_payload, text = result.stdout.split(b"\n", 1)
        payload = bytes.fromhex(hex_payload.decode())
        self.assertLessEqual(len(payload), 8192)
        series = wire_decoder.RemoteWriteTests.decode_request(self, payload)
        expected = {}
        for line in text.decode().splitlines():
            if line.startswith("#"):
                continue
            match = re.fullmatch(r'(\w+)(?:\{target="(gateway|internet)"\})? (\S+)', line)
            self.assertIsNotNone(match, line)
            name, target, value = match.groups()
            expected[name, target] = float(value)
        names = LEGACY_NAMES if scenario == "legacy" else SENSOR_NAMES
        sensor_keys = {(name, None) for name in names | {"baby_sensor_online"}}
        self.assertEqual(len(series), len(sensor_keys) + (27 if self.network_monitor else 0))
        self.assertEqual(len(expected), len(series))
        actual = {}
        for labels, (value, timestamp, bits) in series.items():
            labels = dict(labels)
            name, target = labels["__name__"], labels.get("target")
            actual[name, target] = value
            self.assertEqual(timestamp, wire_decoder.TIMESTAMP_MS)
            self.assertEqual(labels["job"], "j" * 63 if scenario == "max_labels" else "baby-health-monitor")
            self.assertEqual(labels["instance"], "i" * 63 if scenario == "max_labels" else "esp32s3-01")
            text_value = expected[name, target]
            if math.isnan(text_value):
                self.assertTrue(math.isnan(value))
                self.assertNotEqual(bits, struct.pack("<Q", 0x7ff0000000000002))
            else:
                self.assertTrue(math.isclose(value, text_value, rel_tol=1e-8), (value, text_value))
        self.assertEqual(set(actual), set(expected))
        self.assertEqual({key for key in actual if not key[0].startswith(("baby_wifi_", "baby_network_"))},
                         sensor_keys)
        return actual

    def test_all_samples_and_native_units_match_http(self):
        values = self.fixture_pair("normal")
        self.assertEqual(values["baby_voc_ug_m3", None], 1234)
        self.assertEqual(values["baby_hcho_ug_m3", None], 25)
        self.assertEqual(values["baby_eco2_ppm", None], 54321)
        self.assertAlmostEqual(values["baby_temperature_celsius", None], 27.1, places=5)

    def test_corrected_and_raw_readings_are_exported_together(self):
        values = self.fixture_pair("compensated")
        self.assertAlmostEqual(values["baby_temperature_raw_celsius", None], 27.1, places=5)
        self.assertAlmostEqual(values["baby_temperature_celsius", None], 26.1, places=5)
        self.assertAlmostEqual(values["baby_humidity_raw_percent", None], 30.2, places=5)
        self.assertGreater(values["baby_humidity_percent", None], values["baby_humidity_raw_percent", None])

    def test_legacy_sensor_metrics_match_http(self):
        values = self.fixture_pair("legacy")
        self.assertEqual(values["baby_tvoc_ug_m3", None], 1.234)
        self.assertEqual(values["baby_ch2o_mg_m3", None], 0.025)
        self.assertEqual(values["baby_co2_ppm", None], 54.321)
        self.assertEqual(values["baby_sensor_online", None], 1)

    def test_missing_or_failed_readings_push_nan_not_stale_values(self):
        for scenario in ("initial", "offline", "null_online"):
            with self.subTest(scenario=scenario):
                values = self.fixture_pair(scenario)
                for name in SENSOR_NAMES:
                    self.assertTrue(math.isnan(values[name, None]))
                self.assertEqual(values["baby_sensor_online", None], 0)

    def test_negative_temperature_zero_hcho_and_recovery(self):
        for scenario in ("negative", "recovered"):
            with self.subTest(scenario=scenario):
                values = self.fixture_pair(scenario)
                self.assertEqual(values["baby_temperature_celsius", None], -1)
                self.assertEqual(values["baby_hcho_ug_m3", None], 0)
                self.assertEqual(values["baby_sensor_online", None], 1)

    def test_all_samples_fit_with_maximum_label_lengths(self):
        self.fixture_pair("max_labels")


class AirQualityWithDiagnosticsTests(AirQualityRemoteWriteTests):
    network_monitor = True


if __name__ == "__main__":
    unittest.main()
