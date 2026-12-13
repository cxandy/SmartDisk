"""Local UI-only fixture. No SD, USB or firmware backend is exercised.

Run python tests/preview_web.py, open http://127.0.0.1:8765.
Demo password: DEMO1234DEMO1234. Loopback-only, stopped with Ctrl+C.
"""
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
import json
from urllib.parse import urlsplit, parse_qs

ROOT = Path(__file__).resolve().parents[1]
DISPLAY = dict(rotation=0, brightness=100,
               mirror_x=False, mirror_y=False, invert=False,
               calibrated=False)

class Handler(BaseHTTPRequestHandler):
    def log_message(self, *_): pass
    def reply(self, data, status=200, kind="application/json; charset=utf-8", cookie=None):
        if not isinstance(data, bytes): data = json.dumps(data, ensure_ascii=False).encode()
        self.send_response(status)
        self.send_header("Content-Type", kind)
        self.send_header("Content-Length", str(len(data)))
        self.send_header("Cache-Control", "no-store")
        if cookie: self.send_header("Set-Cookie", cookie)
        self.end_headers()
        self.wfile.write(data)
    def do_GET(self):
        route = urlsplit(self.path).path
        if route == "/":
            data = (ROOT / "web/index.html").read_text(encoding="utf-8").replace(
                "文件随身带，手机直接管理", "界面预览 · 模拟数据，未连接硬件")
            return self.reply(data.encode(), kind="text/html; charset=utf-8")
        if "sid=preview" not in self.headers.get("Cookie", ""):
            return self.reply({"error":"请登录"}, 401)
        if route == "/api/session": return self.reply({"csrf":"preview"})
        if route == "/api/status":
            return self.reply(dict(mode="wifi", card_present=True, filesystem="FAT32", card_state="FAT32 mounted for WiFi",
                fs_mounted=True, free=24*1024**3, capacity=32*1024**3, sta_connected=False, ap_ssid="TFReader-DEMO01",
                ap_ip="192.168.4.1", ssid="", ip="", busy=False, ota_active=False, ota_progress=-1,
                uptime=1860, message="UI fixture — not a board test", version="1.2.0",
                usb_read_bps=0, usb_write_bps=0, wifi_rx_bps=128000, wifi_tx_bps=92000,
                ap_clients=2, rssi_dbm=0, smb_enabled=True, smb_ready=False,
                display_level=100, display_contrast=255, display_ready=True,
                display_on=True, display_error=0))
        if route == "/api/config": return self.reply({"wifi_ssid":"", "display":DISPLAY})
        if route == "/api/files":
            path = parse_qs(urlsplit(self.path).query).get("path", ["/"])[0]
            entries = [dict(name="照片",directory=True,size=0),dict(name="使用说明.txt",directory=False,size=14336),
                       dict(name="project-backup.zip",directory=False,size=27488256)] if path == "/" else []
            return self.reply({"entries":entries,"next_offset":-1,"path":path})
        if route == "/api/logs": return self.reply(b"UI fixture: no physical device connected.",kind="text/plain")
        return self.reply({"error":"仅供界面预览"},404)
    def do_POST(self):
        body = self.rfile.read(int(self.headers.get("Content-Length","0")))
        if self.path == "/api/login":
            try: password=json.loads(body)["password"]
            except (ValueError,KeyError): password=""
            if password != "DEMO1234DEMO1234": return self.reply({"error":"预览密码为 DEMO1234DEMO1234"},401)
            return self.reply({"csrf":"preview"},cookie="sid=preview; Path=/; HttpOnly; SameSite=Strict")
        return self.reply({"ok":True,"message":"界面预览，不执行设备操作"})

if __name__ == "__main__":
    print("UI fixture http://127.0.0.1:8765 — password DEMO1234DEMO1234", flush=True)
    ThreadingHTTPServer(("127.0.0.1",8765),Handler).serve_forever()
