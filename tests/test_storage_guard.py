"""Run the actual C owner gate with the locally installed Visual Studio compiler.

No board is needed. This tests the admission/drain policy, not USB timing or SD IO.
"""
import ctypes
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
VSWHERE = Path("C:/Program Files (x86)/Microsoft Visual Studio/Installer/vswhere.exe")

class StorageGuardTests(unittest.TestCase):
    def test_compiled_production_gate(self):
        if os.name != "nt" or not VSWHERE.is_file():
            self.skipTest("Windows Visual Studio Build Tools required")
        compiler = subprocess.check_output([str(VSWHERE), "-latest", "-products", "*",
            "-find", "VC/Tools/MSVC/*/bin/Hostx64/x64/cl.exe"], text=True).strip()
        if not compiler:
            self.skipTest("Visual Studio C compiler not installed")
        tools = Path(compiler).parent
        include = tools.parents[2] / "include"
        with tempfile.TemporaryDirectory(prefix="reader-gate-") as directory:
            obj, dll = Path(directory) / "guard.obj", Path(directory) / "guard.dll"
            subprocess.run([compiler, "/nologo", "/std:c11", "/O2", "/GS-", "/c", f"/I{include}",
                            str(ROOT / "tests/storage_guard_test.c"), f"/Fo{obj}"], check=True)
            subprocess.run([str(tools / "link.exe"), "/nologo", "/dll", "/noentry",
                            "/nodefaultlib", "/machine:x64", f"/out:{dll}", str(obj)], check=True)
            library = ctypes.CDLL(str(dll))
            result = library.storage_guard_tests()
            # Release the loaded image so TemporaryDirectory can remove the DLL on Windows.
            import _ctypes
            _ctypes.FreeLibrary(library._handle)
            self.assertEqual(result, 0, f"C gate assertion {result} failed")

if __name__ == "__main__":
    unittest.main()
