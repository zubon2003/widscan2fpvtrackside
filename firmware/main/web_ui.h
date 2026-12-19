// 校正用 Web UI (http://<IP>:5000/)
// 値は RotorHazard と同じ 0..255。破線は RotorHazard の node_peak_rssi / node_nadir_rssi (周波数を変えると測り直す)
#pragma once

static const char kWebUi[] = R"HTML(<!doctype html>
<html lang="en"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>ws2trackside</title>
<style>
:root{--bg:#111418;--fg:#e6e6e6;--mut:#8a93a0;--card:#1b2027;--line:#2c333d;--acc:#4fb3ff}
body{margin:0;background:var(--bg);color:var(--fg);font:14px system-ui,sans-serif}
header{padding:10px 14px;border-bottom:1px solid var(--line);display:flex;flex-wrap:wrap;gap:14px;align-items:center}
h1{font-size:16px;margin:0}.st{color:var(--mut)}.ok{color:#5fd068}.ng{color:#ff6b6b}
main{padding:12px;max-width:1300px;margin:auto}
#cards{display:grid;grid-template-columns:repeat(auto-fill,minmax(min(100%,420px),1fr));gap:12px}
.card{background:var(--card);border-radius:8px;padding:8px 10px;border:2px solid transparent;border-left-width:6px}
.card.in{border-color:#5fd068}.pn{font-size:16px}
.ch{display:flex;flex-wrap:wrap;gap:4px 12px;align-items:center;margin-bottom:6px}
.ch b{font-size:15px}.ch .st b{color:var(--fg);font-size:14px;font-weight:600}
.card canvas{width:100%;height:190px;display:block;background:#0b0d10;border-radius:6px;touch-action:none}
input{width:56px;background:#0b0d10;color:var(--fg);border:1px solid var(--line);border-radius:4px;padding:3px}
button,select{background:#263040;color:var(--fg);border:1px solid var(--line);border-radius:4px;padding:4px 8px;cursor:pointer}
.dot{display:inline-block;width:10px;height:10px;border-radius:5px;margin-right:4px}
.en{color:#ff6b6b}.ex{color:#ffc94f}
#passes{color:var(--mut);margin-top:10px;font-size:13px}
</style></head><body>
<header><h1>ws2trackside <span id="rolename"></span></h1>
<span class="st" title="Split: a sector gate. Register it in FPVTrackside as another RotorHazard timer with Role = Split. Changing this restarts the P4 and changes its address.">Role <select id="role" onchange="setRole(this)"><option value="0">Primary</option><option value="1">Split 1</option><option value="2">Split 2</option><option value="3">Split 3</option></select> <span id="host"></span></span>
<span class="st" title="Host name prefix: the address is <prefix>-primary.local or <prefix>-split1..3.local. Give each set of timers on the same LAN its own prefix; Sync to Splits looks for Splits with this timer's prefix. Changing this restarts the P4.">Name <input id="prefix" size="10" maxlength="20" onkeydown="if(event.key==='Enter')setPrefix()"> <button onclick="setPrefix()">Apply</button></span>
<span id="link" class="st">-</span><span id="ts" class="st">-</span><span id="race" class="st">-</span>
<span class="st">Gain <input id="gain" type="number" min="0" max="83" onkeydown="if(event.key==='Enter')setGain()"> <button onclick="setGain()">Apply</button> <span id="c5g"></span></span>
<label class="st" title="RotorHazard's Adaptive Calibration: when FPVTrackside starts a race, each seat gets the EnterAt/ExitAt of the latest saved race (with laps) on the same seat and frequency, preferring the same pilot. Fix a race on the Marshal page (Auto Adjust, Save) and the pilot's next race uses those values."><input type="checkbox" id="adaptive" onchange="api('adaptive='+(this.checked?1:0));this.blur()"> Adaptive calibration</label>
<span id="syncw" style="display:none"><button onclick="syncSplits()" title="Copy this timer's Gain to the Split timers (<prefix>-split1..3.local). Enter/Exit stay per timer.">Sync to Splits</button> <span id="syncmsg" class="st"></span>
<label class="st" title="Each time FPVTrackside starts a race with pilots (after Adaptive calibration), send this timer's EnterAt/ExitAt to the Split timers (<prefix>-split1..3.local). Seats are matched by frequency."><input type="checkbox" id="autosync" onchange="api('autosync='+(this.checked?1:0));this.blur()"> Auto sync Enter/Exit to Splits</label> <span id="asmsg" class="st"></span></span>
<span id="sd" class="st"></span><a href="/marshal" style="color:var(--acc)">Marshal →</a></header>
<main>
<div id="cards"></div>
<div id="passes"></div>
<p class="st">Values are RotorHazard's 0–255 (Widscan58: 4 = 1 dB). Drag the <span class="en">red line (EnterAt)</span> or the <span class="ex">yellow line (ExitAt)</span>; it is saved when you let go, or type the values and press Save.
The dashed lines are the node's peak and nadir (RotorHazard's node peak / nadir, measured again after a frequency change). The card has a green border while the node reports a crossing.
Passes are detected on the Widscan58 receiver; this timer reads each node every 0.1 s and handles laps the way RotorHazard does.
After a race, the Marshal page has RotorHazard's lap recalculation and Auto Adjust. Gain is Widscan58's RX gain index (0–83). Frequencies are set from FPVTrackside.</p>
</main>
<script>
// 周波数の低い順に赤・緑・青・黄。5 人目からは残りの色
const PC=['#ff4d4d','#3fd34f','#3d8bff','#ffd23f','#b07cff','#ff924c','#52e3e1','#f15bb5'];let col=Array(8).fill(PC[0]);
function colours(nodes){const on=nodes.map((n,i)=>({f:n.f,i})).filter(x=>x.f).sort((a,b)=>a.f-b.f||a.i-b.i);on.forEach((x,k)=>col[x.i]=PC[k])}
const H=300;let hist=[...Array(8)].map(()=>[]);let built=false,last=null;
const hold=Array(8).fill(0);let drag=null;   // drag: {i, k:'en'|'ex'}
const $=id=>document.getElementById(id);
function api(q){return fetch('/api/set?'+q).then(()=>0)}
function hostOf(p,r){return p+(r?'-split'+r:'-primary')}
function restartAs(q,h,msg,undo){if(!confirm(msg+'\nIts address becomes '+h+'.local')){undo();return}
 fetch('/api/set?'+q).then(x=>x.json()).then(j=>{if(!j.ok){alert(j.error||'Failed');undo();return}
  setTimeout(()=>location.href='http://'+h+'.local:'+location.port+location.pathname,8000)})}
function setRole(e){const r=+e.value;e.blur();if(!last)return;
 restartAs('role='+r,hostOf(last.prefix,r),'Restart as '+e.options[e.selectedIndex].text+'?'+(r?'\nIn FPVTrackside, add it as a RotorHazard timer with Role = Split.':''),()=>e.value=last.role)}
function setPrefix(){const e=$('prefix'),p=e.value.trim().toLowerCase();e.blur();if(!last||p===last.prefix)return;
 if(!/^[a-z0-9]([a-z0-9-]{0,18}[a-z0-9])?$/.test(p)){alert('Use 1-20 of a-z, 0-9 and "-" (not at either end)');e.value=last.prefix;return}
 restartAs('prefix='+encodeURIComponent(p),hostOf(p,last.role),'Restart with the name prefix "'+p+'"?\nIn FPVTrackside, change the Host of this timer as well.',()=>e.value=last.prefix)}
// Primary のゲインを Split に送り、読み戻して確かめる (EnterAt/ExitAt はゲートごとに違うので送らない)
async function syncSplits(){if(!last)return;const want=last.gain;
 const m=$('syncmsg');m.className='st';m.textContent='Syncing...';
 const get=async(u)=>{const ac=new AbortController(),t=setTimeout(()=>ac.abort(),3000);try{return await (await fetch(u,{signal:ac.signal,cache:'no-store'})).json()}finally{clearTimeout(t)}};
 const res=await Promise.all([1,2,3].map(async n=>{const b='http://'+hostOf(last.prefix,n)+'.local:'+(location.port||80);
  try{const s=await get(b+'/api/state');if(!s.role)return 'Split '+n+': is set to Primary'}catch(e){return null}
  try{await get(b+'/api/set?gain='+want);const s=await get(b+'/api/state');return 'Split '+n+(s.gain==want?': OK':': values differ')}catch(e){return 'Split '+n+': failed'}}));
 const r=res.filter(x=>x);m.textContent=r.length?r.join(', '):'No Split found ('+last.prefix+'-split1..3.local)';m.className=r.length&&r.every(x=>x.endsWith('OK'))?'ok':'ng'}
function setGain(){const g=$('gain');api('gain='+g.value);g.blur()}
function save(i){const a=$('en'+i),b=$('ex'+i);delete a.dataset.t;delete b.dataset.t;hold[i]=Date.now()+800;api('n='+i+'&en='+(+a.value)+'&ex='+(+b.value))}
function build(){let h='';for(let i=0;i<8;i++){h+=`<div class="card" id="c${i}" style="display:none"><div class="ch">
<b><span class="dot" id="d${i}"></span>${i+1}</b><b class="pn" id="pn${i}"></b><b id="f${i}"></b><span class="st">RSSI <b id="r${i}"></b></span>
<span class="st">Nadir <span id="nd${i}"></span> Peak <span id="pk${i}"></span></span><span class="st" id="hz${i}"></span>
<span class="en">EnterAt <input id="en${i}" type="number" min="0" max="255"></span><span class="ex">ExitAt <input id="ex${i}" type="number" min="0" max="255"></span>
<button onclick="save(${i})">Save</button></div><canvas id="g${i}"></canvas></div>`}
 $('cards').innerHTML=h;for(let i=0;i<8;i++)hookDrag(i);built=true}
const vy=(v,h)=>h-v/255*h,yv=(y,h)=>Math.round(Math.max(0,Math.min(255,(h-y)/h*255)));
function nearLine(i,y,h){const en=+$('en'+i).value,ex=+$('ex'+i).value,de=Math.abs(y-vy(en,h)),dx=Math.abs(y-vy(ex,h));
 const k=de<=dx?'en':'ex';return Math.min(de,dx)<=24?k:null}
function hookDrag(i){const cv=$('g'+i);
 cv.addEventListener('pointerdown',e=>{const k=nearLine(i,e.offsetY,cv.clientHeight);if(!k)return;drag={i,k};cv.setPointerCapture(e.pointerId);e.preventDefault();move(e)});
 cv.addEventListener('pointermove',e=>{if(drag&&drag.i===i)move(e);else cv.style.cursor=nearLine(i,e.offsetY,cv.clientHeight)?'ns-resize':'default'});
 const up=()=>{if(drag&&drag.i===i){drag=null;save(i)}};cv.addEventListener('pointerup',up);cv.addEventListener('pointercancel',up);
 function move(e){const v=yv(e.offsetY,cv.clientHeight),a=$('en'+i),b=$('ex'+i);
  if(drag.k==='en')a.value=v;else b.value=v;a.dataset.t=b.dataset.t=1;draw(i)}}
function draw(i){const cv=$('g'+i),n=last&&last.nodes[i];if(!n||!n.f)return;const dpr=devicePixelRatio||1,W=Math.round(cv.clientWidth*dpr),Ht=Math.round(cv.clientHeight*dpr);
 if(cv.width!==W||cv.height!==Ht){cv.width=W;cv.height=Ht}const g=cv.getContext('2d');g.clearRect(0,0,W,Ht);
 g.strokeStyle='#2c333d';g.lineWidth=1;for(let v=0;v<=256;v+=32){const y=vy(v,Ht);g.beginPath();g.moveTo(0,y);g.lineTo(W,y);g.stroke()}
 g.setLineDash([4*dpr,4*dpr]);g.strokeStyle='#5a6370';[n.nd,n.pk].forEach(v=>{if(!v)return;const y=vy(v,Ht);g.beginPath();g.moveTo(0,y);g.lineTo(W,y);g.stroke()});g.setLineDash([]);
 const a=hist[i];g.strokeStyle=col[i];g.lineWidth=1.5*dpr;g.beginPath();a.forEach((v,k)=>{const x=W-(a.length-1-k)/(H-1)*W,y=vy(v,Ht);k?g.lineTo(x,y):g.moveTo(x,y)});g.stroke();
 g.font=(11*dpr)+'px system-ui';[['en','#ff6b6b','EnterAt'],['ex','#ffc94f','ExitAt']].forEach(([k,c,t])=>{const v=+$(k+i).value,y=vy(v,Ht),on=drag&&drag.i===i&&drag.k===k;
  g.strokeStyle=c;g.lineWidth=(on?3:2)*dpr;g.beginPath();g.moveTo(0,y);g.lineTo(W,y);g.stroke();g.fillStyle=c;
  g.fillText(t+' '+v,4*dpr,k==='en'?Math.max(12*dpr,y-4*dpr):Math.min(Ht-4*dpr,y+13*dpr))})}
// 応答が返らないリクエストを待ち続けるとポーリングが止まるので、1.5 秒で打ち切って次を出す
let timeouts=0;
async function poll(){const ac=new AbortController(),to=setTimeout(()=>ac.abort(),1500);
try{const s=await (await fetch('/api/state',{signal:ac.signal,cache:'no-store'})).json();last=s;if(!built)build();
const L=$('link');L.textContent='Widscan58: '+(s.online?'API '+s.api+' '+s.fwv:'OFFLINE')+' / select '+s.cnt.select+' bad '+s.cnt.bad+' write '+s.cnt.write+(s.powerCycles?' / power cycles '+s.powerCycles:'')+(timeouts?' / web timeouts '+timeouts:'');L.className=s.online?'ok':'ng';
const T=$('ts');T.textContent='FPVTrackside clients: '+s.clients;T.className=s.clients?'ok':'st';
$('race').textContent='Race: '+s.race+(s.race!=='ready'?', '+s.laps+' laps':'')+(s.lean?' (Prevent Race Saving)':'');
const S=$('sd');S.textContent=s.sd?'SD OK':'No SD';S.className=s.sd?'ok':'ng';
const ad=$('adaptive');if(document.activeElement!==ad)ad.checked=s.adaptive;
const as=$('autosync');if(document.activeElement!==as)as.checked=s.autosync;const am=$('asmsg');am.textContent=s.autosync&&s.syncResult?'('+s.syncResult+')':'';am.className=/^(Split \d: OK(, |$))+$/.test(s.syncResult)?'ok':'st';
const gi=$('gain');if(document.activeElement!==gi)gi.value=s.gain;
const cg=$('c5g');cg.textContent=s.online?(s.sentGain===s.gain?'sent':'not sent yet'):'';cg.className=s.sentGain===s.gain?'ok':'ng';
const ro=$('role');if(document.activeElement!==ro)ro.value=s.role;$('rolename').textContent=s.role?'Split '+s.role:'Primary';$('host').textContent=s.host+'.local';const pi=$('prefix');if(document.activeElement!==pi)pi.value=s.prefix;$('syncw').style.display=s.role?'none':'';
colours(s.nodes);
s.nodes.forEach((n,i)=>{hist[i].push(n.r);if(hist[i].length>H)hist[i].shift();
 const c=$('c'+i);c.style.display=n.f?'':'none';c.className='card'+(n.x?' in':'');if(!n.f){hist[i].length=0;return}
 $('f'+i).textContent=n.f+' MHz';c.style.borderLeftColor=col[i];$('d'+i).style.background=col[i];
 const pn=$('pn'+i);pn.textContent=n.p||'';pn.style.color=col[i];$('r'+i).textContent=n.r;$('nd'+i).textContent=n.nd;$('pk'+i).textContent=n.pk;$('hz'+i).textContent=n.hz+' reads/s';
 ['en','ex'].forEach(k=>{const e=$(k+i);if(document.activeElement!==e&&!e.dataset.t&&!(drag&&drag.i===i)&&Date.now()>hold[i])e.value=n[k]});
 draw(i)});
$('passes').textContent='Recent passes: '+s.passes.map(p=>`N${p.n+1} ${p.t.toFixed(2)}s pk${p.pk}${p.lap?'':'(not counted)'}`).join('  ');
}catch(e){if(e.name==='AbortError')++timeouts;$('link').textContent=e.name==='AbortError'?'No reply ('+timeouts+')':'Connection error'}
clearTimeout(to);setTimeout(poll,100)}
document.addEventListener('input',e=>{if(e.target.id&&/^e[nx]\d$/.test(e.target.id)){e.target.dataset.t=1;draw(+e.target.id.slice(2))}});
document.addEventListener('keydown',e=>{if(e.key==='Enter'&&e.target.id&&/^e[nx]\d$/.test(e.target.id)){save(+e.target.id.slice(2));e.target.blur()}});
poll();
</script></body></html>)HTML";
