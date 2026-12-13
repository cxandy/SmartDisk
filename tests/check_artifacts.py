"""Inspect actual generated partition and image bytes, not just source configuration."""
from pathlib import Path
import hashlib
import struct
import re

ROOT = Path(__file__).resolve().parents[1]
BUILD = ROOT / "build"
EXPECTED = {"nvs": (0x9000, 0x6000), "otadata": (0xF000, 0x2000),
            "phy_init": (0x11000, 0x1000), "ota_0": (0x20000, 0x3E0000),
            "ota_1": (0x400000, 0x3E0000), "coredump": (0x7E0000, 0x20000)}

def check_image(path, app=False):
    data = path.read_bytes()
    assert data[0] == 0xE9 and 1 <= data[1] <= 16 and struct.unpack_from("<H", data, 12)[0] == 9
    assert data[23] == 1, "SHA256 image hash must be appended"
    if app:
        assert struct.unpack_from("<I", data, 32)[0] == 0xABCD5432
        assert data[80:112].split(b"\0", 1)[0] == b"wireless_tf_reader"
        assert data[48:80].split(b"\0", 1)[0] == re.search(r'#define READER_VERSION "([^"]+)"', (ROOT / "main/reader.h").read_text())[1].encode()
        assert len(data) <= 0x3E0000
    offset, checksum = 24, 0xEF
    for _ in range(data[1]):
        _, length = struct.unpack_from("<II", data, offset)
        offset += 8
        assert offset + length <= len(data)
        for value in data[offset:offset + length]: checksum ^= value
        offset += length
    checksum_at = offset | 15
    assert data[checksum_at] == checksum, "ESP image checksum mismatch"
    digest_at = checksum_at + 1
    assert hashlib.sha256(data[:digest_at]).digest() == data[digest_at:digest_at + 32]
    assert len(data) == digest_at + 32, "Unexpected trailing image content"
    print(f"PASS image: {path.name}, {len(data)} bytes, chip/project/checksum/SHA256 valid")

def main():
    data = (BUILD / "partition_table/partition-table.bin").read_bytes()
    partitions = {}
    previous_end = 0x9000
    for offset in range(0, len(data), 32):
        magic = struct.unpack_from("<H", data, offset)[0]
        if magic == 0xEBEB:
            assert hashlib.md5(data[:offset]).digest() == data[offset + 16:offset + 32]
            break
        assert magic == 0x50AA
        _, kind, subtype, start, size, name, flags = struct.unpack_from("<HBBII16sI", data, offset)
        name = name.split(b"\0", 1)[0].decode()
        assert start >= previous_end and start + size <= 0x800000
        if kind == 0: assert start % 0x10000 == 0 and subtype in (0x10, 0x11)
        partitions[name] = (start, size)
        previous_end = start + size
    assert partitions == EXPECTED
    config = (ROOT / "sdkconfig").read_text()
    for required in ("CONFIG_IDF_TARGET_ESP32S3=y", "CONFIG_ESPTOOLPY_FLASHSIZE_16MB=y",
                     "CONFIG_SPIRAM_MODE_OCT=y", "CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=y"):
        assert required in config, required
    print("PASS partitions: two 3968 KiB OTA slots, no overlap, total <= 8 MiB; rollback and Octal PSRAM enabled")
    check_image(BUILD / "wireless_tf_reader.bin", app=True)
    check_image(BUILD / "bootloader/bootloader.bin")

if __name__ == "__main__": main()
