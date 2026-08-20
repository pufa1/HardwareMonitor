#pragma once

#include <string_view>

namespace hardware_monitor {

inline constexpr std::string_view kWebDashboardHtml = R"HTML(<!doctype html>
<html><head><meta name="viewport" content="width=device-width,initial-scale=1">
<meta name="theme-color" content="#101318"><link rel="manifest" href="/manifest.json">
<title>Hardware Monitor</title><style>
:root{color-scheme:dark;font:14px system-ui;background:#101318;color:#e8edf2}
body{margin:0;padding:16px;max-width:1200px;margin:auto}.grid{display:grid;grid-template-columns:repeat(auto-fit,minmax(260px,1fr));gap:12px}
section{background:#1a2029;border:1px solid #2c3745;border-radius:10px;padding:14px}h1{font-size:22px}
.value{font-size:28px;font-weight:700}.cores{display:grid;grid-template-columns:repeat(auto-fit,minmax(110px,1fr));gap:5px}
.core{background:#252e3a;padding:6px;border-radius:5px}input,select{width:100%;box-sizing:border-box}
button{background:#3b82f6;color:white;border:0;border-radius:5px;padding:8px 12px;margin-top:6px}
canvas{width:100%;height:120px;background:#111820;border-radius:6px}.curve{position:relative}.curve canvas{height:220px;touch-action:none}
</style></head><body><h1>Hardware Monitor</h1><div class="grid">
<section><b>CPU</b><div id="cpu" class="value">--%</div><canvas id="cpuChart"></canvas></section>
<section><b>GPU 3D</b><div id="gpu" class="value">--%</div><canvas id="gpuChart"></canvas></section>
<section><b>Package temperature</b><div id="temp" class="value">-- C</div><canvas id="tempChart"></canvas></section>
<section><b>Frame time</b><div id="frame" class="value">-- ms</div><canvas id="frameChart"></canvas></section>
<section><b>Fan RPM</b><div id="fan" class="value">--</div><canvas id="fanChart"></canvas></section>
<section><b>Core loads</b><div id="cores" class="cores"></div></section></div>
<section><b>Fan curve</b><div class="curve"><canvas id="curve" width="700" height="220"></canvas></div>
<label>Channel <input id="channel" value="cpu"></label>
<label>Hysteresis (C) <input id="hyst" type="number" min="0" step=".1" value="3"></label>
<label>Step-up limit (%) <input id="step" type="number" min="1" max="100" value="10"></label>
<button id="applyCurve">Apply fan curve</button></section>
<section><b>Controls</b><button onclick="send({action:'toggle_record'})">Toggle recording</button>
<input id="rt" type="range" min=".1" max="6.5" step=".1" value="1"><button onclick="send({action:'set_rt',value:+rt.value})">Apply RT</button>
<select id="lod"><option>low</option><option selected>medium</option><option>high</option></select>
<button onclick="send({action:'set_lod',value:lod.value})">Apply LOD</button></section>
<section><b>Power tuning</b><label>Core <input id="curveCore" type="number" min="0" value="0"></label>
<label>Curve offset (mV) <input id="curveOffset" type="number" min="-30" max="0" step="1" value="0"></label>
<button onclick="send({action:'set_curve_offset',core:+curveCore.value,offset_mv:+curveOffset.value})">Apply safe offset</button>
<small>Only -30mV through 0mV is accepted unless an explicit unsafe driver policy is enabled.</small></section>
<section><b>Devices</b><div id="devices"></div></section>
<script>
let ws,history={cpu:[],gpu:[],temp:[],frame:[],fan:[]},points=[[30,20],[50,40],[70,70],[85,100]],drag=-1;
const $=id=>document.getElementById(id),send=x=>{if(ws&&ws.readyState===1)ws.send(JSON.stringify(x))};
function push(k,v){let a=history[k];a.push(+v||0);if(a.length>240)a.shift()}
function chart(id,k,color){let c=$(id),x=c.getContext('2d'),w=c.width=c.clientWidth*devicePixelRatio,h=c.height=c.clientHeight*devicePixelRatio;
 x.clearRect(0,0,w,h);x.strokeStyle='#263340';x.strokeRect(0,0,w,h);let a=history[k];if(!a.length)return;
 x.strokeStyle=color;x.lineWidth=2*devicePixelRatio;x.beginPath();a.forEach((v,i)=>{let px=i*w/239,py=h-(Math.min(100,v)/100)*h;i?x.lineTo(px,py):x.moveTo(px,py)});x.stroke()}
function renderCurve(){let c=$('curve'),x=c.getContext('2d'),w=c.width=c.clientWidth*devicePixelRatio,h=c.height=c.clientHeight*devicePixelRatio;
 x.clearRect(0,0,w,h);x.strokeStyle='#526579';x.strokeRect(0,0,w,h);x.strokeStyle='#3b82f6';x.lineWidth=3;
 x.beginPath();points.forEach((p,i)=>{let px=p[0]/100*w,py=h-p[1]/100*h;i?x.lineTo(px,py):x.moveTo(px,py)});x.stroke();
 x.fillStyle='#f59e0b';points.forEach(p=>{x.beginPath();x.arc(p[0]/100*w,h-p[1]/100*h,7*devicePixelRatio,0,7);x.fill()})}
function render(x){$('cpu').textContent=(x.cpu_percent||0).toFixed(1)+'%';$('gpu').textContent=(x.gpu_percent||0).toFixed(1)+'%';
 $('temp').textContent=(x.temperature_c||0).toFixed(1)+' C';$('frame').textContent=(x.frametime_ms||0).toFixed(2)+' ms';$('fan').textContent=(x.fan_rpm||[]).map(v=>v.toFixed(0)).join(', ')||'--';
 push('cpu',x.cpu_percent);push('gpu',x.gpu_percent);push('temp',Math.min(100,x.temperature_c));push('frame',Math.min(100,x.frametime_ms*4));push('fan',Math.min(100,(x.fan_rpm||[0])[0]/50));
 chart('cpuChart','cpu','#22c55e');chart('gpuChart','gpu','#60a5fa');chart('tempChart','temp','#ef4444');chart('frameChart','frame','#f59e0b');chart('fanChart','fan','#a78bfa');
 $('cores').innerHTML=(x.per_core||[]).map((v,i)=>'<div class="core">Core '+i+'<br>'+v.toFixed(1)+'%</div>').join('');
 $('devices').textContent=(x.targets||[]).map(d=>'VID_'+d.vid.toString(16)+' PID_'+d.pid.toString(16)+' '+(d.connected?'connected':'offline')).join(' | ')}
function pointAt(e){let r=$('curve').getBoundingClientRect();return [Math.max(0,Math.min(100,(e.clientX-r.left)/r.width*100)),Math.max(0,Math.min(100,100-(e.clientY-r.top)/r.height*100))]}
$('curve').onpointerdown=e=>{let p=pointAt(e);drag=points.reduce((best,q,i)=>Math.hypot(q[0]-p[0],q[1]-p[1])<Math.hypot(points[best][0]-p[0],points[best][1]-p[1])?i:best,0);$('curve').setPointerCapture(e.pointerId)};
$('curve').onpointermove=e=>{if(drag>=0){points[drag]=pointAt(e);points.sort((a,b)=>a[0]-b[0]);renderCurve()}};
$('curve').onpointerup=()=>drag=-1;
$('applyCurve').onclick=()=>send({action:'set_fan_curve',channel:$('channel').value,points:points.map(p=>p[0].toFixed(1)+':'+p[1].toFixed(0)).join(','),hysteresis:+$('hyst').value,step_up:+$('step').value});
function connect(){ws=new WebSocket((location.protocol==='https:'?'wss://':'ws://')+location.host+'/ws');ws.onmessage=e=>{try{render(JSON.parse(e.data))}catch(_){}};ws.onclose=()=>setTimeout(connect,1500)}renderCurve();connect();
</script><script>if('serviceWorker' in navigator)navigator.serviceWorker.register('/service-worker.js');</script></body></html>)HTML";

inline constexpr std::string_view kWebManifestJson = R"JSON({
 "name":"Hardware Monitor","short_name":"Hardware Monitor","start_url":"/?pwa=1",
 "display":"standalone","background_color":"#101318","theme_color":"#101318",
 "icons":[]
})JSON";

inline constexpr std::string_view kWebServiceWorkerJs = R"JS(
const CACHE='hardware-monitor-v1';
self.addEventListener('install',e=>e.waitUntil(caches.open(CACHE).then(c=>c.addAll(['/','/manifest.json','/service-worker.js']))));
self.addEventListener('fetch',e=>e.respondWith(caches.match(e.request).then(r=>r||fetch(e.request).then(n=>{
 const copy=n.clone();caches.open(CACHE).then(c=>c.put(e.request,copy));return n;
}).catch(()=>caches.match('/')))));
)JS";

} // namespace hardware_monitor
