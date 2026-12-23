"""Host tests of display and network setup in the complete production main file.

Run with: python -m unittest discover -s esp-base/tests -p test_display_state.py -v
No ESP-IDF installation, hardware, network access, or additional packages are required.
"""

import os
from itertools import product
from pathlib import Path
import shlex
import shutil
import subprocess
import tempfile
import unittest


TEST_DIR = Path(__file__).resolve().parent


class DisplayStateTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        compiler = shlex.split(os.environ.get("CC", "cc"))
        if not compiler or shutil.which(compiler[0]) is None:
            raise unittest.SkipTest("A host C compiler is required")
        cls.temp_dir = tempfile.TemporaryDirectory(prefix="display-state-tests-")
        cls.addClassCleanup(cls.temp_dir.cleanup)
        cls.binaries = {}
        cls.ble_binaries = {}
        for legacy in (0, 1):
            for enabled in (0, 1):
                ble_binary = Path(cls.temp_dir.name) / f"display_state_ble_{legacy}_{enabled}"
                ble_command = compiler + [
                    "-std=c11", "-Wall", "-Wextra", "-Werror",
                    "-DCONFIG_BABY_HEALTH_TRANSPORT_BLE=1",
                    f"-DCONFIG_BABY_HEALTH_DISPLAY_ENABLED={enabled}",
                    "-DTEST_WIFI_CONFIGURED=0",
                    "-DCONFIG_BABY_HEALTH_NETWORK_MONITOR_ENABLED=0",
                    f"-DCONFIG_BABY_HEALTH_SENSOR_TVOC301={legacy}",
                    "-I", str(TEST_DIR / "display_state_mocks"),
                    str(TEST_DIR / "display_state_host_test.c"),
                    str(TEST_DIR.parent / "main" / "climate_compensation.c"),
                    "-o", str(ble_binary),
                ]
                result = subprocess.run(ble_command, capture_output=True, text=True, timeout=30)
                if result.returncode:
                    raise RuntimeError(
                        f"BLE host harness compilation failed for display={enabled}, legacy={legacy}"
                    )
                cls.ble_binaries[legacy, enabled] = ble_binary
            for enabled, wifi_configured, monitor in product((0, 1), repeat=3):
                binary = Path(cls.temp_dir.name) / f"display_state_{legacy}_{enabled}_{wifi_configured}_{monitor}"
                command = compiler + [
                    "-std=c11", "-Wall", "-Wextra", "-Werror",
                    f"-DCONFIG_BABY_HEALTH_DISPLAY_ENABLED={enabled}",
                    f"-DTEST_WIFI_CONFIGURED={wifi_configured}",
                    f"-DCONFIG_BABY_HEALTH_NETWORK_MONITOR_ENABLED={monitor}",
                    f"-DCONFIG_BABY_HEALTH_SENSOR_TVOC301={legacy}",
                    "-I", str(TEST_DIR / "display_state_mocks"),
                    str(TEST_DIR / "display_state_host_test.c"),
                    str(TEST_DIR.parent / "main" / "climate_compensation.c"),
                    "-o", str(binary),
                ]
                result = subprocess.run(command, capture_output=True, text=True, timeout=30)
                if result.returncode:
                    # Do not echo diagnostics that could quote locally edited
                    # production source or configuration containing credentials.
                    raise RuntimeError(
                        f"Host harness compilation failed for display={enabled}, "
                        f"wifi_configured={wifi_configured}, legacy={legacy}; "
                        "compiler output withheld to avoid exposing credentials."
                    )
                cls.binaries[legacy, enabled, wifi_configured, monitor] = binary

    def run_scenario(self, scenario, enabled=1, wifi_configured=1, monitor=0):
        for legacy in (0, 1):
            with self.subTest(legacy_sensor=legacy):
                result = subprocess.run(
                    [str(self.binaries[legacy, enabled, wifi_configured, monitor]), scenario],
                    capture_output=True, text=True, timeout=5,
                )
                self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

    def test_only_selected_sensor_uses_original_uart_pins_and_metric_sink(self):
        self.run_scenario("sensor_selection")

    def test_automatic_sleep_protects_uart_and_preserves_sampling_period(self):
        self.run_scenario("power")

    def test_missing_uart_lock_falls_back_to_dfs(self):
        self.run_scenario("power_no_lock")

    def test_pm_configuration_error_preserves_sampling(self):
        self.run_scenario("power_error")

    def test_build_option_off_skips_all_display_work(self):
        self.run_scenario("disabled", enabled=0)

    def test_missing_display_disables_output(self):
        self.run_scenario("missing")

    def test_initial_bus_error_disables_output(self):
        self.run_scenario("bus_error")

    def test_initial_status_and_reading_render_successfully(self):
        self.run_scenario("normal")

    def test_initial_show_failure_cleans_up_once(self):
        self.run_scenario("initial_show_error")

    def test_reading_show_failure_cleans_up_once(self):
        self.run_scenario("reading_show_error")

    def test_status_show_failure_cleans_up_once(self):
        self.run_scenario("status_show_error")

    def test_initial_cleanup_failure_keeps_pointer_but_disables_output(self):
        self.run_scenario("initial_cleanup_error")

    def test_reading_cleanup_failure_keeps_pointer_but_disables_output(self):
        self.run_scenario("reading_cleanup_error")

    def test_status_cleanup_failure_keeps_pointer_but_disables_output(self):
        self.run_scenario("status_cleanup_error")

    def test_empty_wifi_ssid_skips_wifi_and_http_startup(self):
        for enabled in (0, 1):
            with self.subTest(display_enabled=enabled):
                self.run_scenario("network_unconfigured", enabled, wifi_configured=0)

    def test_configured_wifi_uses_config_values_before_http_startup(self):
        for enabled in (0, 1):
            with self.subTest(display_enabled=enabled):
                self.run_scenario("network_normal", enabled)
                self.run_scenario("network_normal", enabled, monitor=1)

    def test_wifi_initialization_error_skips_http_startup(self):
        for enabled in (0, 1):
            with self.subTest(display_enabled=enabled):
                self.run_scenario("network_wifi_error", enabled)

    def test_http_startup_error_returns_without_aborting(self):
        for enabled in (0, 1):
            with self.subTest(display_enabled=enabled):
                self.run_scenario("network_http_error", enabled)

    def test_monitor_startup_error_does_not_block_http(self):
        for enabled in (0, 1):
            with self.subTest(display_enabled=enabled):
                self.run_scenario("network_monitor_error", enabled, monitor=1)

    def test_ble_transport_omits_wifi_and_routes_updates_to_ble_reporter(self):
        for legacy, enabled in product((0, 1), (0, 1)):
            for scenario in ("sensor_selection", "ble_normal", "ble_error"):
                with self.subTest(legacy_sensor=legacy, display_enabled=enabled, scenario=scenario):
                    result = subprocess.run(
                        [str(self.ble_binaries[legacy, enabled]), scenario],
                        capture_output=True, text=True, timeout=5,
                    )
                    self.assertEqual(result.returncode, 0, result.stdout + result.stderr)


if __name__ == "__main__":
    unittest.main()
