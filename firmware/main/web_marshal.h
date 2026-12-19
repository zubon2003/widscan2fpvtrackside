// マーシャル画面 (http://<IP>:5000/marshal)。RotorHazard のマーシャル画面と同じ操作:
//   - 再計算 (Recalculate): calibration.js の compute_laps (RotorHazard の computeLaps と同じ)。手動 (1) と API (4) の周回は残す
//   - Auto Adjust: calibration.js の suggest_calibration_with_reason で EnterAt/ExitAt を決めて再計算
//   - 保存 (Save Laps): 席の周回と EnterAt/ExitAt を保存し、Connector と同じく ts_race_marshal で FPVTrackside に送る
//   - Save EnterAt/ExitAt to Node / Load from Node
#pragma once

static const char kMarshalUi[] = R"HTML(<!doctype html>
<html lang="en"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>ws2trackside Marshal</title>
<style>
:root{--bg:#111418;--fg:#e6e6e6;--mut:#8a93a0;--card:#1b2027;--line:#2c333d;--acc:#4fb3ff}
body{margin:0;background:var(--bg);color:var(--fg);font:14px system-ui,sans-serif}
header{padding:10px 14px;border-bottom:1px solid var(--line);display:flex;flex-wrap:wrap;gap:10px;align-items:center}
h1{font-size:16px;margin:0}a{color:var(--acc)}main{padding:12px;max-width:1200px;margin:auto}
select,input{background:#0b0d10;color:var(--fg);border:1px solid var(--line);border-radius:4px;padding:4px}
input[type=number]{width:64px}
button{background:#263040;color:var(--fg);border:1px solid var(--line);border-radius:4px;padding:5px 10px;cursor:pointer}
button.on,.seat.on{background:var(--acc);color:#000}button.primary{background:#2f6f3e}
.row{display:flex;flex-wrap:wrap;gap:8px;align-items:center;margin:8px 0}
.mut{color:var(--mut)}#wrap{overflow-x:auto;background:var(--card);border-radius:8px}
canvas{display:block;touch-action:pan-x}table{border-collapse:collapse;margin-top:10px}td,th{padding:4px 10px;border-bottom:1px solid var(--line);text-align:right}
tr.del td{color:#ff6b6b;text-decoration:line-through}tr.del td:last-child{text-decoration:none}#msg{min-height:1.4em}
</style></head><body>
<header><h1>Marshal</h1><select id="race"></select><span id="info" class="mut"></span>
<a href="/">← Calibration</a></header>
<main>
<div class="row" id="seats"></div>
<div class="row">
 EnterAt <input id="en" type="number"> ExitAt <input id="ex" type="number">
 <button onclick="recalc()">Recalculate</button>
 <button onclick="autoAdjust()" title="RotorHazard's automatic EnterAt/ExitAt calibration from this pilot's RSSI history">Auto Adjust</button>
 <button onclick="loadNode()">Load from Node</button><button onclick="saveNode()">Save EnterAt/ExitAt to Node</button>
 Min lap (s) <input id="ml" type="number" step="1" min="0" title="RotorHazard's Minimum Lap Time, used by Auto Adjust (RotorHazard default 10)">
 <button id="addb" onclick="toggleAdd()">Add lap</button>
 Zoom <select id="zoom" onchange="draw()"><option selected>5</option><option>10</option><option>20</option><option>60</option><option>150</option><option>400</option></select> px/s
</div>
<div id="wrap"><canvas id="cv" height="280"></canvas></div>
<p class="mut">As on RotorHazard's Marshal page: Recalculate finds this pilot's laps again from the RSSI history with the EnterAt/ExitAt above (manual and API laps are kept).
Drag the red (EnterAt) or yellow (ExitAt) line to change them and recalculate. Auto Adjust is RotorHazard's automatic calibration.
Click a lap line, or Delete / Restore in the table, to remove or restore a lap. With "Add lap" on, click the graph to add a manual lap there.
Save Laps stores this pilot's laps and EnterAt/ExitAt and sends the laps to FPVTrackside. Save EnterAt/ExitAt to Node sets the receiver's values for the next race.</p>
<div class="row"><button onclick="loadSeat(seat)">Discard Changes</button><button class="primary" onclick="saveLaps()">Save Laps</button>
 <button onclick="dlJson()">Download JSON</button><span id="msg"></span></div>
<table><thead><tr><th>Lap</th><th>Time stamp</th><th>Lap time</th><th>Source</th><th>Peak</th><th></th></tr></thead><tbody id="tb"></tbody></table>
</main>
<script src="/calibration.js"></script>
<script>
const PC=['#ff4d4d','#3fd34f','#3d8bff','#ffd23f','#b07cff','#ff924c','#52e3e1','#f15bb5'];let C=Array(8).fill(PC[0]);
const SRC=['Realtime','Manual','Recalc','Automatic','API'];
const esc=t=>String(t).replace(/[&<>"]/g,c=>({'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;'}[c]));
let meta=null,hist=null,seat=-1,run=null,laps=[],calc=[],HV=[],HT=[],addMode=false,pps=5;
const $=id=>document.getElementById(id);
const fmt=ms=>{ms=Math.round(ms);const s=ms<0?'-':'';ms=Math.abs(ms);return s+Math.floor(ms/60000)+':'+String(Math.floor(ms%60000/1000)).padStart(2,'0')+'.'+String(ms%1000).padStart(3,'0')};
$('ml').value=localStorage.getItem('rh_min_lap_s')||10;$('ml').onchange=()=>localStorage.setItem('rh_min_lap_s',$('ml').value);
// 起動直後は P4 が SD のレースを読んでいる途中 (indexing)。読み終わるまで 2 秒ごとに一覧を取り直す
async function list(){const r=await (await fetch('/api/races')).json();const s=$('race'),keep=s.value;
 if(!r.sd){s.innerHTML='<option>No SD card</option>';return}
 if(r.indexing)setTimeout(list,2000);
 s.innerHTML=(r.indexing?'<option disabled>Reading races on the SD card...</option>':'')+r.races.map(x=>`<option value="${x.id}">#${x.seq||0} ${esc(x.race_name||'')} R${x.round_number||0}-${x.race_number||0} ${esc((x.pilots||[]).join(', '))}${x.runs>1?' (rerun '+x.runs+')':''}${x.reset?' (reset in FPVTrackside)':''}</option>`).join('');
 s.onchange=loadRace;if(keep&&r.races.some(x=>x.id===keep)){s.value=keep;return}if(r.races.length){s.value=r.races[0].id;loadRace()}}
async function loadRace(){const id=$('race').value;$('msg').textContent='Loading...';
 meta=await (await fetch('/api/race?id='+encodeURIComponent(id))).json();hist=await (await fetch('/api/hist?id='+encodeURIComponent(id))).json();
 const ss=meta.seats||[];ss.slice().sort((a,b)=>a.frequency-b.frequency||a.node_index-b.node_index).forEach((s,k)=>C[s.node_index]=PC[k]);
 $('seats').innerHTML=ss.map(s=>`<button class="seat" id="s${s.node_index}" onclick="loadSeat(${s.node_index})"><span style="color:${C[s.node_index]}">●</span> ${s.node_index+1}: ${esc(s.callsign||'(no pilot)')} ${s.frequency}MHz${s.marshaled?' ✓':''}</button>`).join('');
 $('info').textContent=`gain ${meta.gain}`;$('msg').textContent=meta.reset?'This race was reset in FPVTrackside. Laps are saved here but not sent.':'';
 if(ss.length)loadSeat(ss[0].node_index)}
function loadSeat(n){seat=n;document.querySelectorAll('.seat').forEach(b=>b.classList.toggle('on',b.id==='s'+n));
 run=(meta.seats||[]).find(s=>s.node_index===n);const h=((hist&&hist.seats)||[]).find(s=>s.node_index===n)||{history_values:[],history_times:[]};
 HV=h.history_values;HT=h.history_times;$('en').value=run.enter_at;$('ex').value=run.exit_at;
 laps=run.laps.map(l=>({...l}));calc=[];draw()}
const minLapMs=()=>Math.max(0,+$('ml').value||0)*1000;
// RotorHazard の recalcRace: 再計算した周回 + 手動・API の周回
function recalc(){if(!run)return;calc=RHCalibration.compute_laps(HV,HT,meta.start_time,+$('en').value,+$('ex').value,true,0,minLapMs(),0,0);
 laps=RHCalibration.replacement_laps(calc,laps);draw()}
function autoAdjust(){if(!run)return;if(!HV.length){$('msg').textContent='Auto calibration found no RSSI data for this pilot';return}
 const [res,reason]=RHCalibration.suggest_calibration_with_reason(HV,HT,meta.start_time,true,0,minLapMs(),0,0,0);
 if(!res){$('msg').textContent={no_history:'Auto calibration found no RSSI data for this pilot',weak_signal:'Auto calibration found the RSSI signal too weak to show gate passes',
  no_gate_passes:'Auto calibration could not determine valid gate passes in the RSSI data'}[reason]||'Auto calibration could not determine values';return}
 $('en').value=res.enter_at;$('ex').value=res.exit_at;recalc();$('msg').textContent=`Auto Adjust: EnterAt ${res.enter_at}, ExitAt ${res.exit_at}, ${res.lap_count} laps (band ${res.band[0]}-${res.band[1]})`}
async function loadNode(){const s=await (await fetch('/api/state')).json();const n=s.nodes[seat];if(!n)return;$('en').value=n.en;$('ex').value=n.ex;recalc()}
async function saveNode(){await fetch(`/api/set?n=${seat}&en=${+$('en').value}&ex=${+$('ex').value}`);$('msg').textContent='EnterAt/ExitAt saved to node '+(seat+1)}
function toggleAdd(){addMode=!addMode;$('addb').classList.toggle('on',addMode)}
function x2t(x){return x/pps+T0}let T0=0;
const ofY=(v,H)=>H-20-v/255*(H-30),yOf=(yy,H)=>Math.round(Math.max(0,Math.min(255,(H-20-yy)/(H-30)*255)));
function draw(){pps=+$('zoom').value;const cv=$('cv');if(!run)return;const st=meta.start_time;
 const t1=HT.length?HT[HT.length-1]-st:(laps.length?laps[laps.length-1].lap_time_stamp/1000:10);
 T0=Math.min(HT.length?HT[0]-st:0,0);const dur=Math.max(1,t1-T0);cv.width=Math.min(30000,Math.max($('wrap').clientWidth,dur*pps+20));pps=(cv.width-20)/dur;
 const g=cv.getContext('2d'),W=cv.width,H=cv.height,y=v=>ofY(v,H);g.clearRect(0,0,W,H);
 g.fillStyle='#8a93a0';g.font='11px sans-serif';g.strokeStyle='#2c333d';
 const step=pps<30?10:pps<100?5:1;for(let s=Math.ceil(T0/step)*step;s<=T0+dur;s+=step){const x=(s-T0)*pps;g.beginPath();g.moveTo(x,0);g.lineTo(x,H-18);g.stroke();g.fillText(s+'s',x+2,H-5)}
 const zx=(0-T0)*pps;g.strokeStyle='#fff';g.setLineDash([2,3]);g.beginPath();g.moveTo(zx,0);g.lineTo(zx,H-18);g.stroke();g.setLineDash([]);
 g.fillStyle='rgba(79,179,255,0.12)';calc.forEach(c=>{const a=(c.crossingStart-st-T0)*pps,b=(c.crossingEnd-st-T0)*pps;g.fillRect(a,10,Math.max(1,b-a),H-28)});
 [['en','#ff6b6b','EnterAt'],['ex','#ffc94f','ExitAt']].forEach(([k,c,name])=>{const v=+$(k).value;g.strokeStyle=c;g.lineWidth=ldrag===k?3:2;g.beginPath();g.moveTo(0,y(v));g.lineTo(W,y(v));g.stroke();
  g.fillStyle=c;g.font='bold 12px sans-serif';const ty=k==='en'?y(v)-4:y(v)+13;for(let x=4;x<W;x+=400)g.fillText(name+' '+$(k).value,x,ty)});g.lineWidth=1;g.font='11px sans-serif';
 g.strokeStyle=C[seat];g.lineWidth=1.2;g.beginPath();for(let k=0;k<HV.length;k++){const X=(HT[k]-st-T0)*pps;k?g.lineTo(X,y(HV[k])):g.moveTo(X,y(HV[k]))}g.stroke();g.lineWidth=1;
 laps=RHCalibration.with_lap_times(laps);let n=0;
 laps.forEach(l=>{const X=(l.lap_time_stamp/1000-T0)*pps;g.strokeStyle=l.deleted?'#ff6b6b':'#5fd068';if(l.deleted)g.setLineDash([4,4]);g.beginPath();g.moveTo(X,10);g.lineTo(X,H-18);g.stroke();g.setLineDash([]);
  g.fillStyle=g.strokeStyle;g.fillText(l.deleted?'×':(n===0?'0':n)+(n?' '+(l.lap_time/1000).toFixed(2):''),X+3,12);if(!l.deleted)n++});
 table()}
function table(){let n=0;$('tb').innerHTML=laps.map((l,i)=>{const num=l.deleted?'-':n;if(!l.deleted)n++;
 return `<tr class="${l.deleted?'del':''}"><td>${num}</td><td>${fmt(l.lap_time_stamp)}</td><td>${l.deleted?'-':fmt(l.lap_time)}</td><td>${SRC[l.source]||l.source}</td><td>${l.peak_rssi==null?'':l.peak_rssi}</td><td><button onclick="toggleLap(${i})">${l.deleted?'Restore':'Delete'}</button></td></tr>`}).join('')}
function toggleLap(i){laps[i].deleted=!laps[i].deleted;draw()}
// EnterAt / ExitAt の線のドラッグ。離したら再計算する (RotorHazard の setEnterExit と同じ)
let ldrag=null,dragged=false;
function nearThr(yy){if(!run)return null;const H=$('cv').height,de=Math.abs(yy-ofY(+$('en').value,H)),dx=Math.abs(yy-ofY(+$('ex').value,H));
 return Math.min(de,dx)<=8?(de<=dx?'en':'ex'):null}
$('cv').addEventListener('pointerdown',e=>{dragged=false;const k=nearThr(e.offsetY);if(!k)return;ldrag=k;e.target.setPointerCapture(e.pointerId);e.preventDefault()});
$('cv').addEventListener('pointermove',e=>{if(!ldrag){e.target.style.cursor=nearThr(e.offsetY)?'ns-resize':'default';return}
 const v=yOf(e.offsetY,e.target.height),a=$('en'),b=$('ex');
 if(ldrag==='en')a.value=Math.max(v,+b.value);else b.value=Math.min(v,+a.value);dragged=true;draw()});
const endDrag=()=>{if(!ldrag)return;ldrag=null;if(dragged)recalc();else draw()};
$('cv').addEventListener('pointerup',endDrag);$('cv').addEventListener('pointercancel',endDrag);
$('cv').addEventListener('click',e=>{if(dragged){dragged=false;return}const r=e.target.getBoundingClientRect(),x=e.clientX-r.left,t=x2t(x);
 let best=-1,bd=8;laps.forEach((l,i)=>{const d=Math.abs((l.lap_time_stamp/1000-T0)*pps-x);if(d<bd){bd=d;best=i}});
 if(best>=0&&!addMode){toggleLap(best);return}
 if(addMode&&t>0){laps.push({lap_time_stamp:t*1000,peak_rssi:null,source:1,deleted:false});draw()}});   // RotorHazard の addManualLap
async function saveLaps(){if(!run)return;$('msg').textContent='Saving...';
 const body={node_index:seat,enter_at:+$('en').value,exit_at:+$('ex').value,laps:laps.map(l=>({lap_time_stamp:l.lap_time_stamp,lap_time:l.lap_time,peak_rssi:l.peak_rssi==null?null:l.peak_rssi,source:l.source,deleted:!!l.deleted}))};
 const r=await (await fetch('/api/marshal?id='+encodeURIComponent($('race').value),{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify(body)})).json();
 $('msg').textContent=(r.ok?'Saved':'Save failed')+(r.sent?' / Sent to FPVTrackside':'')+(r.error?' / '+r.error:'');
 if(r.ok){run.laps=body.laps;run.enter_at=body.enter_at;run.exit_at=body.exit_at;run.marshaled=true;const b=$('s'+seat);if(b&&!b.textContent.includes('✓'))b.innerHTML+=' ✓'}}
function dlJson(){if(!meta)return;const m=JSON.parse(JSON.stringify(meta));m.history=hist;const a=document.createElement('a');
 a.href=URL.createObjectURL(new Blob([JSON.stringify(m)],{type:'application/json'}));a.download=`race${meta.seq||0}_R${meta.round_number||0}-${meta.race_number||0}.json`;a.click();setTimeout(()=>URL.revokeObjectURL(a.href),1000)}
window.addEventListener('resize',draw);list();
</script></body></html>)HTML";
