"""Host tests for the actual passive five-in-one UART C driver.

No serial port is opened: mocked ESP-IDF UART calls feed protocol frames and
simulate errors/timeouts. Run with Python's standard-library unittest runner.
"""

import os
from pathlib import Path
import shlex
import shutil
import subprocess
import tempfile
import unittest


TESTS = Path(__file__).resolve().parent
MAIN = TESTS.parent / "main"
CASES = (
    "invalid_arguments", "uninitialized_read", "passive_init", "rx_only",
    "already_initialized", "install_failure", "param_failure", "pin_failure",
    "cleanup_retry", "actual_frame", "big_endian_and_scaling",
    "negative_temperature", "all_temperature_words", "checksum_and_noise", "overlapping_header_resync",
    "split_across_timeouts", "bytewise_fragmentation", "consecutive_frames",
    "zero_and_subtick_timeout", "bounded_timeout", "tick_wraparound",
    "maximum_timeout", "uart_error_clears_partial", "long_noise_stream",
    "payload_header_byte",
)


class AirQualitySensorHostTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        compiler = shlex.split(os.environ.get("CC", "cc"))
        if not compiler or shutil.which(compiler[0]) is None:
            raise RuntimeError("A host C compiler is required; install one or set CC")
        cls.temp_dir = tempfile.TemporaryDirectory(prefix="air-quality-host-tests-")
        cls.addClassCleanup(cls.temp_dir.cleanup)
        cls.binary = Path(cls.temp_dir.name) / "air_quality_sensor_host_test"
        command = [
            *compiler, "-std=c11", "-Wall", "-Wextra", "-Werror",
            "-I", str(TESTS / "air_quality_mocks"),
            "-I", str(MAIN),
            str(MAIN / "air_quality_sensor.c"),
            str(TESTS / "air_quality_sensor_host_test.c"),
            "-o", str(cls.binary),
        ]
        result = subprocess.run(command, capture_output=True, text=True, timeout=30)
        if result.returncode:
            raise RuntimeError(f"C test build failed:\n{result.stdout}{result.stderr}")
        # A 1000 Hz build exercises timeout saturation at portMAX_DELAY, while
        # the default 100 Hz build tests sub-tick rounding and multiplication.
        cls.high_tick_binary = Path(cls.temp_dir.name) / "air_quality_1000hz_test"
        high_tick_command = [*command[:-2], "-DconfigTICK_RATE_HZ=1000",
                             "-o", str(cls.high_tick_binary)]
        result = subprocess.run(high_tick_command, capture_output=True,
                                text=True, timeout=30)
        if result.returncode:
            raise RuntimeError(f"1000 Hz C build failed:\n{result.stdout}{result.stderr}")

    def run_case(self, case):
        result = subprocess.run(
            [str(self.binary), case], capture_output=True, text=True, timeout=5
        )
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertEqual(result.stdout.strip(), f"PASS {case}")

    def test_maximum_timeout_at_1000hz(self):
        result = subprocess.run(
            [str(self.high_tick_binary), "maximum_timeout"],
            capture_output=True, text=True, timeout=5,
        )
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertEqual(result.stdout.strip(), "PASS maximum_timeout")


def _make_test(case):
    def test(self):
        self.run_case(case)
    test.__name__ = f"test_{case}"
    return test


for _case in CASES:
    setattr(AirQualitySensorHostTests, f"test_{_case}", _make_test(_case))


if __name__ == "__main__":
    unittest.main()
