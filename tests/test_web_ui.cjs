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
  if(!nodes.has(id)) nodes.set(id,{value:'',textContent:'',className:'',disabled:false,checked:false,files:[],style:{},children:[],listeners:{},
    classList:{add(){},remove(){},toggle(){}},
    addEventListener(type,fn){this.listeners[type]=fn;},
    focus(){},
    querySelector(){return {disabled:false};},
    replaceChildren(){this.children=[];},
    append(child){this.children.push(child);}});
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

  // Wi-Fi scan list, test-connect success notice, and password checks.
  context.fetch = async url => url==='/api/wifi/scan' ?
    {ok:true,status:200,json:async()=>({ok:true,networks:[{ssid:'Home',rssi:-41,secure:true},{ssid:'Cafe',rssi:-70,secure:false}]})} :
    {ok:true,status:200,json:async()=>({ok:true,message:'试连成功（IP 192.168.1.20），已保存'})};
  await node('wifi-scan').listeners.click({preventDefault(){}});
  const list = node('wifi-scan-list');
  assert.equal(list.children.length,3);
  assert.match(list.children[1].textContent,/Home · -41 dBm · 加密/);
  assert.equal(node('wifi-scan').disabled,false);
  assert.equal(node('wifi-scan').textContent,'扫描');
  context.fetch = async () => ({ok:true,status:200,json:async()=>({mode:'wifi',card_present:true,
    filesystem:'FAT32',card_state:'ready',fs_mounted:false,free:0,capacity:0,
    sta_connected:true,ap_active:false,ap_clients:0,rssi_dbm:-41,ssid:'Home',
    ip:'192.168.1.20',ap_ssid:'TFReader',ap_ip:'192.168.4.1',wifi_test:2,
    usb_read_bps:0,usb_write_bps:0,wifi_rx_bps:0,wifi_tx_bps:0,
    smb_enabled:true,busy:false,ota_active:false,uptime:60,message:'',version:'1.10.0'})});
  await vm.runInContext('pollStatus()',context);
  assert.match(node('notice').textContent,/试连成功/);
  node('wifi-ssid').value='Home';
  node('wifi-password').value='secret123';
  context.fetch = async url => ({ok:url==='/api/wifi',status:200,json:async()=>({ok:true,message:'试连成功（IP 192.168.1.20），已保存'})});
  await node('wifi-form').listeners.submit({preventDefault(){}});
  assert.equal(node('wifi-password').value,'');
  assert.match(node('notice').textContent,/试连成功/);
  console.log('Web UI: DOM, OLED brightness, throughput, WiFi scan and test-connect: PASS');
})().catch(error=>{console.error(error);process.exitCode=1;});
