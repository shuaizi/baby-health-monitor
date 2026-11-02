"""Host tests of the production Wi-Fi state tracking and event handling."""

import os
from pathlib import Path
import shlex
import shutil
import subprocess
import tempfile
import unittest


TEST_DIR = Path(__file__).resolve().parent


class WifiAppTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        compiler = shlex.split(os.environ.get("CC", "cc"))
        if not compiler or shutil.which(compiler[0]) is None:
            raise unittest.SkipTest("A host C compiler is required")
        cls.temp_dir = tempfile.TemporaryDirectory(prefix="wifi-app-tests-")
        cls.addClassCleanup(cls.temp_dir.cleanup)
        cls.binary = Path(cls.temp_dir.name) / "wifi_app_test"
        result = subprocess.run(
            compiler + [
                "-std=c11", "-Wall", "-Wextra", "-Werror",
                "-I", str(TEST_DIR / "wifi_app_mocks"),
                str(TEST_DIR / "wifi_app_host_test.c"),
                "-o", str(cls.binary),
            ],
            capture_output=True, text=True, timeout=30,
        )
        if result.returncode:
            raise RuntimeError("Wi-Fi host harness compilation failed:\n" + result.stderr)

    def run_scenario(self, scenario):
        result = subprocess.run(
            [str(self.binary), scenario], capture_output=True, text=True, timeout=5,
        )
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

    def test_connection_lifecycle_and_counters(self):
        self.run_scenario("lifecycle")

    def test_lost_ip_preserves_association_and_recovery_counts(self):
        self.run_scenario("lost_ip")

    def test_address_changes_invalidate_probes_without_fake_reconnect(self):
        self.run_scenario("changed_addresses")

    def test_disconnect_during_rssi_rejects_old_value(self):
        self.run_scenario("stale_rssi_disconnect")

    def test_reconnect_during_rssi_rejects_old_value(self):
        self.run_scenario("stale_rssi_reconnect")

    def test_missing_rssi_is_not_a_zero_signal_measurement(self):
        self.run_scenario("rssi_unavailable")

    def test_existing_retry_limit_and_lost_ip_subscription(self):
        self.run_scenario("retry_limit")


if __name__ == "__main__":
    unittest.main()
