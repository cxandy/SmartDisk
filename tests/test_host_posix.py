"""Compile real production UI/upload helpers under GCC + ASan/UBSan (Linux or WSL)."""
import os
import re
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]

def main():
    with tempfile.TemporaryDirectory(prefix="reader-host-") as directory:
        source = (ROOT / "components/esp_tinyusb/tinyusb_msc.c").read_text(encoding="utf-8")
        functions = []
        for name in ("msc_storage_mount", "msc_storage_unmount"):
            match = re.search(r"static esp_err_t " + name + r"\([^;]*?\)\s*\{", source)
            assert match, name
            start = match.start()
            end, depth = match.end(), 1
            while depth:
                if source[end] == "{": depth += 1
                if source[end] == "}": depth -= 1
                end += 1
            functions.append(source[start:end])
        harness = (ROOT / "tests/msc_mount_harness.c").read_text(encoding="utf-8")
        mount_test = Path(directory) / "test_msc_mount.c"
        mount_test.write_text(harness.replace("/* INSERT_ACTUAL_VENDOR_FUNCTIONS */", "\n".join(functions)), encoding="utf-8")
        from host_compile import compile_run
        for name in ("test_ui_logic", "test_file_commit", "test_file_replace"):
            compile_run(ROOT / "tests" / (name + ".c"), Path(directory) / (name + (".exe" if os.name == "nt" else "")))
        compile_run(mount_test, Path(directory) / ("test_msc_mount.exe" if os.name == "nt" else "test_msc_mount"))
        source = (ROOT / "components/fatfs/vfs/vfs_fat.c").read_text()
        match = re.search(r"static void vfs_fat_seekdir\([^;]*?\)\s*\{",source)
        end, depth = match.end(), 1
        while depth:
            if source[end] == "{": depth += 1
            if source[end] == "}": depth -= 1
            end += 1
        seek = Path(directory) / "seek.c"
        seek.write_text((ROOT / "tests/seekdir_harness.c").read_text().replace("/* FUNCTION */",source[match.start():end]))
        compile_run(seek, Path(directory) / ("seek.exe" if os.name == "nt" else "seek"))

if __name__ == "__main__": main()
