/**
 * @file web_ui.h
 * @brief Embedded zero-build Web UI (PROGMEM) for DATALOGGER ESP32-S3.
 */
#ifndef WEB_UI_H
#define WEB_UI_H

#include <Arduino.h>

static const char INDEX_HTML[] PROGMEM = R"rawliteral(<!DOCTYPE html>
<html lang="en" data-theme="dark">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1,viewport-fit=cover">
<title>DATALOGGER</title>
<script>
(function(){
  try{
    var t=localStorage.getItem("dl_theme");
    if(!t) t=(window.matchMedia&&window.matchMedia("(prefers-color-scheme:light)").matches)?"light":"dark";
    document.documentElement.setAttribute("data-theme",t);
  }catch(e){}
})();
</script>
<style>
:root{
  --r:12px;--r-sm:8px;--font:-apple-system,BlinkMacSystemFont,"Segoe UI",Roboto,Helvetica,Arial,sans-serif;
  --mono:ui-monospace,SFMono-Regular,Menlo,Consolas,monospace;
  --ok:#16a34a;--ok-bg:rgba(22,163,74,.14);--ok-bd:rgba(22,163,74,.38);
  --warn:#d97706;--warn-bg:rgba(217,119,6,.14);--warn-bd:rgba(217,119,6,.40);
  --err:#dc2626;--err-bg:rgba(220,38,38,.14);--err-bd:rgba(220,38,38,.45);
  --info:#0284c7;--info-bg:rgba(2,132,199,.12);--info-bd:rgba(2,132,199,.38);
}
html[data-theme="dark"]{
  --bg:#0f1419;--panel:#182029;--panel2:#202a36;--border:#2d3a4a;
  --text:#eef2f6;--muted:#93a1b2;--accent:#38bdf8;--accent-hover:#0ea5e9;--accent-ink:#06121b;
  --ok-txt:#4ade80;--warn-txt:#fbbf24;--err-txt:#f87171;
  --shadow:0 1px 2px rgba(0,0,0,.35);
}
html[data-theme="light"]{
  --bg:#f2f4f7;--panel:#ffffff;--panel2:#f8fafc;--border:#d6dde6;
  --text:#101828;--muted:#526071;--accent:#0369a1;--accent-hover:#075985;--accent-ink:#ffffff;
  --ok-txt:#15803d;--warn-txt:#b45309;--err-txt:#b91c1c;
  --shadow:0 1px 3px rgba(16,24,40,.06);
}
*{box-sizing:border-box}
html,body{margin:0;padding:0;background:var(--bg);color:var(--text);font-family:var(--font);font-size:14px;line-height:1.45;-webkit-font-smoothing:antialiased}
body{min-height:100vh}
.ic{width:18px;height:18px;flex:0 0 auto;display:block}
.ic-sm{width:15px;height:15px;flex:0 0 auto;display:block}

/* Sticky top chrome */
.sticky-top{position:sticky;top:0;z-index:30;background:var(--panel);border-bottom:1px solid var(--border)}
.top-in{max-width:1080px;margin:0 auto;padding:10px 16px;display:flex;align-items:center;justify-content:space-between;gap:10px}
.brand{display:flex;align-items:center;gap:10px;min-width:0}
.brand-mark{width:30px;height:30px;border-radius:8px;background:var(--panel2);border:1px solid var(--border);display:grid;place-items:center;color:var(--accent)}
.brand-title{font-weight:700;font-size:15px;letter-spacing:.3px;white-space:nowrap}
.hdr-right{display:flex;align-items:center;gap:8px;flex-wrap:nowrap}
.icon-btn{display:inline-flex;align-items:center;justify-content:center;width:36px;height:36px;border-radius:var(--r-sm);border:1px solid var(--border);background:var(--panel2);color:var(--text);cursor:pointer;padding:0}
.icon-btn:hover{border-color:var(--accent)}
.theme-sun{display:none}.theme-moon{display:block}
html[data-theme="light"] .theme-sun{display:block}
html[data-theme="light"] .theme-moon{display:none}

/* Badges */
.badge{display:inline-flex;align-items:center;gap:6px;padding:4px 10px;border-radius:999px;font-size:12px;font-weight:600;border:1px solid var(--border);background:var(--panel2);color:var(--muted);white-space:nowrap}
.badge .dot{width:7px;height:7px;border-radius:50%;background:currentColor}
.badge.ok{background:var(--ok-bg);color:var(--ok-txt);border-color:var(--ok-bd)}
.badge.warn{background:var(--warn-bg);color:var(--warn-txt);border-color:var(--warn-bd)}
.badge.err{background:var(--err-bg);color:var(--err-txt);border-color:var(--err-bd)}
.badge.info{background:var(--info-bg);color:var(--accent);border-color:var(--info-bd)}

/* Navigation Tabs (Desktop top bar) */
.tabs-wrap{border-top:1px solid var(--border);background:var(--panel)}
.tabs{max-width:1080px;margin:0 auto;padding:0 16px;display:flex;gap:4px}
.tab{background:none;border:none;border-bottom:2px solid transparent;color:var(--muted);padding:11px 14px;font-weight:600;font-size:13px;cursor:pointer;display:inline-flex;align-items:center;gap:7px;white-space:nowrap;font-family:inherit}
.tab:hover{color:var(--text)}
.tab.active{color:var(--accent);border-bottom-color:var(--accent)}

/* Persistent Top Alert Bars (ISA-101) */
.alert-bar{display:none;border-bottom:1px solid var(--border);padding:9px 16px;font-size:13px}
.alert-bar.show{display:block}
.alert-bar-in{max-width:1080px;margin:0 auto;display:flex;align-items:center;justify-content:space-between;gap:10px;flex-wrap:wrap}
.alert-msg{display:flex;align-items:center;gap:8px;min-width:0;flex:1}
.alert-bar.alarm{background:var(--err-bg);border-bottom-color:var(--err-bd);color:var(--err-txt)}
.alert-bar.offline{background:var(--warn-bg);border-bottom-color:var(--warn-bd);color:var(--warn-txt)}
.alert-bar.dirty{background:var(--warn-bg);border-bottom-color:var(--warn-bd);color:var(--text)}
.alert-bar strong{font-weight:700}

/* Main content */
.wrap{max-width:1080px;margin:0 auto;padding:18px 16px 28px}
.wrap.stale .live-kpi{opacity:.58;filter:saturate(.4)}
.wrap.stale .kpi-card{border-style:dashed}
.pane{display:none}.pane.active{display:block}
.page-head{display:flex;align-items:center;justify-content:space-between;gap:10px;margin-bottom:14px;flex-wrap:wrap}
.page-head h1{margin:0;font-size:18px;font-weight:700;letter-spacing:-.2px}
.page-head .sub{margin-top:2px}

/* Toast banner */
.toast{display:none;margin-bottom:14px;padding:10px 14px;border-radius:var(--r-sm);border:1px solid var(--border);background:var(--panel);font-weight:500}
.toast.show{display:block}
.toast.info{border-color:var(--info-bd);background:var(--info-bg);color:var(--text)}
.toast.ok{border-color:var(--ok-bd);background:var(--ok-bg);color:var(--ok-txt)}
.toast.warn{border-color:var(--warn-bd);background:var(--warn-bg);color:var(--warn-txt)}
.toast.error{border-color:var(--err-bd);background:var(--err-bg);color:var(--err-txt)}

/* Cards & Grid */
.grid{display:grid;grid-template-columns:repeat(auto-fit,minmax(230px,1fr));gap:14px;margin-bottom:14px}
.grid-2{display:grid;grid-template-columns:repeat(auto-fit,minmax(280px,1fr));gap:14px;margin-bottom:14px}
.card{background:var(--panel);border:1px solid var(--border);border-radius:var(--r);padding:16px;margin-bottom:14px;box-shadow:var(--shadow)}
.grid .card,.grid-2 .card{margin-bottom:0}
.card h2,.card h3{margin:0 0 10px;font-size:14px;font-weight:700;display:flex;align-items:center;justify-content:space-between;gap:8px}
.card-label{font-size:12px;font-weight:600;color:var(--muted);text-transform:uppercase;letter-spacing:.45px;margin-bottom:8px;display:flex;align-items:center;justify-content:space-between;gap:8px}
.kpi{font-size:24px;font-weight:700;line-height:1.2;margin:2px 0 6px;letter-spacing:-.3px}
.kpi-sm{font-size:19px}
.sub{font-size:12.5px;color:var(--muted)}
.mono{font-family:var(--mono)}
.row{display:flex;align-items:center;gap:8px;flex-wrap:wrap}
.between{justify-content:space-between}

