"""Exercise the pre-IDF profile selection without loading any local configuration."""

import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest


PROJECT = Path(__file__).resolve().parents[1]


@unittest.skipUnless(shutil.which("cmake"), "CMake required")
class TransportConfigTests(unittest.TestCase):
    def check_profile(self, existing, expected=None, defaults=None):
        with tempfile.TemporaryDirectory() as tmp:
            config = Path(tmp) / "sdkconfig"
            if existing is not None:
                config.write_text(existing, encoding="utf-8")
            env = os.environ.copy()
            env.pop("SDKCONFIG_DEFAULTS", None)
            args = ["cmake"]
            if defaults:
                args.append(f"-DSDKCONFIG_DEFAULTS=sdkconfig.defaults;{defaults}")
            if expected:
                args.append(f"-DEXPECTED={expected}")
            result = subprocess.run(
                args + ["-P", str(PROJECT / "tests/check_transport.cmake")],
                cwd=tmp, env=env, capture_output=True, text=True, timeout=10,
            )
            if expected:
                self.assertEqual(result.returncode, 0, result.stderr)
            else:
                self.assertNotEqual(result.returncode, 0)
                self.assertIn("separate -B", result.stderr)
            if existing is not None:
                self.assertEqual(config.read_text(encoding="utf-8"), existing)

    def test_default_and_existing_ble(self):
        self.check_profile(None, "ble")
        self.check_profile("CONFIG_BABY_HEALTH_TRANSPORT_BLE=y\n", "ble")

    def test_upgrade_and_rebuild_wifi(self):
        self.check_profile("CONFIG_BABY_HEALTH_CLOUD_PUSH_ENABLED=y\n", "wifi")
        self.check_profile("CONFIG_BABY_HEALTH_TRANSPORT_WIFI=y\n", "wifi")
        self.check_profile(None, "cloud", "sdkconfig.cloud.defaults")

    def test_conflicting_defaults_refused(self):
        self.check_profile("CONFIG_BABY_HEALTH_CLOUD_PUSH_ENABLED=y\n", defaults="sdkconfig.ble.defaults")
        self.check_profile("CONFIG_BABY_HEALTH_TRANSPORT_BLE=y\n", defaults="sdkconfig.cloud.defaults")
