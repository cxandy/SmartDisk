"""Package only a successful ESP-IDF build; never touches a connected device."""
from pathlib import Path
import datetime
import hashlib
import json
import shutil
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
BUILD = ROOT / "build"
OUT = ROOT / "release"

def main():
    subprocess.run([sys.executable, str(ROOT / "scripts/lock_dependencies.py")], check=True)
    subprocess.run([sys.executable, str(ROOT / "tests/check_artifacts.py")], check=True)
    info = json.loads((BUILD / "flasher_args.json").read_text(encoding="utf-8"))
    description = json.loads((BUILD / "project_description.json").read_text(encoding="utf-8"))
    if description["project_name"] != "wireless_tf_reader":
        raise RuntimeError("Unexpected project")
    app = BUILD / "wireless_tf_reader.bin"
    if app.stat().st_size > 0x3E0000:
        raise RuntimeError("OTA slot overflow")
    OUT.mkdir(exist_ok=True)
    merge = [sys.executable, "-m", "esptool", "--chip", "esp32s3", "merge_bin",
             "-o", str(OUT / "wireless_tf_reader-first-flash.bin")]
    merge += info["write_flash_args"]
    for address, filename in sorted(info["flash_files"].items(), key=lambda item: int(item[0], 0)):
        merge += [address, str(BUILD / filename)]
    subprocess.run(merge, cwd=BUILD, check=True)
    merged = (OUT / "wireless_tf_reader-first-flash.bin").read_bytes()
    for address, filename in info["flash_files"].items():
        original = (BUILD / filename).read_bytes()
        start = int(address, 0)
        if merged[start:start + len(original)] != original:
            raise RuntimeError("Merged image differs from verified input: " + filename)
    shutil.copy2(app, OUT / "wireless_tf_reader-ota.bin")
    shutil.copy2(BUILD / "wireless_tf_reader.elf", OUT / "wireless_tf_reader.elf")
    shutil.copy2(BUILD / "partition_table" / "partition-table.bin", OUT / "partition-table.bin")
    shutil.copy2(ROOT / "partitions.csv", OUT / "partitions.csv")
    shutil.copy2(ROOT / "sdkconfig", OUT / "sdkconfig")
    shutil.copy2(ROOT / "dependencies.lock.json", OUT / "dependencies.lock.json")
    for name in ("README.md", "docs/validation.md", "docs/hardware-audit.md", "docs/integration-validation.md"):
        source = ROOT / name
        if source.exists(): shutil.copy2(source, OUT / source.name)
    for name in ("bootloader/bootloader.bin", "partition_table/partition-table.bin", "ota_data_initial.bin", "wireless_tf_reader.bin"):
        destination=OUT / "binaries" / name
        destination.parent.mkdir(parents=True,exist_ok=True)
        shutil.copy2(BUILD / name,destination)
    binaries = sorted(OUT.glob("*.bin"))
    hashes = {p.name: hashlib.sha256(p.read_bytes()).hexdigest() for p in binaries}
    manifest = {
        "project": description["project_name"], "version": description.get("project_version", "unknown"),
        "idf": "5.5.5", "target": "esp32s3", "flash_bytes": 16777216,
        "built_at_utc": datetime.datetime.now(datetime.timezone.utc).isoformat(),
        "hardware_validation": "Not established by packaging. Historical board results do not validate this build; validate OLED contrast/SH1106 addressing, buttons, SMB and USB handoff on hardware.", "sha256": hashes,
        "first_flash_address": "0x0", "ota_slot_size": "0x3E0000",
        "application_size_bytes": app.stat().st_size,
        "warning": "Merged image is for first flash; it resets gaps including saved NVS/OTA state. Use OTA for updates."
    }
    (OUT / "manifest.json").write_text(json.dumps(manifest, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    (OUT / "SHA256SUMS.txt").write_text("".join(f"{digest}  {name}\n" for name, digest in hashes.items()), encoding="utf-8")
    print(f"Release ready: {OUT}")

if __name__ == "__main__": main()
