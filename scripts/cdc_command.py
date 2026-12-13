"""Send a physical USB diagnostic command, redacting passwords from output."""
import argparse,json,re,time,sys
sys.stdout.reconfigure(encoding="utf-8",errors="replace")
from pathlib import Path
import serial
from serial.tools import list_ports
ROOT=Path(__file__).resolve().parents[1]
parser=argparse.ArgumentParser();parser.add_argument('command',choices=['status','setup','wifi','usb','help']);parser.add_argument('--port');parser.add_argument('--seconds',type=float,default=2)
args=parser.parse_args()
ports=[p.device for p in list_ports.comports() if p.vid==0x303a and p.pid==0x4002]
port=args.port or (ports[0] if len(ports)==1 else None)
if not port:raise SystemExit('Cannot uniquely identify the Wireless TF CDC port')
with serial.Serial(port,115200,timeout=.2) as ser:
 ser.dtr=True;ser.write((args.command+'\n').encode());end=time.monotonic()+args.seconds;data=bytearray()
 while time.monotonic()<end:data.extend(ser.read(ser.in_waiting or 1))
text=data.decode('utf8','replace')
password=re.search(r'Device/AP password: ([^\r\n]+)',text)
if password:
 ap=re.search(r'AP: ([^\r\n]+)',text)
 (ROOT/'test-results/device-access.private.json').write_text(json.dumps({'device_password':password[1],'ap_ssid':ap[1] if ap else None,'port':port}),encoding='utf8')
text=re.sub(r'(Device/AP password: )[^\r\n]+',r'\1[REDACTED]',text)
with (ROOT/'test-results/integration-console.log').open('a',encoding='utf8') as f:f.write('\nCOMMAND '+args.command+'\n'+text)
print(text)
