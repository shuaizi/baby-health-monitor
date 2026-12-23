"""Run the actual ESP cloud-push task with deterministic host API mocks.

No board, network, ESP-IDF installation, or real credentials are required.
"""

import os
from pathlib import Path
import shlex
import shutil
import subprocess
import tempfile
import unittest


TEST_DIR = Path(__file__).resolve().parent


class PrometheusPushTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        compiler = shlex.split(os.environ.get("CC", "cc"))
        if not compiler or shutil.which(compiler[0]) is None:
            raise unittest.SkipTest("A host C compiler is required")
        cls.temp_dir = tempfile.TemporaryDirectory(prefix="prometheus-push-tests-")
        cls.addClassCleanup(cls.temp_dir.cleanup)
        cls.binaries = {}
        for mode in ("enabled", "disabled"):
            binary = Path(cls.temp_dir.name) / mode
            command = compiler + ["-std=c11", "-Wall", "-Wextra", "-Werror"]
            if mode == "disabled":
                command.append("-DTEST_PUSH_DISABLED=1")
            command += [
                "-I", str(TEST_DIR / "push_mocks"),
                "-I", str(TEST_DIR / "prometheus_mocks"),
                str(TEST_DIR / "prometheus_push_host_test.c"),
                "-o", str(binary),
            ]
            result = subprocess.run(command, capture_output=True, text=True, timeout=30)
            if result.returncode:
                raise RuntimeError("Push host compilation failed:\n" + result.stderr)
            cls.binaries[mode] = binary

    def run_scenario(self, scenario, mode="enabled"):
        result = subprocess.run(
            [str(self.binaries[mode]), scenario], capture_output=True, text=True, timeout=5,
        )
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

    def test_disabled_build_has_no_external_dependencies(self):
        self.run_scenario("disabled", mode="disabled")


SCENARIOS = (
    "empty_token", "invalid_empty_url", "invalid_empty_username",
    "invalid_url", "invalid_username", "invalid_token", "invalid_job",
    "invalid_instance", "invalid_ntp", "task_failure", "allocation_failure",
    "metrics_init_failure", "http_401", "http_403", "http_302", "http_400",
    "success_2xx", "retry_payload", "expired_batch", "clock_rollback", "reconnect",
    "wifi_offline", "ntp_unsynced", "boot_clock", "clock_error", "sntp_init_failure",
    "sntp_start_failure", "unsafe_logging", "client_init_failure", "header_failure",
    "snapshot_failure", "diagnostics_enabled",
    "http_401_perform_failure", "stale_status_after_success", "partial_2xx_failure",
)


def _scenario_test(scenario):
    def test(self):
        self.run_scenario(scenario)
    return test


for _scenario in SCENARIOS:
    setattr(PrometheusPushTests, "test_" + _scenario, _scenario_test(_scenario))


if __name__ == "__main__":
    unittest.main()
