"""Compile and execute production path/OTA-header checks; no board or copied logic."""
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
VSWHERE = Path("C:/Program Files (x86)/Microsoft Visual Studio/Installer/vswhere.exe")

class WebSafetyTests(unittest.TestCase):
    def test_production_helpers(self):
        if os.name != "nt" or not VSWHERE.is_file():
            self.skipTest("Windows Visual Studio Build Tools required")
        installation = subprocess.check_output([str(VSWHERE), "-latest", "-products", "*",
            "-property", "installationPath"], text=True).strip()
        setup = Path(installation) / "VC/Auxiliary/Build/vcvars64.bat"
        if not setup.is_file():
            self.skipTest("Visual Studio C compiler not installed")
        # MSVC background workers may briefly retain the build directory handle.
        with tempfile.TemporaryDirectory(prefix="reader-web-test-", ignore_cleanup_errors=True) as directory:
            executable = Path(directory) / "web-test.exe"
            command = subprocess.list2cmdline([
                "cl", "/nologo", "/std:c11", "/utf-8", "/W4", "/WX",
                str(ROOT / "tests/web_safety_test.c"), "/Fe:" + str(executable),
                "/Fo:" + str(Path(directory) / "web-test.obj")])
            batch = Path(directory) / "compile.cmd"
            batch.write_text('@echo off\ncall "' + str(setup) + '" >nul\nif errorlevel 1 exit /b\n' + command + '\n', encoding="utf-8")
            subprocess.run(["cmd", "/d", "/c", str(batch)], check=True, cwd=directory)
            subprocess.run([str(executable)], check=True)

if __name__ == "__main__":
    unittest.main()
