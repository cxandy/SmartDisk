"""Check supplied netlists/BOM and the actual firmware pin map without Excel dependencies."""
from pathlib import Path
import hashlib
import json
import re
import xml.etree.ElementTree as ET
import zipfile

ROOT = Path(__file__).resolve().parents[1]
HW = ROOT / "hardware"
NS = {"s": "http://schemas.openxmlformats.org/spreadsheetml/2006/main"}

def netlist(path):
    data = json.loads(path.read_text(encoding="utf-8-sig"))
    components = {c["props"]["Designator"]: c for c in data["components"].values()}
    nets = {(ref, str(number)): pin.get("net", "") for ref, c in components.items()
            for number, pin in c["pinInfoMap"].items()}
    return components, nets

def workbook_rows(path):
    with zipfile.ZipFile(path) as z:
        strings = []
        if "xl/sharedStrings.xml" in z.namelist():
            strings = ["".join(t.text or "" for t in si.findall(".//s:t", NS))
                       for si in ET.fromstring(z.read("xl/sharedStrings.xml")).findall("s:si", NS)]
        rows = []
        for row in ET.fromstring(z.read("xl/worksheets/sheet1.xml")).findall(".//s:row", NS):
            values = {}
            for cell in row.findall("s:c", NS):
                column = re.sub(r"\d", "", cell.attrib["r"])
                value = cell.find("s:v", NS)
                text = value.text if value is not None else "".join(t.text or "" for t in cell.findall(".//s:t", NS))
                values[column] = strings[int(text)] if cell.get("t") == "s" else text
            rows.append(values)
        return rows

def main():
    sch, sn = netlist(HW / "Netlist_Schematic1_2026-10-22.enet")
    pcb, pn = netlist(HW / "Netlist_PCB1_2026-10-22.enet")
    assert sn == pn, "Schematic and PCB electrical connections differ"
    rows = workbook_rows(HW / "BOM_Board1_PCB1_2026-10-22.xlsx")
    headers = {name: col for col, name in rows[0].items()}
    parts = {}
    total = 0
    for row in rows[1:]:
        refs = [v.strip() for v in row.get(headers["Designator"], "").split(",") if v.strip()]
        if not refs: continue
        quantity = int(row[headers["Quantity"]])
        assert quantity == len(refs)
        total += quantity
        for ref in refs:
            assert ref not in parts
            parts[ref] = row[headers["Manufacturer Part"]]
    assert set(parts) == set(sch) == set(pcb)
    for ref, part in parts.items():
        assert part == sch[ref]["props"]["Manufacturer Part"] == pcb[ref]["props"]["Manufacturer Part"]
    gpio_nets = {p["net"]: int(p["name"][2:]) for p in sch["U1"]["pinInfoMap"].values()
                 if p["name"].startswith("IO") and p.get("net")}
    # Keep original electrical evidence intact and apply the dated wiring revisions in order.
    revisions = [
        ("pin-revision-2026-10-29.json",
         {"LCD_RST": {"from": 46, "to": 3},
          "MODE_KEY": {"from": 3, "to": 18}}),
        ("pin-revision-2026-12-12.json",
         {"SD_CLK": {"from": 13, "to": 44},
          "SD_CMD": {"from": 12, "to": 38},
          "SD_D0": {"from": 14, "to": 12},
          "SD_D1": {"from": 21, "to": 13},
          "SD_D2": {"from": 10, "to": 14},
          "SD_D3": {"from": 11, "to": 47},
          "LCD_MOSI": {"from": 47, "to": 21},
          "LCD_BL": {"from": 38, "to": 11}}),
        ("pin-revision-2026-12-13.json", {}),
        ("pin-revision-2026-12-13-buttons.json",
         {"MODE_KEY": {"from": 18, "to": 42},
          "SW1": {"from": 5, "to": 39},
          "BOOT0": {"from": 0, "to": 40}}),
    ]
    for name, changes in revisions:
        revision = json.loads((HW / name).read_text(encoding="utf-8"))
        assert revision["base_netlist"] == "Netlist_PCB1_2026-10-22.enet"
        assert revision["gpio_changes"] == changes
        for net, change in changes.items():
            assert gpio_nets[net] == change["from"], f"Revision baseline changed: {net} in {name}"
            gpio_nets[net] = change["to"]
    # The OLED reuses the TFT's backlight and MOSI nets; the netlist itself is
    # not renamed, so map firmware roles onto the archived net names.
    oled = json.loads((HW / "pin-revision-2026-12-13.json").read_text(encoding="utf-8"))
    assert oled["net_roles"] == {"OLED_SCL": "LCD_BL", "OLED_SDA": "LCD_MOSI"}
    assert gpio_nets["LCD_BL"] == 11 and gpio_nets["LCD_MOSI"] == 21
    for ref in oled["removed_components"]:
        assert ref in sch, f"Component removed by OLED revision missing from netlist: {ref}"
    header = (ROOT / "main" / "board.h").read_text()
    macros = {name: int(pin) for name, pin in re.findall(r"#define\s+(PIN_\w+)\s+(\d+)", header)}
    expected = {"USB_DM":"USB_DM", "USB_DP":"USB_DP", "SD_CLK":"SD_CLK", "SD_CMD":"SD_CMD",
                "SD_D0":"SD_D0", "SD_D1":"SD_D1", "SD_D2":"SD_D2", "SD_D3":"SD_D3",
                "OLED_SCL":"LCD_BL", "OLED_SDA":"LCD_MOSI", "BUTTON_LEFT":"MODE_KEY",
                "BUTTON_RIGHT":"SW1", "BUTTON_CENTER":"BOOT0"}
    for macro, net in expected.items():
        assert macros["PIN_" + macro] == gpio_nets[net], f"Wrong GPIO for {net}"
        assert net not in oled["unused_nets"], f"Firmware still drives removed TFT net {net}"
    pins = [macros["PIN_" + macro] for macro in expected]
    assert len(pins) == len(set(pins)), "Firmware GPIO assignments overlap"
    assert macros["PIN_BUTTON_LEFT"] == 42
    assert macros["PIN_BUTTON_RIGHT"] == 39
    assert macros["PIN_BUTTON_CENTER"] == 40
    assert 46 not in pins and 3 not in pins
    assert not any(name.startswith("PIN_LCD_") for name in macros), "TFT pin macros left in board.h"
    assert sch["LCD1"]["props"]["Manufacturer Part"] == "N096-1608TBBIG11-H13"
    assert sch["U1"]["props"]["Manufacturer Part"] == "ESP32-S3-WROOM-1-N8R8"
    assert not sn[("J3", "9")], "Card detect topology changed"
    assert len(sch) == 39 and len(sn) == 155 and total == 39
    print(f"PASS hardware: {len(sch)} components, {len(sn)} pins, {total} BOM quantity, {len(expected)} firmware GPIOs")
    for path in sorted(HW.iterdir()):
        if path.is_file(): print(hashlib.sha256(path.read_bytes()).hexdigest(), path.name)

if __name__ == "__main__": main()
