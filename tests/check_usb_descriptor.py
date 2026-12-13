#!/usr/bin/env python3
"""Static check of the built MSC+NCM USB descriptors.

This does not replace enumeration on a host. It only proves that the bytes
linked into the image still describe the intended composite device after a
descriptor or configuration change.
"""

from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[1]
DEFAULT_BIN = ROOT / "build" / "wireless_tf_reader.bin"

# Device descriptor: bcdUSB 2.00, IAD class 03/02/01, VID 303A, PID 4010,
# bcdDevice 1.00, strings 1/2/3, one configuration.
DEVICE_SIG = bytes.fromhex("12010002ef0201403a301040")
# Configuration descriptor: 0x75 bytes, 3 interfaces, bus powered, 500 mA.
CONFIG_SIG = bytes.fromhex("0902750003010080fa")


def find_unique(data, signature, label):
    first = data.find(signature)
    if first < 0:
        raise AssertionError(f"{label} signature not found in the image")
    if data.find(signature, first + 1) >= 0:
        raise AssertionError(f"{label} signature is not unique")
    return first


def check_device(data, offset):
    desc = data[offset:offset + 18]
    assert len(desc) == 18 and desc[0] == 18 and desc[1] == 1
    assert desc[2] | desc[3] << 8 == 0x0200
    assert (desc[4], desc[5], desc[6]) == (0xEF, 0x02, 0x01)
    assert desc[7] == 64
    assert desc[8] | desc[9] << 8 == 0x303A
    assert desc[10] | desc[11] << 8 == 0x4010
    assert desc[12] | desc[13] << 8 == 0x0100
    assert tuple(desc[14:18]) == (1, 2, 3, 1)


def check_config(data, offset):
    total = data[offset + 2] | data[offset + 3] << 8
    blob = data[offset:offset + total]
    assert len(blob) == total and total == 0x75
    assert blob[0] == 9 and blob[1] == 2
    assert blob[4] == 3 and blob[5] == 1 and blob[6] == 0
    assert blob[7] & 0x80 and blob[8] == 0xFA

    interfaces, endpoints, functionals, iads = [], [], [], []
    at = 0
    while at < total:
        length = blob[at]
        assert length >= 2 and at + length <= total, f"bad descriptor at {at}"
        kind = blob[at + 1]
        if kind == 4:  # interface
            assert length == 9
            interfaces.append(tuple(blob[at + 2:at + 9]))
        elif kind == 5:  # endpoint
            assert length == 7
            endpoint, attributes, packet = blob[at + 2], blob[at + 3], blob[at + 4] | blob[at + 5] << 8
            assert packet == 64
            endpoints.append((endpoint, attributes & 3))
        elif kind == 0x0B:  # interface association
            assert length == 8
            iads.append(tuple(blob[at + 2:at + 8]))
        elif kind == 0x24:  # CDC functional descriptor
            functionals.append((blob[at + 2], blob[at:at + length]))
        at += length
    assert at == total

    assert interfaces == [
        (0, 0, 2, 0x08, 0x06, 0x50, 4),  # MSC BOT
        (1, 0, 1, 0x02, 0x0D, 0x00, 5),  # NCM control
        (2, 0, 0, 0x0A, 0x00, 0x01, 0),  # NCM data, alt 0
        (2, 1, 2, 0x0A, 0x00, 0x01, 0),  # NCM data, alt 1
    ]
    assert sorted(endpoints) == sorted([
        (0x01, 2), (0x81, 2),  # MSC bulk OUT/IN
        (0x82, 3),             # NCM interrupt IN
        (0x03, 2), (0x83, 2),  # NCM bulk OUT/IN
    ])
    assert len({address for address, _ in endpoints}) == len(endpoints)
    assert iads == [(1, 2, 0x02, 0x0D, 0x00, 0x00)]

    by_subtype = {subtype: body for subtype, body in functionals}
    assert set(by_subtype) == {0x00, 0x06, 0x0F, 0x1A}
    header = by_subtype[0x00]
    assert len(header) == 5 and (header[3] | header[4] << 8) == 0x0110
    union = by_subtype[0x06]
    assert len(union) == 5 and union[3] == 1 and union[4] == 2
    ethernet = by_subtype[0x0F]
    assert len(ethernet) == 13 and ethernet[3] == 6  # iMACAddress
    assert (ethernet[8] | ethernet[9] << 8) == 1514
    ncm = by_subtype[0x1A]
    assert len(ncm) == 6 and (ncm[3] | ncm[4] << 8) == 0x0100


def check_source():
    source = (ROOT / "main" / "storage.c").read_text(encoding="utf-8")
    seed = source.index("usb_net_mac_string(s_mac_string);")
    install = source.index("tinyusb_driver_install(", seed)
    assert seed < install
    assert '"USB Network", s_mac_string' in source


def main():
    path = Path(sys.argv[1]) if len(sys.argv) > 1 else DEFAULT_BIN
    if not path.exists():
        print(f"SKIP USB descriptor: {path} not built")
        return 0
    data = path.read_bytes()
    device = find_unique(data, DEVICE_SIG, "device descriptor")
    config = find_unique(data, CONFIG_SIG, "configuration descriptor")
    check_device(data, device)
    check_config(data, config)
    check_source()
    print(f"PASS USB descriptor: device 303A:4010, config 0x75 bytes, MSC + NCM, 3 interfaces")
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except AssertionError as error:
        print(f"FAIL USB descriptor: {error}")
        raise SystemExit(1)
