"""Exercise the production network probe code with deterministic host mocks.

No Wi-Fi, packets, background threads, ESP-IDF installation, or hardware is used.
"""

import os
from pathlib import Path
import shlex
import shutil
import subprocess
import tempfile
import unittest


TEST_DIR = Path(__file__).resolve().parent


class NetworkMonitorTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        compiler = shlex.split(os.environ.get("CC", "cc"))
        if not compiler or shutil.which(compiler[0]) is None:
            raise unittest.SkipTest("A host C compiler is required")
        cls.temp_dir = tempfile.TemporaryDirectory(prefix="network-monitor-tests-")
        cls.addClassCleanup(cls.temp_dir.cleanup)
        cls.binaries = {}
        for variant, flags in {
            "enabled": [],
            "disabled": ["-DCONFIG_BABY_HEALTH_NETWORK_MONITOR_ENABLED=0"],
            "gateway_only": ['-DCONFIG_BABY_HEALTH_NETWORK_PROBE_IPV4=""'],
            "invalid_target": ['-DCONFIG_BABY_HEALTH_NETWORK_PROBE_IPV4="not-an-ip"'],
            "loopback_target": ['-DCONFIG_BABY_HEALTH_NETWORK_PROBE_IPV4="127.0.0.1"'],
            "unspecified_target": ['-DCONFIG_BABY_HEALTH_NETWORK_PROBE_IPV4="0.0.0.0"'],
            "multicast_target": ['-DCONFIG_BABY_HEALTH_NETWORK_PROBE_IPV4="224.0.0.1"'],
        }.items():
            binary = Path(cls.temp_dir.name) / variant
            command = compiler + [
                "-std=c11", "-Wall", "-Wextra", "-Werror",
                *flags, "-I", str(TEST_DIR / "network_monitor_mocks"),
                str(TEST_DIR / "network_monitor_host_test.c"), "-o", str(binary),
            ]
            result = subprocess.run(command, capture_output=True, text=True, timeout=30)
            if result.returncode:
                raise RuntimeError(
                    f"Network monitor harness compilation failed ({variant}):\n"
                    + result.stdout + result.stderr
                )
            cls.binaries[variant] = binary

    def run_scenario(self, scenario, variant="enabled"):
        result = subprocess.run(
            [str(self.binaries[variant]), scenario],
            capture_output=True, text=True, timeout=5,
        )
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

    def test_disabled_never_starts_tasks_or_probes(self):
        self.run_scenario("disabled", "disabled")

    def test_no_wifi_skips_packets_and_keeps_unknown_rtt(self):
        self.run_scenario("no_wifi")

    def test_gateway_and_public_targets_start_in_parallel(self):
        self.run_scenario("parallel")

    def test_success_counts_requests_replies_and_converts_rtt_to_seconds(self):
        self.run_scenario("success")

    def test_timeout_is_loss_not_resource_error_and_has_nan_rtt(self):
        self.run_scenario("timeout")

    def test_busy_probe_is_not_started_twice(self):
        self.run_scenario("busy")

    def test_gateway_change_invalidates_old_result_and_uses_new_target(self):
        self.run_scenario("gateway_change")

    def test_late_callback_from_old_connection_cannot_restore_validity(self):
        self.run_scenario("late_callback")

    def test_disconnect_invalidates_last_success(self):
        self.run_scenario("disconnect")

    def test_expired_success_returns_nan_without_sending_packets(self):
        self.run_scenario("expiry")

    def test_session_allocation_error_does_not_increment_attempts(self):
        self.run_scenario("new_error")

    def test_start_error_deletes_session_and_is_not_packet_loss(self):
        self.run_scenario("start_error")

    def test_profile_error_does_not_publish_false_packet_loss(self):
        self.run_scenario("profile_error")

    def test_rtt_profile_error_preserves_known_packet_counters(self):
        self.run_scenario("rtt_profile_error")

    def test_callback_can_finish_before_start_returns(self):
        self.run_scenario("fast_callback")

    def test_last_result_remains_available_while_next_probe_is_running(self):
        self.run_scenario("keep_last_sample")

    def test_gateway_change_while_busy_does_not_reuse_active_context(self):
        self.run_scenario("late_gateway_result")

    def test_inconsistent_packet_counts_are_an_error_not_loss(self):
        self.run_scenario("inconsistent_counts")

    def test_send_error_with_zero_requests_is_not_packet_loss(self):
        self.run_scenario("send_error")

    def test_missing_gateway_does_not_become_zero_millisecond_success(self):
        self.run_scenario("no_gateway")

    def test_empty_public_target_keeps_gateway_probe_only(self):
        self.run_scenario("gateway_only", "gateway_only")

    def test_invalid_public_target_is_not_used(self):
        for variant in ("invalid_target", "loopback_target", "unspecified_target", "multicast_target"):
            with self.subTest(target=variant):
                self.run_scenario("invalid_target", variant)

    def test_missing_wifi_netif_does_not_route_via_another_interface(self):
        self.run_scenario("netif_missing")

    def test_invalid_wifi_netif_index_does_not_start_packets(self):
        self.run_scenario("netif_index_error")

    def test_start_is_idempotent(self):
        self.run_scenario("idempotent")

    def test_task_allocation_failure_can_be_retried(self):
        self.run_scenario("task_error")


if __name__ == "__main__":
    unittest.main()
