"""Host tests for the 18-byte BLE GATT measurement payload encoder."""

import os
from pathlib import Path
import shlex
import shutil
import subprocess
import tempfile
import unittest


TEST_DIR = Path(__file__).resolve().parent


class BlePayloadTests(unittest.TestCase):
    def test_v1_layout_extremes_offline_and_uuid_byte_order(self):
        compiler = shlex.split(os.environ.get("CC", "cc"))
        if not compiler or shutil.which(compiler[0]) is None:
            self.skipTest("A host C compiler is required")
        with tempfile.TemporaryDirectory(prefix="ble-payload-") as temp_dir:
            binary = Path(temp_dir) / "ble_payload_test"
            result = subprocess.run(
                compiler + [
                    "-std=c11", "-Wall", "-Wextra", "-Werror",
                    str(TEST_DIR / "ble_payload_host_test.c"),
                    str(TEST_DIR.parent / "main" / "ble_payload.c"),
                    str(TEST_DIR.parent / "main" / "climate_compensation.c"),
                    "-lm", "-o", str(binary),
                ],
                capture_output=True, text=True, timeout=30,
            )
            self.assertEqual(result.returncode, 0, result.stderr)
            result = subprocess.run([str(binary)], capture_output=True, text=True, timeout=5)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)


if __name__ == "__main__":
    unittest.main()