/* Buttons */
.btn{border:1px solid var(--border);background:var(--panel2);color:var(--text);padding:8px 14px;border-radius:var(--r-sm);font-weight:600;font-size:13px;cursor:pointer;display:inline-flex;align-items:center;justify-content:center;gap:6px;font-family:inherit;white-space:nowrap;transition:filter .12s,border-color .12s}
.btn:hover{filter:brightness(1.06);border-color:var(--muted)}
.btn:disabled{opacity:.5;cursor:not-allowed}
.btn.pri{background:var(--accent);border-color:var(--accent);color:var(--accent-ink)}
.btn.ok{background:var(--ok);border-color:var(--ok);color:#fff}
.btn.warn{background:var(--warn);border-color:var(--warn);color:#fff}
.btn.err{background:var(--err);border-color:var(--err);color:#fff}
.btn.sm{padding:6px 11px;font-size:12.5px}
.btn.ghost{background:transparent}
.btn.danger-outline{background:transparent;color:var(--err-txt);border-color:var(--err-bd)}
.btn.danger-outline:hover{background:var(--err-bg)}

/* Forms */
input[type=text],input[type=password],input[type=number],input[type=date],input[type=time],select{
  background:var(--panel2);color:var(--text);border:1px solid var(--border);border-radius:var(--r-sm);padding:8px 10px;font-size:13.5px;width:100%;font-family:inherit
}
input:focus,select:focus,.btn:focus-visible,.icon-btn:focus-visible,.tab:focus-visible{outline:2px solid var(--accent);outline-offset:1px}
input:disabled,select:disabled{opacity:.55;cursor:not-allowed}
label.fld{display:flex;flex-direction:column;gap:5px;font-size:12.5px;font-weight:600;color:var(--muted);min-width:150px;flex:1}
.form-grid{display:grid;grid-template-columns:repeat(auto-fit,minmax(200px,1fr));gap:14px;margin-bottom:14px}
.toggles{display:flex;gap:18px;flex-wrap:wrap;margin-bottom:14px;padding:10px 12px;border-radius:var(--r-sm);background:var(--panel2);border:1px solid var(--border)}
.chk{display:inline-flex;align-items:center;gap:8px;font-size:13.5px;font-weight:600;cursor:pointer;color:var(--text);min-height:28px}
.chk input{width:18px;height:18px;accent-color:var(--accent);cursor:pointer}

/* Collapsible Technical Details */
details.tech{margin-top:10px;border-top:1px solid var(--border);padding-top:8px}
details.tech summary{font-size:12px;font-weight:600;color:var(--muted);cursor:pointer;user-select:none;list-style:none;display:inline-flex;align-items:center;gap:5px}
details.tech summary::-webkit-details-marker{display:none}
details.tech summary::before{content:"+";display:inline-grid;place-items:center;width:14px;height:14px;border-radius:4px;border:1px solid var(--border);font-size:11px;line-height:1}
details.tech[open] summary::before{content:"-"}
.tech-body{margin-top:8px;padding:8px 10px;border-radius:var(--r-sm);background:var(--panel2);border:1px solid var(--border);font-size:12px;color:var(--muted);display:flex;flex-direction:column;gap:4px}

/* Tables (Desktop) */
.tbl-wrap{overflow-x:auto}
table{width:100%;border-collapse:collapse;font-size:13px}
th,td{padding:10px 10px;border-bottom:1px solid var(--border);text-align:left;vertical-align:middle}
th{font-size:11.5px;text-transform:uppercase;letter-spacing:.4px;color:var(--muted);font-weight:700;white-space:nowrap}
tr:last-child td{border-bottom:none}
.port-tbl select{min-width:140px}
.port-tbl input[type=number]{width:84px}
.empty-cell{color:var(--muted);font-size:13px;padding:14px 10px;text-align:center}

/* Alarms list */
.alarm-list{display:flex;flex-direction:column;gap:8px}
.alarm-group{padding:10px 12px;border-radius:var(--r-sm);background:var(--err-bg);border:1px solid var(--err-bd);font-size:13px}
.alarm-group-head{display:flex;align-items:center;justify-content:space-between;gap:8px;margin-bottom:4px}
.alarm-group-title{display:flex;align-items:center;gap:8px;font-weight:700;min-width:0}
.alarm-items{margin:4px 0 0;padding-left:18px;display:flex;flex-direction:column;gap:3px}
.alarm-items li{line-height:1.35}
.alarm-empty{display:flex;align-items:center;gap:8px;color:var(--ok-txt);font-size:13px;font-weight:600;padding:4px 0}

/* Modal */
.modal-bg{display:none;position:fixed;inset:0;background:rgba(0,0,0,.6);z-index:60;align-items:center;justify-content:center;padding:16px}
.modal-bg.show{display:flex}
.modal{background:var(--panel);border:1px solid var(--border);border-radius:var(--r);max-width:420px;width:100%;padding:20px;box-shadow:0 12px 36px rgba(0,0,0,.4)}
.modal h3{margin:0 0 8px;font-size:16px}
.modal p{margin:0 0 18px;color:var(--muted);font-size:13.5px}
.modal.modal-lg{max-width:680px;max-height:90vh;display:flex;flex-direction:column;padding:0;overflow:hidden}
.modal-head{display:flex;align-items:center;justify-content:space-between;gap:12px;padding:14px 18px;border-bottom:1px solid var(--border);flex:0 0 auto}
.modal-head h3{margin:0;font-size:16px}
.modal-body{padding:16px 18px;overflow-y:auto;flex:1 1 auto;min-height:0}
.modal-close{min-width:36px;min-height:36px;font-size:20px;line-height:1}

/* Sub-tabs (Modal) */
.subtabs{display:flex;gap:6px;padding:10px 18px 0;border-bottom:1px solid var(--border);background:var(--panel);flex:0 0 auto}
.subtab{background:none;border:none;border-bottom:2px solid transparent;color:var(--muted);padding:8px 12px;font-weight:600;font-size:13px;cursor:pointer;font-family:inherit;white-space:nowrap}
.subtab:hover{color:var(--text)}
.subtab.active{color:var(--accent);border-bottom-color:var(--accent)}
.subtab-pane{display:none}.subtab-pane.active{display:block}
.comm-note{margin:0 0 12px;padding:9px 12px;border-radius:var(--r-sm);background:var(--info-bg);border:1px solid var(--info-bd);color:var(--text);font-size:12.5px}

/* Raw Command Console */
.raw-init-row{display:flex;gap:8px;align-items:center;flex-wrap:wrap;margin-bottom:8px}
.raw-init-chk{display:inline-flex;align-items:center;gap:6px;font-size:12.5px;font-weight:600;color:var(--text);cursor:pointer;white-space:nowrap;flex:0 0 auto}
.raw-init-chk input[type=checkbox]{width:16px;height:16px;margin:0;accent-color:var(--accent);cursor:pointer}
.raw-init-row input[type=text]{flex:1 1 160px;min-width:0;font-family:var(--mono)}
.raw-init-row select{flex:0 0 92px;width:auto}
.raw-controls{display:flex;gap:8px;align-items:stretch;flex-wrap:wrap;margin-bottom:8px}
.raw-controls input[type=text]{flex:1 1 200px;min-width:0;font-family:var(--mono)}
.raw-controls select{flex:0 0 96px;width:auto}
.raw-preview{margin:0 0 10px;padding:7px 10px;border-radius:var(--r-sm);background:var(--panel2);border:1px solid var(--border);color:var(--muted);font-family:var(--mono);font-size:12px;line-height:1.4;word-break:break-word;overflow-wrap:anywhere}
.raw-preview.err{background:var(--err-bg);border-color:var(--err-bd);color:var(--err-txt)}
.raw-log{background:var(--panel2);border:1px solid var(--border);border-radius:var(--r-sm);padding:10px;height:240px;overflow-y:auto;font-family:var(--mono);font-size:12px;line-height:1.45;word-break:break-word;overflow-wrap:anywhere}
.raw-empty{color:var(--muted);font-family:var(--font);font-size:12.5px;text-align:center;padding:20px 8px}
.log-line{display:flex;align-items:flex-start;gap:8px;padding:4px 0;border-bottom:1px solid var(--border)}
.log-line:last-child{border-bottom:none}
.log-ts{color:var(--muted);flex:0 0 auto;font-size:11px;padding-top:1px}
.log-badge{display:inline-flex;align-items:center;justify-content:center;min-width:34px;padding:1px 6px;border-radius:4px;font-size:10.5px;font-weight:700;flex:0 0 auto;border:1px solid var(--border)}
.log-badge.tx{background:var(--info-bg);color:var(--accent);border-color:var(--info-bd)}
.log-badge.rx{background:var(--ok-bg);color:var(--ok-txt);border-color:var(--ok-bd)}
.log-badge.err{background:var(--err-bg);color:var(--err-txt);border-color:var(--err-bd)}
.log-msg{white-space:pre-wrap;min-width:0;flex:1 1 auto;color:var(--text)}
.act-btns{display:flex;gap:6px;justify-content:flex-end;flex-wrap:wrap}

/* Tablet / Narrow Desktop (768px - 1023px) */
@media(max-width:1023px) and (min-width:768px){
  .grid{grid-template-columns:repeat(2,1fr)}
}
@media(max-width:1023px){
  .grid-2{grid-template-columns:1fr}
}

/* Mobile Responsive (< 768px) */
@media(max-width:767px){
  body{padding-bottom:84px}
  .top-in{padding:9px 12px}
  .hdr-rtc{display:none}
  .wrap{padding:14px 12px 24px}
  .card{padding:14px}
  .grid,.grid-2{grid-template-columns:1fr;gap:12px}
  .form-grid{grid-template-columns:1fr}

  /* Fixed bottom navigation */
  .tabs-wrap{
    position:fixed;left:0;right:0;bottom:0;z-index:40;
    border-top:1px solid var(--border);background:var(--panel);
    padding:4px 6px calc(6px + env(safe-area-inset-bottom));
    box-shadow:0 -4px 16px rgba(0,0,0,.18);
  }
  .tabs{padding:0;justify-content:space-around;gap:2px}
  .tab{
    flex:1;flex-direction:column;justify-content:center;gap:3px;
    padding:7px 4px;border-bottom:none;border-radius:var(--r-sm);
    font-size:11px;min-height:48px;
  }
  .tab.active{background:var(--info-bg);color:var(--accent)}

  /* 44px minimum touch targets */
  .btn,.btn.sm,input[type=text],input[type=password],input[type=number],input[type=date],input[type=time],select,.icon-btn{
    min-height:44px;
  }
  .icon-btn{min-width:44px}
  .chk{min-height:44px}

  /* Stacked card tables (no horizontal scroll) */
  .tbl-wrap{overflow-x:visible}
  table.stack-tbl,table.stack-tbl tbody,table.stack-tbl tr,table.stack-tbl td{display:block;width:100%}
  table.stack-tbl thead{display:none}
  table.stack-tbl tr{
    border:1px solid var(--border);border-radius:var(--r-sm);background:var(--panel2);
    padding:10px 12px;margin-bottom:10px;
  }
  table.stack-tbl tr:last-child{margin-bottom:0}
  table.stack-tbl td{
    border-bottom:1px solid var(--border);padding:8px 0;
    display:flex;align-items:center;justify-content:space-between;gap:12px;text-align:right;
  }
  table.stack-tbl td:last-child{border-bottom:none;padding-bottom:2px}
  table.stack-tbl td::before{
    content:attr(data-label);font-size:11.5px;font-weight:700;text-transform:uppercase;
    letter-spacing:.35px;color:var(--muted);text-align:left;flex:0 0 auto;
  }
  table.stack-tbl td.no-lbl{display:block;text-align:left;padding-top:2px}
  table.stack-tbl td.no-lbl::before{content:none}
  table.stack-tbl td.act-cell .act-btns{display:flex;gap:8px}
  table.stack-tbl td.act-cell .btn{flex:1;width:auto}
  table.stack-tbl td.inp-cell{flex-direction:column;align-items:stretch;text-align:left;gap:5px}
  .port-tbl select,.port-tbl input[type=number]{width:100%;min-width:0}
  .alert-bar-in{flex-direction:column;align-items:stretch}
  .alert-actions{display:flex;gap:8px}
  .alert-actions .btn{flex:1}

  /* Mobile bottom-sheet modal */
  #portCfgModal{padding:0;align-items:flex-end}
  .modal.modal-lg{max-width:100%;border-radius:16px 16px 0 0;max-height:88vh;border-bottom:none}
  .modal-head{padding:12px 14px}
  .modal-close{min-width:44px;min-height:44px}
  .subtabs{padding:8px 12px 0;gap:4px}
  .subtab{flex:1;min-height:44px;text-align:center;justify-content:center}
  .modal-body{padding:14px 14px calc(18px + env(safe-area-inset-bottom))}
  .raw-init-chk{min-height:44px}
  .raw-init-row input[type=text]{flex:1 1 140px;min-height:44px}
  .raw-init-row select{flex:0 0 92px;min-height:44px}
  .raw-controls input[type=text]{flex:1 1 100%;min-height:44px}
  .raw-controls select{flex:1 1 92px;min-height:44px}
  .raw-controls .btn{flex:1 1 90px;min-height:44px}
  .raw-log{height:210px}
}
</style>
</head>
<body>
<div class="sticky-top">
  <header class="top-in">
    <div class="brand">
      <div class="brand-mark" aria-hidden="true">
        <svg class="ic" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"><path d="M4 18V6a2 2 0 0 1 2-2h12a2 2 0 0 1 2 2v12"/><path d="M4 14h4l2-5 4 9 2-4h4"/></svg>
      </div>
      <span class="brand-title">DATALOGGER</span>
      <span id="hdrAcq" class="badge"><span class="dot"></span><span>--</span></span>
    </div>
    <div class="hdr-right">
      <span id="hdrRtc" class="badge mono hdr-rtc">--:--:--</span>
      <span id="hdrLink" class="badge"><span class="dot"></span><span>Online</span></span>
      <button type="button" id="btnTheme" class="icon-btn" aria-label="Toggle light/dark theme" title="Toggle theme">
        <svg class="ic theme-moon" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"><path d="M21 12.79A9 9 0 1 1 11.21 3 7 7 0 0 0 21 12.79z"/></svg>
        <svg class="ic theme-sun" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"><circle cx="12" cy="12" r="4"/><path d="M12 2v2M12 20v2M4.93 4.93l1.41 1.41M17.66 17.66l1.41 1.41M2 12h2M20 12h2M6.34 17.66l-1.41 1.41M19.07 4.93l-1.41 1.41"/></svg>
      </button>
    </div>
  </header>

  <!-- Persistent Alarm Banner (visible on ALL tabs) -->
  <div id="alarmBar" class="alert-bar alarm" role="alert">
    <div class="alert-bar-in">
      <div class="alert-msg">
        <svg class="ic" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2.2" stroke-linecap="round" stroke-linejoin="round"><path d="M10.29 3.86 1.82 18a2 2 0 0 0 1.71 3h16.94a2 2 0 0 0 1.71-3L13.71 3.86a2 2 0 0 0-3.42 0z"/><line x1="12" y1="9" x2="12" y2="13"/><line x1="12" y1="17" x2="12.01" y2="17"/></svg>
        <span><strong id="alarmBarCount">1 Active Alarm</strong><span id="alarmBarText"> — Attention required.</span></span>
      </div>
      <div class="row alert-actions">
        <button type="button" class="btn sm" id="btnViewAlarms">View</button>
        <button type="button" class="btn err sm" id="btnClearAlarmsTop">Clear</button>
      </div>
    </div>
  </div>

  <!-- Persistent Offline / Stale Data Warning -->
  <div id="offlineBar" class="alert-bar offline" role="status">
    <div class="alert-bar-in">
      <div class="alert-msg">
        <svg class="ic" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"><line x1="1" y1="1" x2="23" y2="23"/><path d="M16.72 11.06A10.94 10.94 0 0 1 19 12.55"/><path d="M5 12.55a10.94 10.94 0 0 1 5.17-2.39"/><path d="M10.71 5.05A16 16 0 0 1 22.58 9"/><path d="M1.42 9a15.91 15.91 0 0 1 4.7-2.88"/><path d="M8.53 16.11a6 6 0 0 1 6.95 0"/><line x1="12" y1="20" x2="12.01" y2="20"/></svg>
        <span><strong>Connection lost — data may be out of date.</strong> <span id="offlineSince">Trying to reconnect...</span></span>
      </div>
    </div>
  </div>

  <!-- Persistent Unsaved Changes Banner -->
  <div id="dirtyBar" class="alert-bar dirty" role="status">
    <div class="alert-bar-in">
      <div class="alert-msg">
        <svg class="ic" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"><path d="M19 21H5a2 2 0 0 1-2-2V5a2 2 0 0 1 2-2h11l5 5v11a2 2 0 0 1-2 2z"/><polyline points="17 21 17 13 7 13 7 21"/><polyline points="7 3 7 8 15 8"/></svg>
        <span><strong>Unsaved changes.</strong> Save to keep them after a power loss.</span>
      </div>
      <div class="row alert-actions">
        <button type="button" class="btn sm" id="btnDiscard">Discard</button>
        <button type="button" class="btn ok sm" id="btnSave">Save Changes</button>
      </div>
    </div>
  </div>

  <nav class="tabs-wrap" aria-label="Primary navigation">
    <div class="tabs" id="tabs">
      <button type="button" class="tab active" data-tab="dashboard">
        <svg class="ic" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"><path d="M3 9.5 12 3l9 6.5V20a1 1 0 0 1-1 1h-5v-6H9v6H4a1 1 0 0 1-1-1z"/></svg>
        <span>Home</span>
      </button>
      <button type="button" class="tab" data-tab="ports">
        <svg class="ic" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"><rect x="4" y="4" width="16" height="16" rx="2"/><path d="M9 9h.01M15 9h.01M9 15h.01M15 15h.01M12 12h.01"/></svg>
        <span>Ports</span>
      </button>
      <button type="button" class="tab" data-tab="wireless">
        <svg class="ic" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"><path d="M5 12.55a11 11 0 0 1 14.08 0"/><path d="M1.42 9a16 16 0 0 1 21.16 0"/><path d="M8.53 16.11a6 6 0 0 1 6.95 0"/><line x1="12" y1="20" x2="12.01" y2="20"/></svg>
        <span>Wireless</span>
      </button>
      <button type="button" class="tab" data-tab="system">
        <svg class="ic" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"><circle cx="12" cy="12" r="3"/><path d="M19.4 15a1.65 1.65 0 0 0 .33 1.82l.06.06a2 2 0 1 1-2.83 2.83l-.06-.06a1.65 1.65 0 0 0-1.82-.33 1.65 1.65 0 0 0-1 1.51V21a2 2 0 1 1-4 0v-.09a1.65 1.65 0 0 0-1-1.51 1.65 1.65 0 0 0-1.82.33l-.06.06a2 2 0 1 1-2.83-2.83l.06-.06a1.65 1.65 0 0 0 .33-1.82 1.65 1.65 0 0 0-1.51-1H3a2 2 0 1 1 0-4h.09a1.65 1.65 0 0 0 1.51-1 1.65 1.65 0 0 0-.33-1.82l-.06-.06a2 2 0 1 1 2.83-2.83l.06.06a1.65 1.65 0 0 0 1.82.33H9a1.65 1.65 0 0 0 1-1.51V3a2 2 0 1 1 4 0v.09a1.65 1.65 0 0 0 1 1.51 1.65 1.65 0 0 0 1.82-.33l.06-.06a2 2 0 1 1 2.83 2.83l-.06.06a1.65 1.65 0 0 0-.33 1.82V9c.26.6.77 1 1.51 1H21a2 2 0 1 1 0 4h-.09a1.65 1.65 0 0 0-1.51 1z"/></svg>
        <span>System</span>
      </button>
    </div>
  </nav>
</div>

<main class="wrap" id="mainWrap">
  <div id="toast" class="toast" role="status"></div>

  <!-- HOME / DASHBOARD -->
  <section id="tab-dashboard" class="pane active">
    <div class="page-head">
      <div>
        <h1>Overview</h1>
        <div class="sub">Live status of your datalogger and connected sensors.</div>
      </div>
    </div>

    <div class="grid live-kpi">
      <div class="card kpi-card">
        <div class="card-label"><span>Data Logging</span><span id="dashAcqDot" class="badge">--</span></div>
        <div class="row between">
          <div id="dashAcq" class="kpi">--</div>
          <button type="button" id="btnAcq" class="btn ok">Start</button>
        </div>
        <div id="dashUptime" class="sub">Running for --</div>
      </div>

      <div class="card kpi-card">
        <div class="card-label"><span>Memory Card (SD)</span></div>
        <div id="dashSd" class="kpi">--</div>
        <div id="dashSdSub" class="sub">Waiting for status...</div>
        <details class="tech" data-tech="sd">
          <summary>Technical details</summary>
          <div class="tech-body mono">
            <span id="techSdFlags">SD flags: --</span>
            <span id="techQueue">Queue: --</span>
          </div>
        </details>
      </div>

      <div class="card kpi-card">
        <div class="card-label"><span>Device Clock</span></div>
        <div id="dashRtc" class="kpi kpi-sm mono">--</div>
        <div id="dashRtcSub" class="sub">Checking time...</div>
      </div>

      <div class="card kpi-card">
        <div class="card-label"><span>Sensors &amp; Health</span></div>
        <div class="kpi"><span id="dashPorts">--</span> <span class="sub" style="font-size:14px;font-weight:500">active</span></div>
        <div id="dashHealthSub" class="sub">No active alarms</div>
        <details class="tech" data-tech="link">
          <summary>Technical details</summary>
          <div class="tech-body mono">
            <span id="techLink">Frames RX -- / TX -- / ERR --</span>
            <span id="techUptime">Uptime: --</span>
          </div>
        </details>
      </div>
    </div>

    <div class="grid-2 live-kpi">
      <div class="card">
        <h3><span>WiFi Access</span><span id="dashWifiBadge" class="badge">--</span></h3>
        <div id="dashWifiInfo" class="sub">--</div>
      </div>
      <div class="card">
        <h3><span>Bluetooth (BLE)</span><span id="dashBleBadge" class="badge">--</span></h3>
        <div id="dashBleInfo" class="sub">--</div>
      </div>
    </div>

    <div class="card">
      <h2>
        <span>Alarms</span>
        <button type="button" class="btn sm ghost" onclick="switchTab('system')">Manage</button>
      </h2>
      <div id="dashAlarms" class="alarm-list">
        <div class="alarm-empty">All systems normal — no active alarms.</div>
      </div>
    </div>
  </section>

  <!-- PORTS -->
  <section id="tab-ports" class="pane">
    <div class="page-head">
      <div>
        <h1>Sensor Ports</h1>
        <div class="sub">Turn ports on or off, choose the connected sensor model, and tap Apply.</div>
      </div>
      <button type="button" class="btn sm" id="btnReloadPorts">Refresh</button>
    </div>
    <div id="portsContainer"></div>
  </section>

  <!-- WIRELESS -->
  <section id="tab-wireless" class="pane">
    <div class="page-head">
      <div>
        <h1>Wireless</h1>
        <div class="sub">Manage WiFi and Bluetooth connections to this datalogger.</div>
      </div>
      <button type="button" class="btn sm" id="btnReloadWl">Refresh</button>
    </div>

    <div class="card">
      <h2><span>Connection Settings</span><span id="wlSyncBadge" class="badge">Synced</span></h2>
      <div class="toggles">
        <label class="chk"><input type="checkbox" id="wlWifiEn"> Enable WiFi</label>
        <label class="chk"><input type="checkbox" id="wlBleEn"> Enable Bluetooth</label>
      </div>
      <div class="form-grid">
        <label class="fld">WiFi Mode
          <select id="wlMode">
            <option value="0">Hotspot (AP)</option>
            <option value="1">Join Network (STA)</option>
            <option value="2">Both (AP + STA)</option>
          </select>
        </label>
        <label class="fld">WiFi Network Name (SSID)
          <input type="text" id="wlSsid" maxlength="32" autocomplete="off">
        </label>
        <label class="fld">WiFi Password
          <input type="password" id="wlPass" maxlength="64" autocomplete="new-password" placeholder="Leave blank to keep current">
        </label>
        <label class="fld">Bluetooth Name
          <input type="text" id="wlBleName" maxlength="20" autocomplete="off">
        </label>
      </div>
      <div class="row between">
        <div id="wlFriendlyStatus" class="sub">Address: --</div>
        <button type="button" class="btn pri" id="btnApplyWl">Apply Settings</button>
      </div>
      <details class="tech" data-tech="wl">
        <summary>Technical details</summary>
        <div class="tech-body mono">
          <span id="techWlStatus">IP: -- | MAC: -- | Err: --</span>
          <span id="techWlSeq">Config revision: -- / --</span>
        </div>
      </details>
    </div>

    <div class="grid-2">
      <div class="card">
        <h3><span>WiFi Devices</span><span id="wlWifiCnt" class="badge">0</span></h3>
        <div class="tbl-wrap">
          <table class="stack-tbl">
            <thead><tr><th>Device</th><th>IP Address</th><th>Signal</th><th>MAC</th></tr></thead>
            <tbody id="wlWifiDevs"><tr><td colspan="4" class="empty-cell no-lbl">No WiFi devices connected.</td></tr></tbody>
          </table>
        </div>
      </div>
      <div class="card">
        <h3><span>Bluetooth Devices</span><span id="wlBleCnt" class="badge">0</span></h3>
        <div class="tbl-wrap">
          <table class="stack-tbl">
            <thead><tr><th>Device</th><th>Signal</th><th>MAC</th></tr></thead>
            <tbody id="wlBleDevs"><tr><td colspan="3" class="empty-cell no-lbl">No Bluetooth devices connected.</td></tr></tbody>
          </table>
        </div>
      </div>
    </div>
  </section>

  <!-- SYSTEM -->
  <section id="tab-system" class="pane">
    <div class="page-head">
      <div>
        <h1>System</h1>
        <div class="sub">Date and time, alarm history, and maintenance controls.</div>
      </div>
    </div>

    <div class="card">
      <h2><span>Date &amp; Time</span><span id="sysRtcValid" class="badge">--</span></h2>
      <div class="sub mono" style="margin-bottom:12px">Current device time: <strong id="sysRtcNow">--</strong></div>
      <div class="form-grid">
        <label class="fld">Date <input type="date" id="rtcDate"></label>
        <label class="fld">Time <input type="time" id="rtcTime" step="1"></label>
        <label class="fld">Day of Week
          <select id="rtcDow">
            <option value="1">Monday</option><option value="2">Tuesday</option>
            <option value="3">Wednesday</option><option value="4">Thursday</option>
            <option value="5">Friday</option><option value="6">Saturday</option>
            <option value="7">Sunday</option>
          </select>
        </label>
      </div>
      <div class="row">
        <button type="button" class="btn pri" id="btnSetRtc">Update Clock</button>
        <button type="button" class="btn" id="btnSyncRtc">Use Phone / PC Time</button>
      </div>
    </div>

    <div class="card" id="sysAlarmsCard">
      <h2><span>Active Alarms</span><button type="button" class="btn warn sm" id="btnClearAlarms">Clear All</button></h2>
      <div id="sysAlarms" class="alarm-list">
        <div class="alarm-empty">All systems normal — no active alarms.</div>
      </div>
    </div>

    <div class="card">
      <h2><span>Factory Reset</span></h2>
      <div class="row between">
        <div class="sub" style="flex:1;min-width:200px">Erase custom port and wireless settings and restore factory defaults.</div>
        <button type="button" class="btn danger-outline" id="btnFactoryReset">Reset to Defaults</button>
      </div>
    </div>
  </section>
</main>

<div id="resetModal" class="modal-bg" role="dialog" aria-modal="true" aria-labelledby="resetTitle">
  <div class="modal">
    <h3 id="resetTitle">Restore Factory Defaults?</h3>
    <p>All port and wireless settings will return to their original defaults. WiFi may briefly disconnect while changes are applied.</p>
    <div class="row" style="justify-content:flex-end">
      <button type="button" class="btn" id="btnCancelReset">Cancel</button>
      <button type="button" class="btn err" id="btnConfirmReset">Yes, Reset</button>
    </div>
  </div>
</div>

<div id="portCfgModal" class="modal-bg" role="dialog" aria-modal="true" aria-labelledby="portCfgTitle">
  <div class="modal modal-lg">
    <div class="modal-head">
      <h3 id="portCfgTitle">Configure Port</h3>
      <button type="button" class="icon-btn modal-close" id="btnClosePortCfg" aria-label="Close">&times;</button>
    </div>
    <div class="subtabs" role="tablist" aria-label="Port configuration tabs">
      <button type="button" class="subtab active" id="subtabComm" data-subtab="comm" role="tab" aria-selected="true">Communication</button>
      <button type="button" class="subtab" id="subtabRaw" data-subtab="raw" role="tab" aria-selected="false">Raw Command Console</button>
    </div>
    <div class="modal-body">
      <div id="paneComm" class="subtab-pane active" role="tabpanel">
        <div id="commStatusNote" class="sub" style="margin-bottom:10px"></div>
        <div id="commSerialFields" class="form-grid">
          <label class="fld">Baud Rate
            <select id="cfgBaud">
              <option value="1200">1200</option>
              <option value="2400">2400</option>
              <option value="4800">4800</option>
              <option value="9600">9600</option>
              <option value="19200">19200</option>
              <option value="38400">38400</option>
              <option value="57600">57600</option>
              <option value="115200">115200</option>
            </select>
          </label>
          <label class="fld" id="fldDataBits">Data Bits
            <select id="cfgDataBits">
              <option value="7">7</option>
              <option value="8">8</option>
            </select>
          </label>
          <label class="fld">Parity
            <select id="cfgParity">
              <option value="N">None (N)</option>
              <option value="E">Even (E)</option>
              <option value="O">Odd (O)</option>
            </select>
          </label>
          <label class="fld">Stop Bits
            <select id="cfgStopBits">
              <option value="1">1</option>
              <option value="2">2</option>
            </select>
          </label>
          <label class="fld" id="fldNodeId" style="display:none">Node ID
            <input type="number" id="cfgNodeId" min="0" max="65535" value="0">
          </label>
        </div>
        <div id="commEthFields" class="form-grid" style="display:none">
          <label class="fld">Mode
            <select id="cfgEthMode">
              <option value="TCP">TCP</option>
              <option value="UDP">UDP</option>
            </select>
          </label>
          <label class="fld">IP / Host
            <input type="text" id="cfgIp" placeholder="192.168.1.100" maxlength="63">
          </label>
          <label class="fld">Remote Port
            <input type="number" id="cfgRemotePort" min="0" max="65535" value="0">
          </label>
          <label class="fld">Local Port
            <input type="number" id="cfgLocalPort" min="0" max="65535" value="0">
          </label>
        </div>
        <div class="row" style="justify-content:flex-end;margin-top:8px">
          <button type="button" class="btn pri" id="btnSaveComm">Save Communication</button>
        </div>
      </div>

      <div id="paneRaw" class="subtab-pane" role="tabpanel">
        <div class="comm-note">Direct test command &mdash; not saved to SD card. Works in RUN or STOP.</div>
        <div class="raw-init-row">
          <label class="raw-init-chk" for="rawInitEn">
            <input type="checkbox" id="rawInitEn">
            <span>InitCmd</span>
          </label>
          <input type="text" id="rawInitInput" placeholder="e.g. AA" maxlength="320" autocomplete="off" aria-label="Init command prefix">
          <select id="rawInitMode" aria-label="Init command input mode">
            <option value="HEX" selected>HEX</option>
            <option value="ASCII">ASCII</option>
          </select>
        </div>
        <div class="raw-controls">
          <input type="text" id="rawCmdInput" placeholder="Enter command (e.g. *IDN? or STATUS)" maxlength="320" autocomplete="off">
          <select id="rawCmdMode" aria-label="Command input mode">
            <option value="ASCII" selected>ASCII</option>
            <option value="HEX">HEX</option>
          </select>
          <select id="rawLineEnding" aria-label="Line ending">
            <option value="CR">CR (\r)</option>
            <option value="LF">LF (\n)</option>
            <option value="CRLF" selected>CRLF (\r\n)</option>
            <option value="NONE">NONE</option>
          </select>
          <button type="button" class="btn pri" id="btnSendRaw">Send</button>
          <button type="button" class="btn" id="btnClearRaw">Clear</button>
        </div>
        <div id="rawPreview" class="raw-preview" aria-live="polite">TX empty (0/64) &mdash; enter command bytes.</div>
        <div id="rawLog" class="raw-log" aria-live="polite"></div>
      </div>
    </div>
  </div>
</div>

<script>
"use strict";
const $=id=>document.getElementById(id);
const PORT_NAMES=["PORT_1","PORT_2","PORT_3","PORT_4","PORT_5","PORT_485","PORT_485_2","PORT_485_3","PORT_USB","PORT_ETH"];
const WL_MODES=["Hotspot (AP)","Network (STA)","AP + STA"];

let activeTab="dashboard";
let dirty=false, wlDirty=false, rtcDirty=false, commDirty=false;
let dirtyPorts=new Set();
let drivers=[];
let lastPorts=[];
let acqActive=false;
let lastAlarmCount=-1;
let lastOkTime=null;
let pollBusy=false, pollTimer=null, toastTimer=null, pauseUntil=0, pollFailCount=0;
let activeCfgPort=null;
let rawLogByPort={};
let rawBusy=false;
let rawInitUserEdited=false;
let rawLineEndUserEdited=false;
const THERMO_DEFAULT_INIT={THERMO42C:"AA",THERMO43C:"AB",THERMO48C:"B0",THERMO48I:"B1",THERMO49C:"B1",THERMO49I:"B2"};

function esc(s){
  return String(s??"").replace(/[&<>"']/g,c=>({"&":"&amp;","<":"&lt;",">":"&gt;",'"':"&quot;","'":"&#39;"}[c]));
}
function pad2(n){return String(n).padStart(2,"0");}
function fmtUptime(ms){
  const s=Math.floor((ms||0)/1000),d=Math.floor(s/86400),h=Math.floor((s%86400)/3600),m=Math.floor((s%3600)/60);
  if(d>0) return d+"d "+h+"h "+m+"m";
  if(h>0) return h+"h "+m+"m";
  return m+"m "+(s%60)+"s";
}
function fmtRtc(r){
  if(!r) return "--";
  return r.year+"-"+pad2(r.month)+"-"+pad2(r.day)+" "+pad2(r.hours)+":"+pad2(r.minutes)+":"+pad2(r.seconds);
}
function fmtSignal(rssi){
  const v=Number(rssi);
  if(isNaN(v)) return "--";
  if(v>=-55) return "Strong ("+v+" dBm)";
  if(v>=-70) return "Good ("+v+" dBm)";
  return "Weak ("+v+" dBm)";
}
function friendlyDriverName(name){
  return String(name||"None").replace(/_/g," ");
}
function setBadge(el,text,cls){
  if(!el) return;
  el.className="badge"+(cls?" "+cls:"");
  const hasDot=el.id==="hdrAcq"||el.id==="hdrLink";
  el.innerHTML=(hasDot?'<span class="dot"></span>':"")+"<span>"+esc(text)+"</span>";
}
function toast(msg,cls="info",ms=3500){
  const el=$("toast");
  el.textContent=msg;
  el.className="toast show "+cls;
  if(toastTimer) clearTimeout(toastTimer);
  if(ms>0) toastTimer=setTimeout(()=>{el.className="toast";},ms);
}
function setDirty(v){
  dirty=!!v;
  $("dirtyBar").classList.toggle("show",dirty);
}
function setOffline(isOff){
  $("offlineBar").classList.toggle("show",!!isOff);
  $("mainWrap").classList.toggle("stale",!!isOff);
  if(isOff){
    setBadge($("hdrLink"),"Offline","err");
    $("offlineSince").textContent=lastOkTime
      ? ("Last update at "+lastOkTime+". Trying to reconnect...")
      : "Trying to reconnect...";
  }else{
    const d=new Date();
    lastOkTime=pad2(d.getHours())+":"+pad2(d.getMinutes())+":"+pad2(d.getSeconds());
    setBadge($("hdrLink"),"Online","ok");
  }
}
function friendlyAlarmLabel(raw){
  let s=String(raw||"").trim();
  s=s.replace(/^P\d+:\s*/i,"");
  s=s.replace(/^SYS:\s*/i,"");
  const u=s.toUpperCase();
  if(u==="SD MISSING") return "SD card missing or not detected";
  if(u==="SD WRITE ERR") return "Failed to write data to SD card";
  if(u==="QUEUE FULL") return "Memory buffer full — acquisition paused";
  if(u==="QUEUE HIGH") return "Memory buffer nearly full";
  if(u==="RTC INVALID") return "Device clock is not set";
  if(u==="COMM TIMEOUT" || u==="COMM ERR 5") return "No response from sensor (timeout)";
  if(u==="COMM ERR 6") return "Communication error (check wiring / baud rate)";
  if(/^COMM ERR\s+\d+$/.test(u)) return "Communication error with sensor";
  if(/^ALM\s+0X[0-9A-F]+$/.test(u)) return "Internal sensor alarm reported";
  return s;
}
function updateAlarmBar(count,items){
  const n=Number(count||0);
  const bar=$("alarmBar");
  if(n<=0){
    bar.classList.remove("show");
    return;
  }
  bar.classList.add("show");
  $("alarmBarCount").textContent=n===1?"1 Active Alarm":(n+" Active Alarms");
  const first=(Array.isArray(items)&&items.length)?items[0]:null;
  $("alarmBarText").textContent=first?(" — "+friendlyAlarmLabel(first.label)+(n>1?" (+"+(n-1)+" more)":"")):" — Open Alarms to inspect.";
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

/* Theme Toggle */
$("btnTheme").addEventListener("click",()=>{
  const cur=document.documentElement.getAttribute("data-theme")==="light"?"light":"dark";
  const next=cur==="light"?"dark":"light";
  document.documentElement.setAttribute("data-theme",next);
  try{localStorage.setItem("dl_theme",next);}catch(e){}
});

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

function getPortSensorLabel(idx){
  const drvSel=$("p_drv_"+idx);
  const p=lastPorts.find(x=>x.port===idx);
  const drvId=drvSel?Number(drvSel.value):(p?Number(p.driverId):0);
  const drvObj=drivers.find(d=>Number(d.id)===drvId);
  return (drvObj&&drvObj.id!==0)?friendlyDriverName(drvObj.name):"";
}
function renderAlarms(el,data){
  const items=(data&&Array.isArray(data.items))?data.items:[];
  if(!items.length){
    el.innerHTML='<div class="alarm-empty"><svg class="ic-sm" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2.5" stroke-linecap="round" stroke-linejoin="round"><polyline points="20 6 9 17 4 12"/></svg><span>All systems normal — no active alarms.</span></div>';
    return;
  }
  const groups=[];
  const map=new Map();
  items.forEach(a=>{
    const key=a.isGeneral?"SYS":("P"+a.port);
    if(!map.has(key)){
      const scope=a.isGeneral?"System":(PORT_NAMES[a.port]||("Port "+a.port));
      const sensor=a.isGeneral?"":getPortSensorLabel(Number(a.port));
      const g={scope,sensor,labels:[]};
      map.set(key,g);
      groups.push(g);
    }
    map.get(key).labels.push(friendlyAlarmLabel(a.label));
  });
  el.innerHTML=groups.map(g=>{
    const title=g.sensor?('<span class="sub" style="font-weight:600">'+esc(g.sensor)+'</span>'):"";
    const cnt=g.labels.length>1?('<span class="badge err">'+g.labels.length+'</span>'):"";
    const body=g.labels.length===1
      ?'<div style="margin-top:2px">'+esc(g.labels[0])+'</div>'
      :'<ul class="alarm-items">'+g.labels.map(l=>'<li>'+esc(l)+'</li>').join("")+'</ul>';
    return '<div class="alarm-group"><div class="alarm-group-head"><div class="alarm-group-title"><span class="badge err">'+esc(g.scope)+'</span>'+title+'</div>'+cnt+'</div>'+body+'</div>';
  }).join("");
}

function renderState(s){
  const linkOk=(s.linkState!==0 && s.linkState!==6);
  setOffline(!linkOk);

  acqActive=!!s.acqActive;
  setBadge($("hdrAcq"),acqActive?"RUN":"STOP",acqActive?"ok":"warn");
  setBadge($("dashAcqDot"),acqActive?"Active":"Paused",acqActive?"ok":"warn");
  $("dashAcq").textContent=acqActive?"Recording":"Stopped";
  $("dashAcq").style.color=acqActive?"var(--ok-txt)":"var(--warn-txt)";
  $("btnAcq").textContent=acqActive?"Stop":"Start";
  $("btnAcq").className="btn "+(acqActive?"warn":"ok");
  $("dashUptime").textContent="Running for "+fmtUptime(s.uptimeMs);
  $("techUptime").textContent="Uptime: "+fmtUptime(s.uptimeMs)+" ("+(s.uptimeMs||0)+" ms)";

  let sd="Unknown",sdCol="var(--muted)",sdSub="Checking card...";
  if(s.sdAlarm){sd="Needs attention";sdCol="var(--err-txt)";sdSub="SD card missing or error — buffering data";}
  else if(s.sdSafeToRemove){sd="Safe to remove";sdCol="var(--warn-txt)";sdSub="Card is unmounted and ready to swap";}
  else if(s.sdReady){sd="Ready";sdCol="var(--ok-txt)";sdSub="Saving data normally";}
  $("dashSd").textContent=sd;
  $("dashSd").style.color=sdCol;

  const qMsg=s.queueFull?"Buffer full!":(s.queueHigh?"Buffer filling up":(s.queueEmpty?"All data saved":"Waiting to save batch"));
  $("dashSdSub").textContent=sdSub+" · "+qMsg;
  $("techSdFlags").textContent="SD flags: 0x"+(s.sdFlags||0).toString(16).toUpperCase();
  $("techQueue").textContent="Queue: "+(s.queueFull?"FULL":(s.queueHigh?"HIGH":(s.queueEmpty?"EMPTY":"OK")));

  const aCnt=Number(s.activeAlarms||0);
  $("dashPorts").textContent=s.activePorts??0;
  $("dashHealthSub").textContent=aCnt===0?"All clear — no active alarms":(aCnt===1?"1 alarm needs attention":aCnt+" alarms need attention");
  $("dashHealthSub").style.color=aCnt===0?"var(--ok-txt)":"var(--err-txt)";
  $("techLink").textContent="Frames RX "+(s.rxFrames||0)+" / TX "+(s.txFrames||0)+" / ERR "+(s.errSum||0);

  if(aCnt!==lastAlarmCount){
    lastAlarmCount=aCnt;
    if(aCnt>0) loadAlarms();
    else updateAlarmBar(0,[]);
  }
}

function renderRtc(r){
  const str=fmtRtc(r);
  $("hdrRtc").textContent=pad2(r.hours)+":"+pad2(r.minutes)+":"+pad2(r.seconds);
  $("dashRtc").textContent=str;
  $("dashRtcSub").textContent=r.valid?"Clock is set and running":"Clock needs to be set";
  $("dashRtcSub").style.color=r.valid?"var(--muted)":"var(--err-txt)";
  $("sysRtcNow").textContent=str;
  setBadge($("sysRtcValid"),r.valid?"Clock OK":"Set Required",r.valid?"ok":"err");
  if(!rtcDirty && !isFocusedInside($("rtcDate")) && !isFocusedInside($("rtcTime")) && !isFocusedInside($("rtcDow"))){
    $("rtcDate").value=r.year+"-"+pad2(r.month)+"-"+pad2(r.day);
    $("rtcTime").value=pad2(r.hours)+":"+pad2(r.minutes)+":"+pad2(r.seconds);
    if(r.dayOfWeek>=1 && r.dayOfWeek<=7) $("rtcDow").value=String(r.dayOfWeek);
  }
}

function renderWireless(w){
  const wm=WL_MODES[w.wifiMode]||String(w.wifiMode);
  setBadge($("dashWifiBadge"),w.wifiUp?"On":"Off",w.wifiUp?"ok":"warn");
  const wc=Number(w.wifiClients||0);
  $("dashWifiInfo").textContent=w.wifiUp
    ? (wm+" · "+(w.ip||"--")+" · "+wc+(wc===1?" device connected":" devices connected"))
    : "WiFi is turned off";

  setBadge($("dashBleBadge"),w.bleUp?"On":"Off",w.bleUp?"ok":"warn");
  const bc=Number(w.bleClients||0);
  $("dashBleInfo").textContent=w.bleUp
    ? ((w.bleName||"Bluetooth")+" · "+bc+(bc===1?" device connected":" devices connected"))
    : "Bluetooth is turned off";

  const synced=(w.appliedCfgSeq===w.desiredCfgSeq);
  setBadge($("wlSyncBadge"),synced?"Synced":"Applying...",synced?"ok":"warn");
  $("wlFriendlyStatus").textContent="Address: "+(w.ip||"--")+(w.staConnected?" · Connected to network":"");
  $("techWlStatus").textContent="IP: "+(w.ip||"--")+" | MAC: "+(w.mac||"--")+" | Err: "+(w.lastErr||0);
  $("techWlSeq").textContent="Config revision: "+(w.appliedCfgSeq||0)+" / "+(w.desiredCfgSeq||0);

  const formFocused=isFocusedInside($("wlSsid"))||isFocusedInside($("wlPass"))||isFocusedInside($("wlBleName"))||isFocusedInside($("wlMode"))||isFocusedInside($("wlWifiEn"))||isFocusedInside($("wlBleEn"));
  if(!wlDirty && !formFocused){
    $("wlWifiEn").checked=!!w.wifiEnabled;
    $("wlBleEn").checked=!!w.bleEnabled;
    $("wlMode").value=String(w.wifiMode??0);
    $("wlSsid").value=w.ssid||"";
    $("wlBleName").value=w.bleName||"";
    $("wlPass").value="";
    $("wlPass").placeholder=w.hasPass?"Saved (leave blank to keep)":"Enter password (optional)";
  }

  const wd=Array.isArray(w.wifiDevices)?w.wifiDevices:[];
  $("wlWifiCnt").textContent=wd.length;
  $("wlWifiDevs").innerHTML=wd.length?wd.map(d=>
    '<tr><td data-label="Device"><strong>'+esc(d.name||"Unknown device")+'</strong></td>'+
    '<td data-label="IP Address" class="mono">'+esc(d.ip||"-")+'</td>'+
    '<td data-label="Signal">'+esc(fmtSignal(d.rssi))+'</td>'+
    '<td data-label="MAC" class="mono sub">'+esc(d.mac)+'</td></tr>'
  ).join(""):'<tr><td colspan="4" class="empty-cell no-lbl">No WiFi devices connected.</td></tr>';

  const bd=Array.isArray(w.bleDevices)?w.bleDevices:[];
  $("wlBleCnt").textContent=bd.length;
  $("wlBleDevs").innerHTML=bd.length?bd.map(d=>
    '<tr><td data-label="Device"><strong>'+esc(d.name||"Unknown device")+'</strong></td>'+
    '<td data-label="Signal">'+esc(fmtSignal(d.rssi))+'</td>'+
    '<td data-label="MAC" class="mono sub">'+esc(d.mac)+'</td></tr>'
  ).join(""):'<tr><td colspan="3" class="empty-cell no-lbl">No Bluetooth devices connected.</td></tr>';
}

function portGroup(idx){
  if(idx<=4) return "RS-232 Ports";
  if(idx<=7) return "RS-485 Ports";
  if(idx===8) return "USB Port";
  return "Ethernet Port";
}
function driverOptions(selectedId){
  return drivers.map(d=>'<option value="'+d.id+'"'+(Number(d.id)===Number(selectedId)?" selected":"")+'>'+esc(friendlyDriverName(d.name))+'</option>').join("");
}
function renderPorts(cfg){
  const list=Array.isArray(cfg.ports)?cfg.ports:[];
  lastPorts=list;
  const groups=["RS-232 Ports","RS-485 Ports","USB Port","Ethernet Port"];
  const c=$("portsContainer");
  let existingFocus=null;
  if(c.contains(document.activeElement) && document.activeElement.dataset && document.activeElement.dataset.port){
    existingFocus=document.activeElement.dataset.port;
  }
  if(existingFocus!==null || dirtyPorts.size>0) return;

  c.innerHTML=groups.map(g=>{
    const rows=list.filter(p=>portGroup(p.port)===g);
    if(!rows.length) return "";
    return '<div class="card"><h3>'+esc(g)+'</h3><div class="tbl-wrap"><table class="port-tbl stack-tbl">'+
      '<thead><tr><th>Port</th><th>Enabled</th><th>Sensor Model</th><th>Node ID</th><th></th></tr></thead><tbody>'+
      rows.map(p=>{
        const idx=p.port;
        const name=PORT_NAMES[idx]||("PORT_"+idx);
        const nodeDis=p.customNodeId?"":"disabled";
        return '<tr data-row="'+idx+'">'+
          '<td data-label="Port" class="mono"><strong>'+esc(name)+'</strong></td>'+
          '<td data-label="Enabled"><label class="chk" style="margin:0"><input type="checkbox" id="p_act_'+idx+'" data-port="'+idx+'"'+(p.active?" checked":"")+'></label></td>'+
          '<td data-label="Sensor Model" class="inp-cell"><select id="p_drv_'+idx+'" data-port="'+idx+'">'+driverOptions(p.driverId)+'</select></td>'+
          '<td data-label="Node ID" class="inp-cell"><input type="number" id="p_nid_'+idx+'" data-port="'+idx+'" min="0" max="65535" value="'+esc(p.nodeId)+'" '+nodeDis+'></td>'+
          '<td class="act-cell no-lbl"><div class="act-btns"><button type="button" class="btn sm" onclick="openPortCfg('+idx+')">Configure</button><button type="button" class="btn pri sm" onclick="applyPort('+idx+')">Apply</button></div></td>'+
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
    toast((PORT_NAMES[idx]||("PORT_"+idx))+" updated. Tap Save Changes to keep it.","ok");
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
    toast("Could not load ports: "+e.message,"error",4000);
  }
}

function portCfgType(port){
  const p=Number(port);
  if(p>=0 && p<=4) return "RS232";
  if(p>=5 && p<=7) return "RS485";
  if(p===8) return "USB";
  return "ETH";
}
function setPortCfgSubtab(tab){
  const isComm=(tab!=="raw");
  $("subtabComm").classList.toggle("active",isComm);
  $("subtabComm").setAttribute("aria-selected",isComm?"true":"false");
  $("subtabRaw").classList.toggle("active",!isComm);
  $("subtabRaw").setAttribute("aria-selected",!isComm?"true":"false");
  $("paneComm").classList.toggle("active",isComm);
  $("paneRaw").classList.toggle("active",!isComm);
  if(!isComm) renderRawLog(activeCfgPort);
}
function applyCommFieldVisibility(port){
  const t=portCfgType(port);
  const isEth=(t==="ETH");
  const is485=(t==="RS485");
  $("commSerialFields").style.display=isEth?"none":"grid";
  $("commEthFields").style.display=isEth?"grid":"none";
  $("fldDataBits").style.display=is485?"none":"flex";
  $("fldNodeId").style.display=is485?"flex":"none";
}
function fillCommForm(d){
  $("cfgBaud").value=String(d.baud||9600);
  $("cfgDataBits").value=String(d.dataBits===7?7:8);
  $("cfgParity").value=(d.parity==="E"||d.parity==="O")?d.parity:"N";
  $("cfgStopBits").value=String(Number(d.stopBits)===2?2:1);
  $("cfgNodeId").value=String(d.nodeId!=null?d.nodeId:0);
  $("cfgEthMode").value=(d.ethMode==="UDP")?"UDP":"TCP";
  $("cfgIp").value=d.ip||"";
  $("cfgRemotePort").value=String(d.remotePort!=null?d.remotePort:0);
  $("cfgLocalPort").value=String(d.localPort!=null?d.localPort:0);
}
function defaultInitCmdForPort(portIdx,nodeIdOverride){
  const idx=Number(portIdx);
  const drvSel=$("p_drv_"+idx);
  const p=lastPorts.find(x=>Number(x.port)===idx);
  const drvId=drvSel?Number(drvSel.value):(p?Number(p.driverId):0);
  const drvObj=drivers.find(d=>Number(d.id)===drvId);
  if(!drvObj || Number(drvObj.id)===0) return null;
  const norm=String(drvObj.name||"").toUpperCase().replace(/[^A-Z0-9]/g,"");
  const baseHex=THERMO_DEFAULT_INIT[norm];
  if(!baseHex) return null;
  const rawNid=(nodeIdOverride!==undefined && nodeIdOverride!==null && nodeIdOverride!=="")?nodeIdOverride:(p && p.nodeId!=null?p.nodeId:null);
  if(rawNid!==null && rawNid!==""){
    const nid=Number(rawNid);
    if(Number.isInteger(nid) && nid>=0 && nid<=127){
      if((p && p.customNodeId) || nid>0){
        return (0x80+nid).toString(16).toUpperCase().padStart(2,"0");
      }
    }
  }
  return baseHex;
}
function applyRawDefaultsForPort(portIdx,nodeIdOverride){
  const initHex=defaultInitCmdForPort(portIdx,nodeIdOverride);
  if(!rawInitUserEdited){
    if(initHex){
      $("rawInitEn").checked=true;
      $("rawInitInput").value=initHex;
      $("rawInitMode").value="HEX";
    }else{
      $("rawInitEn").checked=false;
      $("rawInitInput").value="";
      $("rawInitMode").value="HEX";
    }
  }
  if(!rawLineEndUserEdited){
    $("rawLineEnding").value=initHex?"CR":"CRLF";
  }
  updateRawPreview();
}
async function openPortCfg(idx){
  activeCfgPort=Number(idx);
  commDirty=false;
  rawInitUserEdited=false;
  rawLineEndUserEdited=false;
  const name=PORT_NAMES[activeCfgPort]||("PORT_"+activeCfgPort);
  const drvSel=$("p_drv_"+activeCfgPort);
  const p=lastPorts.find(x=>x.port===activeCfgPort);
  const drvId=drvSel?Number(drvSel.value):(p?Number(p.driverId):0);
  const drvObj=drivers.find(d=>Number(d.id)===drvId);
  const sensorLabel=(drvObj&&drvObj.id!==0)?friendlyDriverName(drvObj.name):"No sensor";
  $("portCfgTitle").textContent=name+" — "+sensorLabel;
  applyCommFieldVisibility(activeCfgPort);
  $("rawCmdInput").value="";
  $("rawCmdMode").value="ASCII";
  applyRawDefaultsForPort(activeCfgPort,null);
  $("commStatusNote").textContent="Loading communication parameters...";
  $("btnSaveComm").disabled=true;
  setPortCfgSubtab("comm");
  renderRawLog(activeCfgPort);
  $("portCfgModal").classList.add("show");
  try{
    const d=await api("/api/port/comm?port="+encodeURIComponent(activeCfgPort));
    if(activeCfgPort===Number(idx)){
      fillCommForm(d||{});
      if(d && d.nodeId!=null) applyRawDefaultsForPort(activeCfgPort,d.nodeId);
      commDirty=false;
      $("commStatusNote").textContent="Parameters loaded from active configuration.";
      $("btnSaveComm").disabled=false;
    }
  }catch(e){
    if(activeCfgPort===Number(idx)){
      $("commStatusNote").textContent="Could not load current settings: "+e.message;
      $("btnSaveComm").disabled=false;
    }
  }
}
function closePortCfg(){
  $("portCfgModal").classList.remove("show");
  activeCfgPort=null;
  commDirty=false;
}
function parseHexBytes(str){
  const s=String(str??"").trim();
  if(!s) return {ok:true,bytes:[]};
  const tokens=s.split(/[\s,:]+/).filter(Boolean);
  const out=[];
  for(let i=0;i<tokens.length;i++){
    let t=tokens[i];
    if(t.startsWith("0x")||t.startsWith("0X")){
      t=t.slice(2);
      if(!t.length) return {ok:false,bytes:[],error:"Bare 0x prefix"};
    }
    if(/[^0-9a-fA-F]/.test(t)) return {ok:false,bytes:[],error:"Invalid hex character"};
    if((t.length%2)!==0) return {ok:false,bytes:[],error:"Odd hex nibble count"};
    for(let j=0;j<t.length;j+=2){
      out.push(parseInt(t.slice(j,j+2),16));
    }
  }
  return {ok:true,bytes:out};
}
function utf8Bytes(str){
  const s=String(str??"");
  if(typeof TextEncoder!=="undefined") return Array.from(new TextEncoder().encode(s));
  const out=[];
  for(let i=0;i<s.length;i++){
    const c=s.charCodeAt(i);
    if(c<0x80){out.push(c);}
    else if(c<0x800){out.push(0xC0|(c>>6),0x80|(c&0x3F));}
    else{out.push(0xE0|(c>>12),0x80|((c>>6)&0x3F),0x80|(c&0x3F));}
  }
  return out;
}
function bytesToHex(bytes){
  return (bytes||[]).map(b=>Number(b&0xFF).toString(16).toUpperCase().padStart(2,"0")).join(" ");
}
function fmtDisplayBytes(str){
  const s=String(str??"");
  let out="";
  for(let i=0;i<s.length;i++){
    const code=s.charCodeAt(i);
    if((code<0x20 && code!==0x0D && code!==0x0A && code!==0x09) || (code>=0x7F && code<=0xFF)){
      out+="<"+code.toString(16).toUpperCase().padStart(2,"0")+">";
    }else{
      out+=s[i];
    }
  }
  return out;
}
function buildRawTxBytes(){
  const bytes=[];
  if($("rawInitEn").checked){
    const initStr=$("rawInitInput").value;
    const initMode=$("rawInitMode").value||"HEX";
    if(initMode==="HEX"){
      const r=parseHexBytes(initStr);
      if(!r.ok) return {ok:false,bytes:[],error:"InitCmd: "+r.error};
      for(let i=0;i<r.bytes.length;i++) bytes.push(r.bytes[i]);
    }else{
      const b=utf8Bytes(initStr);
      for(let i=0;i<b.length;i++) bytes.push(b[i]);
    }
  }
  const cmdStr=$("rawCmdInput").value;
  const cmdMode=$("rawCmdMode").value||"ASCII";
  if(cmdMode==="HEX"){
    const r=parseHexBytes(cmdStr);
    if(!r.ok) return {ok:false,bytes:[],error:"Command: "+r.error};
    for(let i=0;i<r.bytes.length;i++) bytes.push(r.bytes[i]);
  }else{
    const b=utf8Bytes(cmdStr);
    for(let i=0;i<b.length;i++) bytes.push(b[i]);
  }
  const le=$("rawLineEnding").value||"CRLF";
  if(le==="CR") bytes.push(0x0D);
  else if(le==="LF") bytes.push(0x0A);
  else if(le==="CRLF"){bytes.push(0x0D,0x0A);}
  if(bytes.length<1) return {ok:false,bytes:[],error:"TX empty (0/64) — enter command bytes."};
  if(bytes.length>64) return {ok:false,bytes:bytes,error:"TX overflow ("+bytes.length+"/64) — max 64 bytes."};
  return {ok:true,bytes:bytes,error:""};
}
function updateRawPreview(){
  const pv=$("rawPreview");
  const btn=$("btnSendRaw");
  const cmdInput=$("rawCmdInput");
  if(cmdInput){
    cmdInput.placeholder=($("rawCmdMode").value==="HEX")?"e.g. 6E 6F or AA6E6F0D":"Enter command (e.g. *IDN? or STATUS)";
  }
  if(!pv) return;
  const tx=buildRawTxBytes();
  if(!tx.ok){
    pv.classList.add("err");
    pv.textContent=tx.error;
    if(btn && !rawBusy) btn.disabled=true;
  }else{
    pv.classList.remove("err");
    pv.textContent="TX bytes ("+tx.bytes.length+"/64): "+bytesToHex(tx.bytes);
    if(btn && !rawBusy) btn.disabled=false;
  }
}
function pushRawLog(port,dir,text){
  const k=String(port);
  if(!rawLogByPort[k]) rawLogByPort[k]=[];
  const now=new Date();
  const ts=pad2(now.getHours())+":"+pad2(now.getMinutes())+":"+pad2(now.getSeconds());
  rawLogByPort[k].push({ts:ts,dir:dir,text:String(text??"")});
  if(rawLogByPort[k].length>100) rawLogByPort[k].splice(0,rawLogByPort[k].length-100);
  if(activeCfgPort!==null && String(activeCfgPort)===k) renderRawLog(activeCfgPort);
}
function renderRawLog(port){
  const box=$("rawLog");
  if(!box) return;
  const list=(port!==null && rawLogByPort[String(port)])?rawLogByPort[String(port)]:[];
  if(!list.length){
    box.innerHTML='<div class="raw-empty">No commands sent yet for this port.</div>';
    return;
  }
  box.innerHTML=list.map(e=>{
    const cls=(e.dir==="TX")?"tx":(e.dir==="RX")?"rx":"err";
    return '<div class="log-line">'+
      '<span class="log-ts">'+esc(e.ts)+'</span>'+
      '<span class="log-badge '+cls+'">'+esc(e.dir)+'</span>'+
      '<span class="log-msg">'+esc(e.text)+'</span>'+
    '</div>';
  }).join("");
  box.scrollTop=box.scrollHeight;
}
async function sendRawCmd(){
  if(rawBusy || activeCfgPort===null) return;
  const tx=buildRawTxBytes();
  if(!tx.ok){updateRawPreview();return;}
  const port=activeCfgPort;
  const cmd=$("rawCmdInput").value;
  const mode=$("rawCmdMode").value||"ASCII";
  const initEn=$("rawInitEn").checked;
  const initCmd=initEn?$("rawInitInput").value:"";
  const initMode=$("rawInitMode").value||"HEX";
  const lineEnding=$("rawLineEnding").value||"CRLF";
  rawBusy=true;
  $("btnSendRaw").disabled=true;
  const localHex=bytesToHex(tx.bytes);
  try{
    const r=await api("/api/port/cmd","POST",{port:port,cmd:cmd,mode:mode,initCmd:initCmd,initMode:initMode,lineEnding:lineEnding,timeoutMs:2000});
    const txShown=(r && r.txHex)?r.txHex:localHex;
    pushRawLog(port,"TX",txShown);
    const elapsed=(r && r.elapsedMs!=null)?" ("+r.elapsedMs+" ms)":"";
    if(r && r.status==="OK"){
      pushRawLog(port,"RX",fmtDisplayBytes(r.rx!==undefined?r.rx:"")+elapsed);
    }else if(r && r.status==="TIMEOUT"){
      pushRawLog(port,"ERR","TIMEOUT"+elapsed+(r.rx?" | "+fmtDisplayBytes(r.rx):""));
    }else{
      pushRawLog(port,"ERR",(r && r.rx?fmtDisplayBytes(r.rx):"Command error")+elapsed);
    }
  }catch(e){
    pushRawLog(port,"TX",localHex);
    pushRawLog(port,"ERR",e.message||"Request failed");
  }finally{
    rawBusy=false;
    updateRawPreview();
  }
}
async function loadWireless(force){
  try{
    if(force) wlDirty=false;
    const w=await api("/api/wireless");
    renderWireless(w);
  }catch(e){
    toast("Could not load wireless: "+e.message,"error",4000);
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
    updateAlarmBar(a.activeCount??((a.items||[]).length),a.items);
  }catch(e){}
}

async function clearAllAlarms(){
  try{
    await api("/api/alarms/clear","POST",{});
    toast("All alarms cleared.","ok");
    lastAlarmCount=0;
    updateAlarmBar(0,[]);
    loadAlarms();
    pollOnce();
  }catch(e){toast("Could not clear alarms: "+e.message,"error",5000);}
}

async function pollOnce(){
  if(pollBusy || Date.now()<pauseUntil) return;
  pollBusy=true;
  try{
    const s=await api("/api/state");
    pollFailCount=0;
    renderState(s);
    if(activeTab==="dashboard"){
      const [r,a,w]=await Promise.all([api("/api/rtc"),api("/api/alarms"),api("/api/wireless")]);
      renderRtc(r);
      renderAlarms($("dashAlarms"),a);
      updateAlarmBar(a.activeCount??((a.items||[]).length),a.items);
      renderWireless(w);
    }else if(activeTab==="wireless"){
      const w=await api("/api/wireless");
      renderWireless(w);
    }else if(activeTab==="system"){
      const [r,a]=await Promise.all([api("/api/rtc"),api("/api/alarms")]);
      renderRtc(r);
      renderAlarms($("sysAlarms"),a);
      updateAlarmBar(a.activeCount??((a.items||[]).length),a.items);
    }else{
      const r=await api("/api/rtc");
      renderRtc(r);
    }
  }catch(e){
    pollFailCount++;
    if(pollFailCount>=2) setOffline(true);
  }finally{
    pollBusy=false;
  }
}

$("btnViewAlarms").addEventListener("click",()=>{
  switchTab("system");
  setTimeout(()=>{const el=$("sysAlarmsCard");if(el) el.scrollIntoView({behavior:"smooth",block:"start"});},60);
});
$("btnClearAlarmsTop").addEventListener("click",clearAllAlarms);
$("btnClearAlarms").addEventListener("click",clearAllAlarms);

$("btnAcq").addEventListener("click",async()=>{
  try{
    const r=await api("/api/acq","POST",{run:!acqActive});
    acqActive=!!r.acqActive;
    toast("Data logging "+(acqActive?"started.":"stopped."),"ok");
    pollOnce();
  }catch(e){toast("Error: "+e.message,"error",5000);}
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
      toast("Wireless updated. Tap Save Changes to keep it.","ok");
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
    toast("Please choose a valid date and time.","error");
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
    toast("Device clock updated.","ok");
    loadRtc(true);
  }catch(e){toast("Clock error: "+e.message,"error",5000);}
});

$("btnSave").addEventListener("click",async()=>{
  const btn=$("btnSave");
  btn.disabled=true;
  pauseUntil=Date.now()+1500;
  try{
    await api("/api/config/save","POST",{});
    setDirty(false);
    dirtyPorts.clear();
    wlDirty=false;
    pollFailCount=0;
    toast("All changes saved permanently.","ok");
  }catch(e){toast("Save error: "+e.message,"error",5000);}
  finally{
    btn.disabled=false;
    pauseUntil=0;
    pollOnce();
  }
});
$("btnDiscard").addEventListener("click",async()=>{
  const btn=$("btnDiscard");
  btn.disabled=true;
  pauseUntil=Date.now()+1500;
  try{
    await api("/api/config/discard","POST",{});
    setDirty(false);
    dirtyPorts.clear();
    wlDirty=false;
    pollFailCount=0;
    toast("Changes discarded.","ok");
    loadPorts(true);
    loadWireless(true);
  }catch(e){toast("Discard error: "+e.message,"error",5000);}
  finally{
    btn.disabled=false;
    pauseUntil=0;
    pollOnce();
  }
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
      toast("Factory reset in progress...","warn",4500);
      setTimeout(()=>pollOnce(),2200);
    }else{
      toast("Factory defaults restored.","ok");
      pollOnce();
    }
  }catch(e){toast("Reset error: "+e.message,"error",5000);}
});

$("btnClosePortCfg").addEventListener("click",closePortCfg);
$("portCfgModal").addEventListener("click",e=>{if(e.target===$("portCfgModal")) closePortCfg();});
$("subtabComm").addEventListener("click",()=>setPortCfgSubtab("comm"));
$("subtabRaw").addEventListener("click",()=>setPortCfgSubtab("raw"));
["cfgBaud","cfgDataBits","cfgParity","cfgStopBits","cfgNodeId","cfgEthMode","cfgIp","cfgRemotePort","cfgLocalPort"].forEach(id=>{
  $(id).addEventListener("change",()=>{commDirty=true;});
  $(id).addEventListener("input",()=>{commDirty=true;});
});
$("btnSaveComm").addEventListener("click",async()=>{
  if(activeCfgPort===null) return;
  const body={
    port:activeCfgPort,
    baud:Number($("cfgBaud").value||9600),
    dataBits:Number($("cfgDataBits").value||8),
    parity:$("cfgParity").value||"N",
    stopBits:Number($("cfgStopBits").value||1),
    nodeId:Number($("cfgNodeId").value||0),
    ip:$("cfgIp").value.trim(),
    remotePort:Number($("cfgRemotePort").value||0),
    localPort:Number($("cfgLocalPort").value||0),
    ethMode:$("cfgEthMode").value||"TCP"
  };
  try{
    await api("/api/port/comm","POST",body);
    commDirty=false;
    setDirty(true);
    $("commStatusNote").textContent="Saved to RAM. Tap Save Changes to persist.";
    toast((PORT_NAMES[activeCfgPort]||("PORT_"+activeCfgPort))+" communication updated.","ok");
    pollOnce();
  }catch(e){
    toast("Communication error: "+e.message,"error",5000);
  }
});
$("btnSendRaw").addEventListener("click",sendRawCmd);
$("rawCmdInput").addEventListener("keydown",e=>{if(e.key==="Enter"){e.preventDefault();sendRawCmd();}});
$("rawInitEn").addEventListener("change",()=>{rawInitUserEdited=true;updateRawPreview();});
$("rawInitInput").addEventListener("input",()=>{rawInitUserEdited=true;updateRawPreview();});
$("rawInitMode").addEventListener("change",()=>{rawInitUserEdited=true;updateRawPreview();});
$("rawCmdInput").addEventListener("input",updateRawPreview);
$("rawCmdMode").addEventListener("change",updateRawPreview);
$("rawLineEnding").addEventListener("change",()=>{rawLineEndUserEdited=true;updateRawPreview();});
$("btnClearRaw").addEventListener("click",()=>{
  if(activeCfgPort===null) return;
  rawLogByPort[String(activeCfgPort)]=[];
  renderRawLog(activeCfgPort);
});
document.addEventListener("keydown",e=>{
  if(e.key==="Escape" && $("portCfgModal").classList.contains("show")) closePortCfg();
});

pollOnce();
pollTimer=setInterval(pollOnce,2000);
</script>
</body>
</html>)rawliteral";

#endif /* WEB_UI_H */
