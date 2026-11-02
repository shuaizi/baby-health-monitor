"""Exercise the reader CLI with fake serial modules; never open real hardware."""

from contextlib import redirect_stderr, redirect_stdout
import importlib.util
import io
import itertools
import json
from pathlib import Path
import sys
import types
import unittest
from unittest import mock


SCRIPT = Path(__file__).resolve().parents[1] / "read_air_quality_sensor.py"
SPEC = importlib.util.spec_from_file_location("air_quality_serial_cli_under_test", SCRIPT)
SENSOR = importlib.util.module_from_spec(SPEC)
sys.modules[SPEC.name] = SENSOR
SPEC.loader.exec_module(SENSOR)
FRAME = bytes.fromhex("2c 00 01 00 02 01 90 00 fd 02 2b 16")


class FakeSerialException(Exception):
    pass


class AirQualitySerialCliTests(unittest.TestCase):
    def setUp(self):
        self.connection = mock.Mock(name="serial_connection")
        self.connection.in_waiting = 120
        self.connection.read.return_value = b""

        self.serial_module = types.ModuleType("serial")
        self.serial_module.Serial = mock.Mock(return_value=self.connection)
        self.serial_module.SerialException = FakeSerialException
        self.serial_module.EIGHTBITS = 8
        self.serial_module.PARITY_NONE = "N"
        self.serial_module.STOPBITS_ONE = 1

        self.tools_module = types.ModuleType("serial.tools")
        self.ports_module = types.ModuleType("serial.tools.list_ports")
        self.ports_module.comports = mock.Mock(return_value=[])
        self.tools_module.list_ports = self.ports_module
        self.serial_module.tools = self.tools_module
        self.modules = {
            "serial": self.serial_module,
            "serial.tools": self.tools_module,
            "serial.tools.list_ports": self.ports_module,
        }

    def run_main(self, *arguments):
        stdout, stderr = io.StringIO(), io.StringIO()
        ticks = itertools.count()
        with mock.patch.dict(sys.modules, self.modules), \
                mock.patch.object(SENSOR.time, "monotonic", side_effect=lambda: next(ticks) / 100), \
                redirect_stdout(stdout), redirect_stderr(stderr):
            code = SENSOR.main(["--port", "/fake/sensor", *arguments])
        return code, stdout.getvalue(), stderr.getvalue()

    def assert_passive_and_closed(self):
        self.connection.close.assert_called_once_with()
        self.connection.write.assert_not_called()
        self.connection.writelines.assert_not_called()
        self.connection.send_break.assert_not_called()
        self.connection.reset_input_buffer.assert_not_called()
        self.connection.reset_output_buffer.assert_not_called()

    def test_ten_samples_succeed_using_read_only_9600_8n1(self):
        self.connection.read.return_value = FRAME * 10
        code, stdout, stderr = self.run_main()
        self.assertEqual(code, 0)
        self.assertEqual(len(stdout.splitlines()), 10)
        self.assertIn("#10", stdout)
        self.assertIn("RX=120 bytes", stderr)
        self.assertIn("displayed=10", stderr)
        self.serial_module.Serial.assert_called_once_with(
            port=None, baudrate=9600, bytesize=8, parity="N", stopbits=1,
            timeout=0.25, xonxoff=False, rtscts=False, dsrdtr=False,
        )
        self.assertEqual(self.connection.port, "/fake/sensor")
        self.assertIs(self.connection.dtr, False)
        self.assertIs(self.connection.rts, False)
        self.connection.open.assert_called_once_with()
        self.connection.read.assert_called_once_with(120)
        self.assert_passive_and_closed()

    def test_json_output_contains_decoded_measurements(self):
        self.connection.read.return_value = FRAME
        code, stdout, stderr = self.run_main("--samples", "1", "--json", "--raw")
        self.assertEqual(code, 0)
        record = json.loads(stdout)
        self.assertEqual(record["voc_ug_m3"], 1)
        self.assertEqual(record["hcho_ug_m3"], 2)
        self.assertEqual(record["eco2_ppm"], 400)
        self.assertAlmostEqual(record["temperature_c"], 25.3)
        self.assertAlmostEqual(record["humidity_percent"], 55.5)
        self.assertEqual(bytes.fromhex(record["raw_hex"]), FRAME)
        self.assertIsInstance(record["timestamp"], str)
        self.assertIn("RX ", stderr)
        self.assert_passive_and_closed()

    def test_duration_timeout_with_no_bytes_returns_one(self):
        self.connection.in_waiting = 0
        code, stdout, stderr = self.run_main("--duration", "0.03")
        self.assertEqual(code, 1)
        self.assertEqual(stdout, "")
        self.assertIn("No bytes received", stderr)
        self.assertIn("RX=0 bytes", stderr)
        self.assertGreater(self.connection.read.call_count, 0)
        for call in self.connection.read.call_args_list:
            self.assertEqual(call.args, (1,))
        self.assert_passive_and_closed()

    def test_partial_sample_count_on_timeout_returns_one(self):
        self.connection.read.side_effect = [FRAME, b""]
        code, stdout, stderr = self.run_main("--samples", "10", "--duration", "0.03")
        self.assertEqual(code, 1)
        self.assertEqual(len(stdout.splitlines()), 1)
        self.assertIn("before the requested sample count", stderr)
        self.assert_passive_and_closed()

    def test_invalid_bytes_on_timeout_return_one_with_protocol_diagnostic(self):
        self.connection.read.return_value = b"\xe4\x00\xff"
        code, stdout, stderr = self.run_main("--duration", "0.03")
        self.assertEqual(code, 1)
        self.assertEqual(stdout, "")
        self.assertIn("no valid 12-byte frames", stderr)
        self.assertNotIn("No bytes received", stderr)
        self.assert_passive_and_closed()

    def test_open_failure_returns_two_and_closes(self):
        self.connection.open.side_effect = FakeSerialException("port unavailable")
        code, stdout, stderr = self.run_main()
        self.assertEqual(code, 2)
        self.assertEqual(stdout, "")
        self.assertIn("Serial error: port unavailable", stderr)
        self.connection.read.assert_not_called()
        self.assert_passive_and_closed()

    def test_read_failure_returns_two_and_closes(self):
        for error in (FakeSerialException("disconnected"), OSError("device removed")):
            with self.subTest(error=type(error).__name__):
                self.connection.reset_mock()
                self.connection.read.side_effect = error
                code, stdout, stderr = self.run_main()
                self.assertEqual(code, 2)
                self.assertEqual(stdout, "")
                self.assertIn("Serial error:", stderr)
                self.assert_passive_and_closed()

    def test_keyboard_interrupt_returns_130_and_closes(self):
        self.connection.read.side_effect = KeyboardInterrupt()
        code, stdout, stderr = self.run_main()
        self.assertEqual(code, 130)
        self.assertEqual(stdout, "")
        self.assertIn("interrupted", stderr)
        self.assert_passive_and_closed()

    def test_constructor_failure_returns_two_without_using_connection(self):
        self.serial_module.Serial.side_effect = FakeSerialException("initialization failed")
        code, stdout, stderr = self.run_main()
        self.assertEqual(code, 2)
        self.assertEqual(stdout, "")
        self.assertIn("Serial error:", stderr)
        self.connection.open.assert_not_called()
        self.connection.read.assert_not_called()
        self.connection.write.assert_not_called()
        self.connection.close.assert_not_called()


if __name__ == "__main__":
    unittest.main()
