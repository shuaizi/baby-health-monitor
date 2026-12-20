"""Board-heat temperature offset and constant-absolute-humidity correction."""

import os
from pathlib import Path
import shlex
import shutil
import subprocess
import tempfile
import unittest


TEST_DIR = Path(__file__).resolve().parent


class ClimateCompensationTests(unittest.TestCase):
    def test_offset_identity_magnus_correction_and_humidity_cap(self):
        compiler = shlex.split(os.environ.get("CC", "cc"))
        if not compiler or shutil.which(compiler[0]) is None:
            self.skipTest("A host C compiler is required")
        with tempfile.TemporaryDirectory(prefix="climate-compensation-") as temp_dir:
            binary = Path(temp_dir) / "climate_compensation_test"
            result = subprocess.run(
                compiler + [
                    "-std=c11", "-Wall", "-Wextra", "-Werror",
                    str(TEST_DIR / "climate_compensation_host_test.c"),
                    str(TEST_DIR.parent / "main" / "climate_compensation.c"),
                    "-lm", "-o", str(binary),
                ],
                capture_output=True, text=True, timeout=30,
            )
            self.assertEqual(result.returncode, 0, result.stderr)
            result = subprocess.run([str(binary)], capture_output=True, text=True, timeout=5)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
