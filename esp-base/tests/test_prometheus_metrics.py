"""Exercise the production Prometheus exporter using only a host C compiler.

No hardware, ESP-IDF, network connection, or Python package dependencies needed.
"""

import math
import os
from pathlib import Path
import re
import shlex
import shutil
import subprocess
import tempfile
import unittest


TEST_DIR = Path(__file__).resolve().parent
METRIC_RE = re.compile(
    r'(?P<name>[a-zA-Z_:][a-zA-Z0-9_:]*)'
    r'(?:\{target="(?P<target>gateway|internet)"\})? '
    r'(?P<value>NaN|[+-]?(?:\d+(?:\.\d*)?|\.\d+)(?:[eE][+-]?\d+)?)$'
)


class PrometheusMetricsTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        compiler = shlex.split(os.environ.get("CC", "cc"))
        if not compiler or shutil.which(compiler[0]) is None:
            raise unittest.SkipTest("A host C compiler is required")
        cls.temp_dir = tempfile.TemporaryDirectory(prefix="prometheus-tests-")
        cls.addClassCleanup(cls.temp_dir.cleanup)
        cls.binary = Path(cls.temp_dir.name) / "prometheus_test"
        result = subprocess.run(
            compiler + [
                "-std=c11", "-Wall", "-Wextra", "-Werror",
                "-DCONFIG_BABY_HEALTH_NETWORK_MONITOR_ENABLED=1",
                "-I", str(TEST_DIR / "prometheus_mocks"),
                str(TEST_DIR / "prometheus_host_test.c"),
                str(TEST_DIR.parent / "main" / "climate_compensation.c"),
                "-o", str(cls.binary),
            ],
            capture_output=True, text=True, timeout=30,
        )
        if result.returncode:
            raise RuntimeError("Prometheus host compilation failed:\n" + result.stderr)

    def run_scenario(self, scenario):
        result = subprocess.run(
            [str(self.binary), scenario], capture_output=True, text=True, timeout=5,
        )
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        return result.stdout

    def parse_metrics(self, document, *, new_sensor=False):
        """Check text-format metadata ordering, sample syntax and cardinality."""
        self.assertTrue(document.endswith("\n"))
        help_names, types, samples = set(), {}, {}
        current_name = None
        completed_groups = set()
        for line in document.splitlines():
            if line.startswith("# HELP "):
                _, _, name, description = line.split(" ", 3)
                self.assertTrue(description)
                self.assertNotIn(name, help_names)
                self.assertNotIn(name, completed_groups)
                if current_name is not None:
                    completed_groups.add(current_name)
                current_name = name
                help_names.add(name)
            elif line.startswith("# TYPE "):
                _, _, name, kind = line.split(" ")
                self.assertEqual(name, current_name)
                self.assertIn(name, help_names)
                self.assertNotIn(name, types)
                self.assertIn(kind, ("gauge", "counter"))
                types[name] = kind
            else:
                match = METRIC_RE.fullmatch(line)
                self.assertIsNotNone(match, line)
                name, target, value = match.group("name", "target", "value")
                self.assertEqual(name, current_name)
                self.assertIn(name, types)
                self.assertNotIn((name, target), samples)
                if types[name] == "counter":
                    self.assertTrue(name.endswith("_total"))
                    self.assertRegex(value, r"^\d+$")
                samples[name, target] = value
        self.assertEqual(len(help_names), 26 if new_sensor else 22)
        self.assertEqual(set(types), help_names)
        self.assertEqual(len(samples), 35 if new_sensor else 31)
        for name in help_names:
            expected_targets = {"gateway", "internet"} if name.startswith("baby_network_probe_") else {None}
            self.assertEqual({target for sample, target in samples if sample == name}, expected_targets)
        return samples

    def new_sensor_samples(self, scenario):
        samples = self.parse_metrics(self.run_scenario(scenario), new_sensor=True)
        for name in ("baby_tvoc_ug_m3", "baby_ch2o_mg_m3", "baby_co2_ppm"):
            self.assertNotIn((name, None), samples)
        return samples

    def test_new_sensor_units_and_all_five_values(self):
        samples = self.new_sensor_samples("new_normal")
        self.assertEqual(samples["baby_voc_ug_m3", None], "1234")
        self.assertEqual(samples["baby_hcho_ug_m3", None], "25")
        self.assertEqual(samples["baby_eco2_ppm", None], "54321")
        self.assertAlmostEqual(float(samples["baby_temperature_celsius", None]), 27.1, places=5)
        self.assertAlmostEqual(float(samples["baby_humidity_percent", None]), 30.2, places=5)
        self.assertAlmostEqual(float(samples["baby_temperature_raw_celsius", None]), 27.1, places=5)
        self.assertAlmostEqual(float(samples["baby_humidity_raw_percent", None]), 30.2, places=5)
        self.assertEqual(samples["baby_sensor_online", None], "1")
        self.assertEqual(samples["baby_wifi_rssi_dbm", None], "-56")

    def test_new_sensor_negative_temperature_and_real_zero_hcho(self):
        samples = self.new_sensor_samples("new_negative")
        self.assertEqual(samples["baby_temperature_celsius", None], "-1")
        self.assertEqual(samples["baby_hcho_ug_m3", None], "0")
        self.assertEqual(samples["baby_voc_ug_m3", None], "6")
        self.assertEqual(samples["baby_eco2_ppm", None], "362")

    def test_new_sensor_uint16_values_are_not_scaled_or_truncated(self):
        samples = self.new_sensor_samples("new_maximum")
        for name in ("baby_voc_ug_m3", "baby_hcho_ug_m3", "baby_eco2_ppm"):
            self.assertEqual(samples[name, None], str(2**16 - 1))
        self.assertAlmostEqual(float(samples["baby_temperature_celsius", None]), -3276.7, places=3)
        self.assertEqual(float(samples["baby_humidity_percent", None]), 6553.5)

    def test_new_sensor_unavailable_readings_are_nan_not_zero_or_stale(self):
        for scenario in ("new_initial", "new_offline", "new_offline_with_reading",
                         "new_null_online", "new_switch_modes"):
            with self.subTest(scenario=scenario):
                samples = self.new_sensor_samples(scenario)
                for name in ("baby_voc_ug_m3", "baby_hcho_ug_m3", "baby_eco2_ppm",
                             "baby_temperature_celsius", "baby_humidity_percent",
                             "baby_temperature_raw_celsius", "baby_humidity_raw_percent"):
                    self.assertEqual(samples[name, None], "NaN")
                self.assertEqual(samples["baby_sensor_online", None], "0")

    def test_configured_offset_corrects_temperature_and_keeps_raw(self):
        samples = self.new_sensor_samples("new_compensated")
        self.assertAlmostEqual(float(samples["baby_temperature_celsius", None]), 25.0, places=5)
        self.assertAlmostEqual(float(samples["baby_temperature_raw_celsius", None]), 26.0, places=5)
        self.assertAlmostEqual(float(samples["baby_humidity_raw_percent", None]), 50.0, places=5)
        corrected = float(samples["baby_humidity_percent", None])
        self.assertGreater(corrected, 53.0)
        self.assertLess(corrected, 53.2)

    def test_new_sensor_recovers_only_with_a_fresh_reading(self):
        samples = self.new_sensor_samples("new_recovery")
        self.assertEqual(samples["baby_temperature_celsius", None], "-1")
        self.assertEqual(samples["baby_hcho_ug_m3", None], "0")
        self.assertEqual(samples["baby_sensor_online", None], "1")

    def test_new_sensor_shared_visitor_is_consistent_and_runs_outside_lock(self):
        self.run_scenario("new_visitor")

    def test_new_sensor_lock_failures_preserve_state_and_do_not_export_samples(self):
        for scenario in ("new_update_timeout", "new_update_no_lock"):
            with self.subTest(scenario=scenario):
                self.run_scenario(scenario)

    def test_complete_standard_text_and_existing_sensor_values(self):
        samples = self.parse_metrics(self.run_scenario("normal"))
        self.assertEqual(samples["baby_tvoc_ug_m3", None], "1.234")
        self.assertEqual(samples["baby_ch2o_mg_m3", None], "0.025")
        self.assertEqual(samples["baby_co2_ppm", None], "54.321")
        self.assertEqual(samples["baby_wifi_rssi_dbm", None], "-56")
        self.assertEqual(samples["baby_wifi_connected_seconds", None], "120.25")
        self.assertEqual(float(samples["baby_network_probe_rtt_seconds", "gateway"]), 0.00325)

    def test_maximum_values_are_not_truncated_or_float_converted(self):
        samples = self.parse_metrics(self.run_scenario("maximum"))
        for (name, _), value in samples.items():
            if name.endswith("_total"):
                self.assertEqual(value, str(2**64 - 1))
        self.assertEqual(samples["baby_tvoc_ug_m3", None], "65.535")
        self.assertEqual(samples["baby_wifi_last_disconnect_reason", None], str(2**32 - 1))
        self.assertGreater(float(samples["baby_network_probe_result_age_seconds", "internet"]), 1e300)

    def test_unknown_rssi_and_probe_values_are_nan(self):
        samples = self.parse_metrics(self.run_scenario("unknown"))
        self.assertEqual(samples["baby_wifi_rssi_dbm", None], "NaN")
        self.assertEqual(samples["baby_network_monitor_enabled", None], "0")
        for target in ("gateway", "internet"):
            self.assertEqual(samples["baby_network_probe_valid", target], "0")
            self.assertEqual(samples["baby_network_probe_rtt_seconds", target], "NaN")
            self.assertTrue(math.isnan(float(samples["baby_network_probe_result_age_seconds", target])))

    def test_failed_probe_has_no_fake_zero_latency(self):
        samples = self.parse_metrics(self.run_scenario("failed"))
        for target in ("gateway", "internet"):
            self.assertEqual(samples["baby_network_probe_valid", target], "1")
            self.assertEqual(samples["baby_network_probe_success", target], "0")
            self.assertEqual(samples["baby_network_probe_rtt_seconds", target], "NaN")

    def test_stale_success_cannot_be_reported_as_current_success(self):
        samples = self.parse_metrics(self.run_scenario("stale"))
        for target in ("gateway", "internet"):
            self.assertEqual(samples["baby_network_probe_success", target], "0")
            self.assertEqual(samples["baby_network_probe_rtt_seconds", target], "NaN")
            self.assertEqual(samples["baby_network_probe_result_age_seconds", target], "90")

    def test_sensor_lock_timeout_returns_503_without_fabricated_samples(self):
        self.run_scenario("lock_timeout")

    def test_missing_sensor_lock_returns_503(self):
        self.run_scenario("no_lock")

    def test_503_status_failure_is_propagated(self):
        self.run_scenario("error_status_failure")

    def test_503_content_type_failure_is_propagated(self):
        self.run_scenario("error_type_failure")

    def test_503_send_failure_is_propagated(self):
        self.run_scenario("error_send_failure")

    def test_every_failed_send_aborts_without_terminating_partial_response(self):
        self.run_scenario("send_failure")

    def test_content_type_failure_is_propagated(self):
        self.run_scenario("type_failure")

    def test_oversized_chunk_is_rejected_before_send(self):
        self.run_scenario("oversized_chunk")

    def test_update_lock_timeout_preserves_previous_sensor_state(self):
        self.run_scenario("update_timeout")


if __name__ == "__main__":
    unittest.main()
