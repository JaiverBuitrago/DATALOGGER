/**
 * @file web_ui.h
 * @brief Embedded zero-build Web UI (PROGMEM) for DATALOGGER ESP32-S3.
 */
#ifndef WEB_UI_H
#define WEB_UI_H

#include <Arduino.h>

static const char INDEX_HTML[] PROGMEM = R"rawliteral(<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>DATALOGGER</title>
<style>
:root{
  --bg:#0f172a;--panel:#1e293b;--panel2:#263348;--border:#334155;
  --text:#f1f5f9;--muted:#94a3b8;--accent:#38bdf8;--accent2:#0ea5e9;
  --ok:#22c55e;--warn:#f59e0b;--err:#ef4444;--r:10px;
}
@media(prefers-color-scheme:light){
  :root{
    --bg:#f1f5f9;--panel:#ffffff;--panel2:#f8fafc;--border:#cbd5e1;
    --text:#0f172a;--muted:#475569;--accent:#0284c7;--accent2:#0369a1;
  }
}
*{box-sizing:border-box}
body{margin:0;font-family:-apple-system,BlinkMacSystemFont,"Segoe UI",Roboto,sans-serif;background:var(--bg);color:var(--text);font-size:14px;line-height:1.45}
.top{background:var(--panel);border-bottom:1px solid var(--border);position:sticky;top:0;z-index:20}
.top-in{max-width:1060px;margin:0 auto;padding:10px 14px;display:flex;align-items:center;justify-content:space-between;gap:10px;flex-wrap:wrap}
.brand{display:flex;align-items:center;gap:10px;font-weight:700;font-size:16px;letter-spacing:.4px}
.badges{display:flex;align-items:center;gap:8px;flex-wrap:wrap}
.badge{display:inline-flex;align-items:center;gap:5px;padding:3px 10px;border-radius:999px;font-size:12px;font-weight:600;border:1px solid var(--border);background:var(--panel2);color:var(--muted)}
.badge.ok{background:rgba(34,197,94,.16);color:#16a34a;border-color:rgba(34,197,94,.4)}
.badge.warn{background:rgba(245,158,11,.16);color:#d97706;border-color:rgba(245,158,11,.4)}
.badge.err{background:rgba(239,68,68,.16);color:#dc2626;border-color:rgba(239,68,68,.4)}
.tabs{max-width:1060px;margin:0 auto;padding:0 14px;display:flex;gap:4px;overflow-x:auto}
.tab{background:none;border:none;border-bottom:2px solid transparent;color:var(--muted);padding:10px 14px;font-weight:600;font-size:13px;cursor:pointer;white-space:nowrap}
.tab.active{color:var(--accent);border-bottom-color:var(--accent)}
.wrap{max-width:1060px;margin:0 auto;padding:14px}
.banner{display:none;margin-bottom:12px;padding:10px 14px;border-radius:var(--r);border:1px solid var(--border);background:var(--panel);align-items:center;justify-content:space-between;gap:10px;flex-wrap:wrap}
.banner.show{display:flex}
.banner.dirty{border-color:var(--warn);background:rgba(245,158,11,.12)}
.banner.info{border-color:var(--accent);background:rgba(56,189,248,.12)}
.banner.error{border-color:var(--err);background:rgba(239,68,68,.12)}
.banner.ok{border-color:var(--ok);background:rgba(34,197,94,.12)}
.pane{display:none}.pane.active{display:block}
.grid{display:grid;grid-template-columns:repeat(auto-fit,minmax(220px,1fr));gap:12px;margin-bottom:12px}
.card{background:var(--panel);border:1px solid var(--border);border-radius:var(--r);padding:14px;margin-bottom:12px}
.card h2,.card h3{margin:0 0 10px;font-size:14px;font-weight:700;display:flex;align-items:center;justify-content:space-between;gap:8px}
.kpi{font-size:22px;font-weight:700;margin:4px 0}
.sub{font-size:12px;color:var(--muted)}
.row{display:flex;align-items:center;gap:8px;flex-wrap:wrap}
.btn{border:1px solid var(--border);background:var(--panel2);color:var(--text);padding:7px 13px;border-radius:7px;font-weight:600;font-size:13px;cursor:pointer}
.btn:hover{filter:brightness(1.08)}
.btn:disabled{opacity:.55;cursor:not-allowed}
.btn.pri{background:var(--accent);border-color:var(--accent2);color:#fff}
.btn.ok{background:var(--ok);border-color:#16a34a;color:#fff}
.btn.warn{background:var(--warn);border-color:#d97706;color:#fff}
.btn.err{background:var(--err);border-color:#dc2626;color:#fff}
.btn.sm{padding:4px 10px;font-size:12px}
input[type=text],input[type=password],input[type=number],input[type=date],input[type=time],select{
  background:var(--panel2);color:var(--text);border:1px solid var(--border);border-radius:7px;padding:7px 9px;font-size:13px;width:100%
}
label.fld{display:flex;flex-direction:column;gap:4px;font-size:12px;color:var(--muted);min-width:140px;flex:1}
.form-grid{display:grid;grid-template-columns:repeat(auto-fit,minmax(190px,1fr));gap:12px;margin-bottom:12px}
.chk{display:inline-flex;align-items:center;gap:7px;font-size:13px;font-weight:600;cursor:pointer;color:var(--text)}
.chk input{width:16px;height:16px;accent-color:var(--accent)}
.tbl-wrap{overflow-x:auto}
table{width:100%;border-collapse:collapse;font-size:13px}
th,td{padding:8px 8px;border-bottom:1px solid var(--border);text-align:left;vertical-align:middle}
th{font-size:12px;color:var(--muted);font-weight:600;white-space:nowrap}
tr:last-child td{border-bottom:none}
.port-tbl select{min-width:120px}
.port-tbl input[type=number]{width:76px}
.alarm-list{display:flex;flex-direction:column;gap:6px}
.alarm-item{display:flex;align-items:center;gap:8px;padding:8px 10px;border-radius:7px;background:rgba(239,68,68,.1);border:1px solid rgba(239,68,68,.28);font-size:13px}
.modal-bg{display:none;position:fixed;inset:0;background:rgba(0,0,0,.6);z-index:50;align-items:center;justify-content:center;padding:16px}
.modal-bg.show{display:flex}
.modal{background:var(--panel);border:1px solid var(--border);border-radius:var(--r);max-width:420px;width:100%;padding:18px}
.modal h3{margin:0 0 8px;font-size:16px}
.modal p{margin:0 0 16px;color:var(--muted);font-size:13px}
.mono{font-family:ui-monospace,SFMono-Regular,Consolas,monospace}
</style>
</head>
<body>
<header class="top">
  <div class="top-in">
    <div class="brand">
      <span>DATALOGGER</span>
      <span id="hdrAcq" class="badge">--</span>
    </div>
    <div class="badges">
      <span id="hdrRtc" class="badge mono">--:--:--</span>
      <span id="hdrLink" class="badge">Link: --</span>
    </div>
  </div>
  <nav class="tabs" id="tabs">
    <button class="tab active" data-tab="dashboard">Dashboard</button>
    <button class="tab" data-tab="ports">Ports</button>
    <button class="tab" data-tab="wireless">Wireless</button>
    <button class="tab" data-tab="system">System</button>
  </nav>
</header>

<main class="wrap">
  <div id="toast" class="banner"></div>
  <div id="dirtyBar" class="banner dirty">
    <span><strong>Unsaved changes in RAM.</strong> Save to Flash NVM or discard to revert.</span>
    <div class="row">
      <button class="btn ok sm" id="btnSave">Save</button>
      <button class="btn sm" id="btnDiscard">Discard</button>
    </div>
  </div>

  <!-- DASHBOARD -->
  <section id="tab-dashboard" class="pane active">
    <div class="grid">
      <div class="card">
        <h3>Acquisition</h3>
        <div class="row" style="justify-content:space-between">
          <div id="dashAcq" class="kpi">--</div>
          <button id="btnAcq" class="btn pri">Toggle</button>
        </div>
        <div id="dashUptime" class="sub mono">Uptime: --</div>
      </div>
      <div class="card">
        <h3>SD Card &amp; Queue</h3>
        <div id="dashSd" class="kpi">--</div>
        <div id="dashSdSub" class="sub">Queue: --</div>
      </div>
      <div class="card">
        <h3>RTC Clock</h3>
        <div id="dashRtc" class="kpi mono" style="font-size:18px">--</div>
        <div id="dashRtcSub" class="sub">Status: --</div>
      </div>
      <div class="card">
        <h3>Ports &amp; Alarms</h3>
        <div class="kpi"><span id="dashPorts">--</span> <span class="sub">ports</span> &middot; <span id="dashAlarmCnt">--</span> <span class="sub">alarms</span></div>
        <div id="dashLinkSub" class="sub mono">RX -- / TX -- / ERR --</div>
      </div>
    </div>

    <div class="grid">
      <div class="card">
        <h3>WiFi <span id="dashWifiBadge" class="badge">--</span></h3>
        <div id="dashWifiInfo" class="sub mono">--</div>
      </div>
      <div class="card">
        <h3>BLE <span id="dashBleBadge" class="badge">--</span></h3>
        <div id="dashBleInfo" class="sub mono">--</div>
      </div>
    </div>

    <div class="card">
      <h2>Active Alarms <button class="btn sm" onclick="switchTab('system')">Manage</button></h2>
      <div id="dashAlarms" class="alarm-list"><div class="sub">No active alarms.</div></div>
    </div>
  </section>

  <!-- PORTS -->
  <section id="tab-ports" class="pane">
    <div class="card">
      <h2>Port Configuration <button class="btn sm" id="btnReloadPorts">Reload</button></h2>
      <div class="sub">Enable/disable ports, select driver and node ID where applicable, then click Apply. Transport mode and baud are read-only in Phase 1.</div>
    </div>
    <div id="portsContainer"></div>
  </section>

  <!-- WIRELESS -->
  <section id="tab-wireless" class="pane">
    <div class="card">
      <h2>Wireless Settings <span id="wlSeq" class="badge mono">cfg --/--</span></h2>
      <div class="form-grid">
        <label class="chk"><input type="checkbox" id="wlWifiEn"> WiFi Enabled</label>
        <label class="chk"><input type="checkbox" id="wlBleEn"> BLE Enabled</label>
        <label class="fld">WiFi Mode
          <select id="wlMode">
            <option value="0">AP</option>
            <option value="1">STA</option>
            <option value="2">AP+STA</option>
          </select>
        </label>
        <label class="fld">SSID
          <input type="text" id="wlSsid" maxlength="32" autocomplete="off">
        </label>
        <label class="fld">WiFi Password
          <input type="password" id="wlPass" maxlength="64" autocomplete="new-password" placeholder="Leave blank to keep">
        </label>
        <label class="fld">BLE Name
          <input type="text" id="wlBleName" maxlength="20" autocomplete="off">
        </label>
      </div>
      <div class="row" style="justify-content:space-between">
        <div id="wlStatusLine" class="sub mono">IP: -- | MAC: -- | Err: --</div>
        <div class="row">
          <button class="btn sm" id="btnReloadWl">Reload</button>
          <button class="btn pri" id="btnApplyWl">Apply</button>
        </div>
      </div>
    </div>

    <div class="grid">
      <div class="card">
        <h3>Connected WiFi Devices <span id="wlWifiCnt" class="badge">0</span></h3>
        <div class="tbl-wrap">
          <table>
            <thead><tr><th>MAC</th><th>IP</th><th>RSSI</th><th>Name</th></tr></thead>
            <tbody id="wlWifiDevs"><tr><td colspan="4" class="sub">None</td></tr></tbody>
          </table>
        </div>
      </div>
      <div class="card">
        <h3>Connected BLE Devices <span id="wlBleCnt" class="badge">0</span></h3>
        <div class="tbl-wrap">
          <table>
            <thead><tr><th>MAC</th><th>RSSI</th><th>Name</th></tr></thead>
            <tbody id="wlBleDevs"><tr><td colspan="3" class="sub">None</td></tr></tbody>
          </table>
        </div>
      </div>
    </div>
  </section>

  <!-- SYSTEM -->
  <section id="tab-system" class="pane">
    <div class="card">
      <h2>RTC Date / Time <span id="sysRtcValid" class="badge">--</span></h2>
      <div class="sub mono" style="margin-bottom:10px">Current: <span id="sysRtcNow">--</span></div>
      <div class="form-grid">
        <label class="fld">Date <input type="date" id="rtcDate"></label>
        <label class="fld">Time <input type="time" id="rtcTime" step="1"></label>
        <label class="fld">Day of Week
          <select id="rtcDow">
            <option value="1">1 - Mon</option><option value="2">2 - Tue</option>
            <option value="3">3 - Wed</option><option value="4">4 - Thu</option>
            <option value="5">5 - Fri</option><option value="6">6 - Sat</option>
            <option value="7">7 - Sun</option>
          </select>
        </label>
      </div>
      <div class="row">
        <button class="btn pri" id="btnSetRtc">Set RTC</button>
        <button class="btn" id="btnSyncRtc">Use Browser Time</button>
      </div>
    </div>

    <div class="card">
      <h2>Active Alarms <button class="btn warn sm" id="btnClearAlarms">Clear Alarms</button></h2>
      <div id="sysAlarms" class="alarm-list"><div class="sub">No active alarms.</div></div>
    </div>

    <div class="card">
      <h2>Maintenance</h2>
      <div class="row" style="justify-content:space-between">
        <div class="sub">Restore all ports and wireless settings to factory defaults in Flash NVM.</div>
        <button class="btn err" id="btnFactoryReset">Factory Reset</button>
      </div>
    </div>
  </section>
</main>

<div id="resetModal" class="modal-bg" role="dialog" aria-modal="true">
  <div class="modal">
    <h3>Confirm Factory Reset</h3>
    <p>This will reset all port and wireless configurations on the STM32 to defaults and may temporarily disconnect WiFi. Continue?</p>
    <div class="row" style="justify-content:flex-end">
      <button class="btn" id="btnCancelReset">Cancel</button>
      <button class="btn err" id="btnConfirmReset">Confirm Reset</button>
    </div>
  </div>
</div>

<script>
"use strict";
const $=id=>document.getElementById(id);
const PORT_NAMES=["PORT_1","PORT_2","PORT_3","PORT_4","PORT_5","PORT_485","PORT_485_2","PORT_485_3","PORT_USB","PORT_ETH"];
const MODE_NAMES=["RS-232","RS-485 (DE)","RS-485 (RX)","USB CDC","ETH TCP","ETH UDP"];
const WL_MODES=["AP","STA","AP+STA"];

let activeTab="dashboard";
let dirty=false, wlDirty=false, rtcDirty=false;
let dirtyPorts=new Set();
let drivers=[];
let lastPorts=[];
let acqActive=false;
let pollBusy=false, pollTimer=null, toastTimer=null, pauseUntil=0;

function esc(s){
  return String(s??"").replace(/[&<>"']/g,c=>({"&":"&amp;","<":"&lt;",">":"&gt;",'"':"&quot;","'":"&#39;"}[c]));
}
function pad2(n){return String(n).padStart(2,"0");}
function fmtUptime(ms){
  const s=Math.floor((ms||0)/1000),h=Math.floor(s/3600),m=Math.floor((s%3600)/60),sec=s%60;
  return h+"h "+pad2(m)+"m "+pad2(sec)+"s";
}
function fmtRtc(r){
  if(!r) return "--";
  return r.year+"-"+pad2(r.month)+"-"+pad2(r.day)+" "+pad2(r.hours)+":"+pad2(r.minutes)+":"+pad2(r.seconds);
}
function setBadge(el,text,cls){
  el.textContent=text;
  el.className="badge"+(cls?" "+cls:"");
}
function toast(msg,cls="info",ms=3500){
  const el=$("toast");
  el.textContent=msg;
  el.className="banner show "+cls;
  if(toastTimer) clearTimeout(toastTimer);
  if(ms>0) toastTimer=setTimeout(()=>{el.className="banner";},ms);
}
function setDirty(v){
  dirty=v;
  $("dirtyBar").classList.toggle("show",!!dirty);
}
function isFocusedInside(el){
  return el && (document.activeElement===el || el.contains(document.activeElement));
}
async function api(path,method="GET",body=null){
  const opt={method,cache:"no-store"};
  if(body!==null){
    opt.headers={"Content-Type":"application/json"};
    opt.body=JSON.stringify(body);
  }
  const r=await fetch(path,opt);
  let data={};
  try{data=await r.json();}catch(e){}
  if(!r.ok) throw new Error(data.error||("HTTP "+r.status));
  return data;
}

function switchTab(name){
  activeTab=name;
  document.querySelectorAll(".tab").forEach(b=>b.classList.toggle("active",b.dataset.tab===name));
  document.querySelectorAll(".pane").forEach(p=>p.classList.toggle("active",p.id==="tab-"+name));
  if(name==="ports") loadPorts(false);
  else if(name==="wireless") loadWireless(false);
  else if(name==="system"){ loadRtc(false); loadAlarms(); }
  else pollOnce();
}
document.querySelectorAll(".tab").forEach(b=>b.addEventListener("click",()=>switchTab(b.dataset.tab)));

function renderAlarms(el,data){
  const items=(data&&Array.isArray(data.items))?data.items:[];
  if(!items.length){
    el.innerHTML='<div class="sub">No active alarms.</div>';
    return;
  }
  el.innerHTML=items.map(a=>{
    const scope=a.isGeneral?'GENERAL':'PORT '+esc(a.port);
    return '<div class="alarm-item"><span class="badge err">'+scope+'</span><span>'+esc(a.label)+'</span></div>';
  }).join("");
}

function renderState(s){
  acqActive=!!s.acqActive;
  setBadge($("hdrAcq"),acqActive?"RUN":"STOP",acqActive?"ok":"warn");
  $("dashAcq").textContent=acqActive?"RUN":"STOP";
  $("dashAcq").style.color=acqActive?"var(--ok)":"var(--warn)";
  $("btnAcq").textContent=acqActive?"Stop":"Start";
  $("btnAcq").className="btn "+(acqActive?"warn":"ok");
  $("dashUptime").textContent="Uptime: "+fmtUptime(s.uptimeMs);

  let sd="Unknown",sdCol="var(--muted)";
  if(s.sdAlarm){sd="Alarm";sdCol="var(--err)";}
  else if(s.sdSafeToRemove){sd="Safe to remove";sdCol="var(--warn)";}
  else if(s.sdReady){sd="Ready";sdCol="var(--ok)";}
  $("dashSd").textContent=sd;
  $("dashSd").style.color=sdCol;

  const q=s.queueFull?"FULL":(s.queueHigh?"HIGH":(s.queueEmpty?"EMPTY":"OK"));
  $("dashSdSub").textContent="Queue: "+q+" | flags: 0x"+(s.sdFlags||0).toString(16).toUpperCase();
  $("dashPorts").textContent=s.activePorts??0;
  $("dashAlarmCnt").textContent=s.activeAlarms??0;
  $("dashLinkSub").textContent="RX "+(s.rxFrames||0)+" / TX "+(s.txFrames||0)+" / ERR "+(s.errSum||0);
  setBadge($("hdrLink"),s.linkState===1?"Link: UP":"Link: "+(s.linkState??"--"),s.linkState===1?"ok":"warn");
}

function renderRtc(r){
  const str=fmtRtc(r);
  $("hdrRtc").textContent=pad2(r.hours)+":"+pad2(r.minutes)+":"+pad2(r.seconds);
  $("dashRtc").textContent=str;
  $("dashRtcSub").textContent=r.valid?"Valid":"Invalid";
  $("sysRtcNow").textContent=str;
  setBadge($("sysRtcValid"),r.valid?"VALID":"INVALID",r.valid?"ok":"err");
  if(!rtcDirty && !isFocusedInside($("rtcDate")) && !isFocusedInside($("rtcTime")) && !isFocusedInside($("rtcDow"))){
    $("rtcDate").value=r.year+"-"+pad2(r.month)+"-"+pad2(r.day);
    $("rtcTime").value=pad2(r.hours)+":"+pad2(r.minutes)+":"+pad2(r.seconds);
    if(r.dayOfWeek>=1 && r.dayOfWeek<=7) $("rtcDow").value=String(r.dayOfWeek);
  }
}

function renderWireless(w){
  const wm=WL_MODES[w.wifiMode]||String(w.wifiMode);
  setBadge($("dashWifiBadge"),w.wifiUp?"UP":"DOWN",w.wifiUp?"ok":"warn");
  $("dashWifiInfo").textContent=(w.wifiEnabled?"ON":"OFF")+" | "+wm+" | "+w.ip+" | clients: "+(w.wifiClients||0);
  setBadge($("dashBleBadge"),w.bleUp?"UP":"DOWN",w.bleUp?"ok":"warn");
  $("dashBleInfo").textContent=(w.bleEnabled?"ON":"OFF")+" | "+(w.bleName||"--")+" | clients: "+(w.bleClients||0);
  setBadge($("wlSeq"),"cfg "+(w.appliedCfgSeq||0)+"/"+(w.desiredCfgSeq||0),w.appliedCfgSeq===w.desiredCfgSeq?"ok":"warn");
  $("wlStatusLine").textContent="IP: "+w.ip+" | MAC: "+w.mac+" | Err: "+(w.lastErr||0)+(w.staConnected?" | STA OK":"");

  const formFocused=isFocusedInside($("wlSsid"))||isFocusedInside($("wlPass"))||isFocusedInside($("wlBleName"))||isFocusedInside($("wlMode"))||isFocusedInside($("wlWifiEn"))||isFocusedInside($("wlBleEn"));
  if(!wlDirty && !formFocused){
    $("wlWifiEn").checked=!!w.wifiEnabled;
    $("wlBleEn").checked=!!w.bleEnabled;
    $("wlMode").value=String(w.wifiMode??0);
    $("wlSsid").value=w.ssid||"";
    $("wlBleName").value=w.bleName||"";
    $("wlPass").value="";
    $("wlPass").placeholder=w.hasPass?"•••••• (unchanged)":"Enter password (optional)";
  }

  const wd=Array.isArray(w.wifiDevices)?w.wifiDevices:[];
  $("wlWifiCnt").textContent=wd.length;
  $("wlWifiDevs").innerHTML=wd.length?wd.map(d=>
    '<tr><td class="mono">'+esc(d.mac)+'</td><td class="mono">'+esc(d.ip)+'</td><td>'+esc(d.rssi)+' dBm</td><td>'+esc(d.name||"-")+'</td></tr>'
  ).join(""):'<tr><td colspan="4" class="sub">None</td></tr>';

  const bd=Array.isArray(w.bleDevices)?w.bleDevices:[];
  $("wlBleCnt").textContent=bd.length;
  $("wlBleDevs").innerHTML=bd.length?bd.map(d=>
    '<tr><td class="mono">'+esc(d.mac)+'</td><td>'+esc(d.rssi)+' dBm</td><td>'+esc(d.name||"-")+'</td></tr>'
  ).join(""):'<tr><td colspan="3" class="sub">None</td></tr>';
}

function portGroup(idx){
  if(idx<=4) return "RS-232";
  if(idx<=7) return "RS-485";
  if(idx===8) return "USB";
  return "ETH";
}
function driverOptions(selectedId){
  return drivers.map(d=>'<option value="'+d.id+'"'+(Number(d.id)===Number(selectedId)?" selected":"")+'>'+esc(d.name)+' (#'+d.id+')</option>').join("");
}
function renderPorts(cfg){
  const list=Array.isArray(cfg.ports)?cfg.ports:[];
  lastPorts=list;
  const groups=["RS-232","RS-485","USB","ETH"];
  const c=$("portsContainer");
  let existingFocus=null;
  if(c.contains(document.activeElement) && document.activeElement.dataset && document.activeElement.dataset.port){
    existingFocus=document.activeElement.dataset.port;
  }
  if(existingFocus!==null || dirtyPorts.size>0) return;

  c.innerHTML=groups.map(g=>{
    const rows=list.filter(p=>portGroup(p.port)===g);
    if(!rows.length) return "";
    return '<div class="card"><h3>'+esc(g)+'</h3><div class="tbl-wrap"><table class="port-tbl">'+
      '<thead><tr><th>Port</th><th>Active</th><th>Driver</th><th>Node ID</th><th>Transport</th><th></th></tr></thead><tbody>'+
      rows.map(p=>{
        const idx=p.port;
        const name=PORT_NAMES[idx]||("PORT_"+idx);
        const mode=MODE_NAMES[p.transportMode]||("Mode "+p.transportMode);
        const nodeDis=p.customNodeId?"":"disabled";
        return '<tr data-row="'+idx+'">'+
          '<td class="mono"><strong>'+esc(name)+'</strong></td>'+
          '<td><input type="checkbox" id="p_act_'+idx+'" data-port="'+idx+'"'+(p.active?" checked":"")+'></td>'+
          '<td><select id="p_drv_'+idx+'" data-port="'+idx+'">'+driverOptions(p.driverId)+'</select></td>'+
          '<td><input type="number" id="p_nid_'+idx+'" data-port="'+idx+'" min="0" max="65535" value="'+esc(p.nodeId)+'" '+nodeDis+'></td>'+
          '<td class="sub">'+esc(mode)+'</td>'+
          '<td><button class="btn pri sm" onclick="applyPort('+idx+')">Apply</button></td>'+
        '</tr>';
      }).join("")+'</tbody></table></div></div>';
  }).join("");

  c.querySelectorAll("input,select").forEach(el=>{
    el.addEventListener("change",()=>dirtyPorts.add(Number(el.dataset.port)));
  });
}

async function applyPort(idx){
  const p=lastPorts.find(x=>x.port===idx)||{transportMode:0,flags:0};
  const body={
    port:idx,
    active:$("p_act_"+idx).checked,
    driverId:Number($("p_drv_"+idx).value),
    transportMode:Number(p.transportMode||0),
    nodeId:Number($("p_nid_"+idx).value||0),
    flags:Number(p.flags||0)
  };
  try{
    await api("/api/port","POST",body);
    dirtyPorts.delete(idx);
    setDirty(true);
    toast((PORT_NAMES[idx]||("PORT_"+idx))+" updated in RAM. Click Save to persist.","ok");
    pollOnce();
  }catch(e){
    toast("Port error: "+e.message,"error",5000);
  }
}

async function loadDrivers(){
  const d=await api("/api/drivers");
  drivers=Array.isArray(d.items)?d.items:[];
}
async function loadPorts(force){
  try{
    if(force) dirtyPorts.clear();
    if(!drivers.length || force) await loadDrivers();
    const cfg=await api("/api/config");
    renderPorts(cfg);
  }catch(e){
    toast("Config error: "+e.message,"error",4000);
  }
}
async function loadWireless(force){
  try{
    if(force) wlDirty=false;
    const w=await api("/api/wireless");
    renderWireless(w);
  }catch(e){
    toast("Wireless error: "+e.message,"error",4000);
  }
}
async function loadRtc(force){
  try{
    if(force) rtcDirty=false;
    const r=await api("/api/rtc");
    renderRtc(r);
  }catch(e){}
}
async function loadAlarms(){
  try{
    const a=await api("/api/alarms");
    renderAlarms($("dashAlarms"),a);
    renderAlarms($("sysAlarms"),a);
  }catch(e){}
}

async function pollOnce(){
  if(pollBusy || Date.now()<pauseUntil) return;
  pollBusy=true;
  try{
    const s=await api("/api/state");
    renderState(s);
    if(activeTab==="dashboard"){
      const [r,a,w]=await Promise.all([api("/api/rtc"),api("/api/alarms"),api("/api/wireless")]);
      renderRtc(r); renderAlarms($("dashAlarms"),a); renderWireless(w);
    }else if(activeTab==="wireless"){
      const w=await api("/api/wireless");
      renderWireless(w);
    }else if(activeTab==="system"){
      const [r,a]=await Promise.all([api("/api/rtc"),api("/api/alarms")]);
      renderRtc(r); renderAlarms($("sysAlarms"),a);
    }else{
      const r=await api("/api/rtc");
      renderRtc(r);
    }
  }catch(e){
    setBadge($("hdrLink"),"Offline","err");
  }finally{
    pollBusy=false;
  }
}

$("btnAcq").addEventListener("click",async()=>{
  try{
    const r=await api("/api/acq","POST",{run:!acqActive});
    acqActive=!!r.acqActive;
    toast("Acquisition "+(acqActive?"STARTED":"STOPPED"),"ok");
    pollOnce();
  }catch(e){toast("ACQ error: "+e.message,"error",5000);}
});

$("btnReloadPorts").addEventListener("click",()=>loadPorts(true));
$("btnReloadWl").addEventListener("click",()=>loadWireless(true));

["wlWifiEn","wlBleEn","wlMode","wlSsid","wlPass","wlBleName"].forEach(id=>{
  $(id).addEventListener("input",()=>{wlDirty=true;});
  $(id).addEventListener("change",()=>{wlDirty=true;});
});

$("btnApplyWl").addEventListener("click",async()=>{
  const body={
    wifiEnabled:$("wlWifiEn").checked,
    bleEnabled:$("wlBleEn").checked,
    wifiMode:Number($("wlMode").value),
    ssid:$("wlSsid").value,
    bleName:$("wlBleName").value,
    save:false
  };
  const pass=$("wlPass").value;
  if(pass.length>0) body.pass=pass;
  try{
    const r=await api("/api/wireless","POST",body);
    wlDirty=false;
    $("wlPass").value="";
    setDirty(true);
    if(r.deferred){
      pauseUntil=Date.now()+1800;
      toast("Applying wireless changes...","info",4000);
      setTimeout(()=>pollOnce(),2000);
    }else{
      toast("Wireless updated in RAM. Click Save to persist.","ok");
      pollOnce();
    }
  }catch(e){toast("Wireless error: "+e.message,"error",5000);}
});

["rtcDate","rtcTime","rtcDow"].forEach(id=>{
  $(id).addEventListener("input",()=>{rtcDirty=true;});
  $(id).addEventListener("change",()=>{rtcDirty=true;});
});
$("btnSyncRtc").addEventListener("click",()=>{
  const d=new Date();
  $("rtcDate").value=d.getFullYear()+"-"+pad2(d.getMonth()+1)+"-"+pad2(d.getDate());
  $("rtcTime").value=pad2(d.getHours())+":"+pad2(d.getMinutes())+":"+pad2(d.getSeconds());
  const jsDow=d.getDay();
  $("rtcDow").value=String(jsDow===0?7:jsDow);
  rtcDirty=true;
});
$("btnSetRtc").addEventListener("click",async()=>{
  const dv=$("rtcDate").value.split("-");
  const tv=$("rtcTime").value.split(":");
  if(dv.length!==3 || tv.length<2){
    toast("Enter a valid date and time.","error");
    return;
  }
  const body={
    year:parseInt(dv[0],10),
    month:parseInt(dv[1],10),
    day:parseInt(dv[2],10),
    hours:parseInt(tv[0],10),
    minutes:parseInt(tv[1],10),
    seconds:parseInt(tv[2]||"0",10),
    dayOfWeek:parseInt($("rtcDow").value,10)
  };
  try{
    await api("/api/rtc","POST",body);
    rtcDirty=false;
    toast("RTC updated.","ok");
    loadRtc(true);
  }catch(e){toast("RTC error: "+e.message,"error",5000);}
});

$("btnClearAlarms").addEventListener("click",async()=>{
  try{
    await api("/api/alarms/clear","POST",{});
    toast("Alarms cleared.","ok");
    loadAlarms();
    pollOnce();
  }catch(e){toast("Clear alarms error: "+e.message,"error",5000);}
});

$("btnSave").addEventListener("click",async()=>{
  try{
    await api("/api/config/save","POST",{});
    setDirty(false);
    dirtyPorts.clear();
    wlDirty=false;
    toast("Configuration saved to Flash NVM.","ok");
    pollOnce();
  }catch(e){toast("Save error: "+e.message,"error",5000);}
});
$("btnDiscard").addEventListener("click",async()=>{
  try{
    await api("/api/config/discard","POST",{});
    setDirty(false);
    dirtyPorts.clear();
    wlDirty=false;
    toast("Changes discarded; reloaded from Flash NVM.","ok");
    loadPorts(true);
    loadWireless(true);
    pollOnce();
  }catch(e){toast("Discard error: "+e.message,"error",5000);}
});

$("btnFactoryReset").addEventListener("click",()=>$("resetModal").classList.add("show"));
$("btnCancelReset").addEventListener("click",()=>$("resetModal").classList.remove("show"));
$("btnConfirmReset").addEventListener("click",async()=>{
  $("resetModal").classList.remove("show");
  try{
    const r=await api("/api/config/reset","POST",{});
    setDirty(false);
    dirtyPorts.clear();
    wlDirty=false;
    if(r.deferred){
      pauseUntil=Date.now()+2000;
      toast("Factory reset scheduled...","warn",4500);
      setTimeout(()=>pollOnce(),2200);
    }else{
      toast("Factory reset complete.","ok");
      pollOnce();
    }
  }catch(e){toast("Reset error: "+e.message,"error",5000);}
});

pollOnce();
pollTimer=setInterval(pollOnce,2000);
</script>
</body>
</html>)rawliteral";

#endif /* WEB_UI_H */
