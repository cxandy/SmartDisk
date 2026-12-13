"""Verify vendored source digests. --record explicitly creates/updates the release lock."""
from pathlib import Path
import argparse
import hashlib
import json
import os
import subprocess

ROOT = Path(__file__).resolve().parents[1]
PACKAGES = {
    "esp_tinyusb": ("2.3.0", "espressif__esp_tinyusb-v2.3.0.zip", "0a1e5fd0f7f9d3c58a0d4949b5d1bfbf23af8d96"),
    "tinyusb": ("0.19.0~3", "espressif__tinyusb-v0.19.0_3.zip", "ab4a1817907ed865b10a712b5e03e5e0a9902df5"),
}

def tree_digest(directory):
    digest = hashlib.sha256()
    files = sorted((p for p in directory.rglob("*") if p.is_file()
                    and not any(part in ("build", ".git", "__pycache__") or part.startswith("build-")
                                for part in p.relative_to(directory).parts)
                    and p.suffix != ".pyc"), key=lambda p: p.relative_to(directory).as_posix())
    for path in files:
        digest.update(path.relative_to(directory).as_posix().encode("utf-8") + b"\0")
        digest.update(hashlib.sha256(path.read_bytes()).digest())
    return {"files": len(files), "sha256": digest.hexdigest()}

def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--record", action="store_true")
    parser.add_argument("--refresh-trees", action="store_true", help="Explicitly accept reviewed local source changes; preserve SDK/upstream identity")
    args = parser.parse_args()
    lockfile = ROOT / "dependencies.lock.json"
    if args.record:
        sdk = Path(os.environ.get("IDF_PATH", "C:/esp/v5.5.5/esp-idf"))
        package_root = Path(os.environ.get("IDF_TOOLS_PATH", "C:/Espressif/tools")) / "components/espressif"
        lock = {
            "schema": 1, "component_manager": "disabled; project-local vendored components",
            "idf": {"version": "5.5.5", "commit": subprocess.check_output(["git", "-C", str(sdk), "rev-parse", "HEAD"], text=True).strip()},
            "tools": {"xtensa_gcc": "esp-14.2.0_20260121 / GCC 14.2.0", "cmake": "3.30.2", "ninja": "1.12.1"},
            "tree_hash_algorithm": "SHA256(concat(sorted(relative_utf8_path + NUL + SHA256(file).digest)))",
            "components": {}
        }
        for name, (version, archive, commit) in PACKAGES.items():
            archive_path = package_root / name / version / archive
            lock["components"][name] = {"version": version, "upstream_commit": commit,
                "upstream_archive": archive, "upstream_archive_sha256": hashlib.sha256(archive_path.read_bytes()).hexdigest(),
                "local_patch": "READER_PATCH.md" if name == "esp_tinyusb" else None,
                "vendored_tree": tree_digest(ROOT / "components" / name)}
        lock["components"]["lvgl"] = {
            "version": "9.6.0",
            "upstream_commit": "80ca777e37a2b176770726a02e07a6fb79ef0b39",
            "upstream_url": "https://github.com/lvgl/lvgl/tree/v9.6.0",
            "local_patch": "CMakeLists.txt, lv_conf.h, README.vendor.md",
            "vendored_tree": tree_digest(ROOT / "components" / "lvgl"),
        }
        # Preserve explicitly locked project-local SMB/exFAT components when recording.
        previous=json.loads(lockfile.read_text(encoding="utf-8")) if lockfile.exists() else {}
        for name,entry in previous.get("components",{}).items():
            if name not in lock["components"] and entry.get("path"):
                entry["vendored_tree"]=tree_digest(ROOT / entry["path"])
                lock["components"][name]=entry
        lockfile.write_text(json.dumps(lock, indent=2) + "\n", encoding="utf-8")
    lock = json.loads(lockfile.read_text(encoding="utf-8"))
    if args.refresh_trees:
        for name, entry in lock["components"].items():
            entry["vendored_tree"] = tree_digest(ROOT / entry.get("path", "components/" + name))
        lock["tree_hash_algorithm"] = "SHA256 sorted case-sensitive POSIX paths + NUL + file digest; excludes build, build-*, .git, __pycache__, *.pyc (same as source package)"
        lockfile.write_text(json.dumps(lock, indent=2) + "\n", encoding="utf8")
    if os.environ.get("IDF_PATH"):
        sdk_commit = subprocess.check_output(["git", "-C", os.environ["IDF_PATH"], "rev-parse", "HEAD"], text=True).strip()
        if sdk_commit != lock["idf"]["commit"]:
            raise RuntimeError("ESP-IDF checkout differs from the locked 5.5.5 revision")
    for name, entry in lock["components"].items():
        actual = tree_digest(ROOT / entry.get("path", "components/" + name))
        if actual != entry["vendored_tree"]:
            raise RuntimeError(f"Vendored dependency changed: {name}: {actual}")
        print(f"PASS dependency: {name} {entry['version']}, {actual['files']} files, SHA256 {actual['sha256']}")

if __name__ == "__main__": main()
