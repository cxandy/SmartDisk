"""Archive the project and verified release, without build cache or local Python cache."""
from pathlib import Path
import hashlib
import json
import zipfile

ROOT = Path(__file__).resolve().parents[1]
MANIFEST = "SOURCE_SHA256SUMS.txt"

def sha(path): return hashlib.sha256(path.read_bytes()).hexdigest()

def main():
    paths = sorted(p for p in ROOT.rglob("*") if p.is_file()
                   and not any(part in ("build", ".git", "__pycache__") or part.startswith("build-")
                               for part in p.relative_to(ROOT).parts)
                   and not ("test-results" in p.relative_to(ROOT).parts and "private" in p.name.lower())
                   and p.name not in (MANIFEST, "sdkconfig.old") and p.suffix != ".pyc")
    (ROOT / MANIFEST).write_text("".join(f"{sha(p)}  {p.relative_to(ROOT).as_posix()}\n" for p in paths), encoding="utf-8")
    paths.append(ROOT / MANIFEST)
    archive = ROOT / "build-source/ESP32S3_Reader_USB_SMB-source.zip"
    archive.parent.mkdir(parents=True, exist_ok=True)
    with zipfile.ZipFile(archive, "w", zipfile.ZIP_DEFLATED, compresslevel=6) as z:
        for path in paths: z.write(path, "firmware/" + path.relative_to(ROOT).as_posix())
    with zipfile.ZipFile(archive) as z:
        assert z.testzip() is None, "Archive CRC failure"
        lock = json.loads(z.read("firmware/dependencies.lock.json"))
        for name, entry in lock["components"].items():
            prefix = "firmware/" + entry.get("path", "components/" + name) + "/"
            files = sorted(n for n in z.namelist() if n.startswith(prefix) and not n.endswith("/"))
            digest = hashlib.sha256()
            for filename in files:
                digest.update(filename[len(prefix):].encode("utf8") + b"\0")
                digest.update(hashlib.sha256(z.read(filename)).digest())
            assert {"files": len(files), "sha256": digest.hexdigest()} == entry["vendored_tree"], "Incomplete archived component: " + name

        for line in z.read("firmware/" + MANIFEST).decode("utf-8").splitlines():
            expected, name = line.split("  ", 1)
            assert hashlib.sha256(z.read("firmware/" + name)).hexdigest() == expected, name
    checksum = archive.with_suffix(".zip.sha256")
    checksum.write_text(f"{sha(archive)}  {archive.name}\n", encoding="utf-8")
    print(f"Archive verified: {archive}\nFiles: {len(paths)}; bytes: {archive.stat().st_size}\nSHA256: {sha(archive)}")

if __name__ == "__main__": main()
