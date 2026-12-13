// Execute the actual inline UI script with a tiny DOM stub; no browser install needed.
const fs = require('node:fs');
const path = require('node:path');
const vm = require('node:vm');
const assert = require('node:assert/strict');
const html = fs.readFileSync(path.join(__dirname, '../web/index.html'), 'utf8');
const script = html.match(/<script>([\s\S]*?)<\/script>/)[1];
const ids = new Set([...html.matchAll(/\bid="([^"]+)"/g)].map(match=>match[1]));
const nodes = new Map();
function node(id) {
  assert(ids.has(id), 'JS references absent HTML id: '+id);
  if(!nodes.has(id)) nodes.set(id,{value:'',textContent:'',className:'',disabled:false,checked:false,files:[],style:{},classList:{add(){},remove(){},toggle(){}},addEventListener(){},replaceChildren(){},append(){}});
  return nodes.get(id);
}
const documentElement = {dataset:{}};
const context = vm.createContext({document:{documentElement,getElementById:node,querySelectorAll:()=>[],createElement:()=>({addEventListener(){},append(){}})},window:{addEventListener(){}},TextEncoder,Number,console,setInterval:()=>1,clearInterval(){},fetch:async()=>({ok:false,status:401,json:async()=>({error:'logged out'})})});
new vm.Script(script,{filename:'web/index.html'}).runInContext(context);
assert.equal(vm.runInContext('byteCount(0)',context),'0 B');
assert.equal(vm.runInContext('byteCount(1024)',context),'1.0 KiB');
assert.equal(vm.runInContext('byteCount(4294967295)',context),'4.0 GiB');
assert.equal(vm.runInContext('childPath("/", "数据.txt")',context),'/数据.txt');
assert.equal(vm.runInContext('childPath("/one", "数据.txt")',context),'/one/数据.txt');
assert(!script.includes('.innerHTML'), 'File/network data must be rendered as text, not HTML');
(async()=>{
  context.fetch = async url => ({ok:true,status:200,json:async()=>url==='/api/config' ?
    {wifi_ssid:'Lab',display:{rotation:90,brightness:42,
      mirror_x:false,mirror_y:true,invert:false,calibrated:false}} :
    {mode:'wifi',card_present:true,filesystem:'FAT32',card_state:'ready',fs_mounted:false,
      free:0,capacity:0,sta_connected:true,ap_active:true,ap_clients:2,rssi_dbm:-55,
      ssid:'Lab',ip:'192.168.1.10',ap_ssid:'TFReader',ap_ip:'192.168.4.1',
      usb_read_bps:8192,usb_write_bps:4096,wifi_rx_bps:1024,wifi_tx_bps:2048,
      smb_enabled:true,display_level:42,display_contrast:107,display_ready:true,
      display_on:true,display_error:0,
      busy:false,ota_active:false,uptime:120,message:'',version:'1.2.0'}});
  await vm.runInContext('loadConfig()',context);
  assert.equal(node('rotation').value,90);
  assert.equal(node('mirror-y').checked,true);
  assert.equal(node('invert').checked,false);
  assert.equal(node('brightness-range').value,42);
  await vm.runInContext('pollStatus()',context);
  assert.equal(node('wifi-clients').textContent,'2 台');
  assert.match(node('wifi-state').textContent,/-55 dBm/);
  assert.match(node('usb-speed').textContent,/8.0 KiB/);
  assert.match(node('wifi-speed').textContent,/1.0 KiB/);
  assert.match(node('backlight-status').textContent,/42% · 对比度 107\/255/);
  console.log('Web UI: DOM, OLED brightness, throughput and WiFi status: PASS');
})().catch(error=>{console.error(error);process.exitCode=1;});
