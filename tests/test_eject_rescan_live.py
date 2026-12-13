"""Live test: run in Wi-Fi mode after the PC has obtained an AP address."""
from pathlib import Path
import json,urllib.request,http.cookiejar,time
root=Path(__file__).resolve().parents[1]
access=json.loads((root/'test-results/device-access.private.json').read_text(encoding='utf8'))
client=urllib.request.build_opener(urllib.request.ProxyHandler({}),urllib.request.HTTPCookieProcessor(http.cookiejar.CookieJar()))
with client.open(urllib.request.Request('http://192.168.4.1/api/login',data=json.dumps({'password':access['device_password']}).encode(),headers={'Content-Type':'application/json'}),timeout=10) as f:csrf=json.load(f)['csrf']
def status():
    with client.open('http://192.168.4.1/api/status',timeout=10) as f:return json.load(f)
def post(path):
    with client.open(urllib.request.Request('http://192.168.4.1'+path,data=b'{}',headers={'Content-Type':'application/json','X-CSRF-Token':csrf}),timeout=10) as f:return json.load(f)
def wait_for(predicate):
    end=time.monotonic()+12
    while time.monotonic()<end:
        result=status()
        if predicate(result):return result
        time.sleep(.2)
    raise AssertionError(result)
wait_for(lambda s:s['smb_ready'])
post('/api/eject');wait_for(lambda s:not s['fs_mounted'] and not s['smb_ready'])
post('/api/rescan');mounted=wait_for(lambda s:s['fs_mounted'] and s['smb_ready'])
report={'success':True,'safe_eject_with_idle_smb':True,'rescan_remount_restarts_smb':True,'filesystem_after_rescan':mounted['filesystem'],'mode_after_rescan':mounted['mode']}
(root/'test-results/eject-rescan-results.json').write_text(json.dumps(report,indent=2))
print(json.dumps(report))
