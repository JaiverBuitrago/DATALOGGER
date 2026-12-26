#!/usr/bin/env python3
"""Local preview and mock API server for DATALOGGER ESP32-S3 Web UI.

Reads INDEX_HTML directly from esp32_link/src/web_ui.h on every GET / so
visual edits can be previewed in a browser with hot reload and zero duplication.
A small dev-only scenario bar is injected ONLY by this HTTP server (never into
web_ui.h).

Usage:
    python tools/web_ui_preview.py --port 8080
    python tools/web_ui_preview.py --dump-js
"""
from __future__ import annotations

import argparse
import copy
import datetime as dt
import json
import re
import sys
import threading
import time
from http import HTTPStatus
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from urllib.parse import parse_qs, urlparse

REPO_ROOT = Path(__file__).resolve().parent.parent
WEB_UI_PATH = REPO_ROOT / "esp32_link" / "src" / "web_ui.h"

RAW_HTML_RE = re.compile(r'R"rawliteral\((.*?)\)rawliteral"', re.DOTALL)
SCRIPT_RE = re.compile(r"<script(?:\s[^>]*)?>(.*?)</script>", re.DOTALL | re.IGNORECASE)

DEV_BAR_HTML = """
<div id="__mockBar" style="position:fixed;right:10px;bottom:84px;z-index:9999;background:#0f172a;color:#e2e8f0;border:1px solid #475569;border-radius:10px;padding:6px 8px;display:flex;gap:5px;flex-wrap:wrap;align-items:center;font:600 11px/1.2 system-ui,sans-serif;box-shadow:0 8px 24px rgba(0,0,0,.35);opacity:.92">
  <span style="color:#38bdf8;margin-right:2px">MOCK</span>
  <button type="button" onclick="__mockSet('run')" style="padding:4px 7px;border-radius:6px;border:1px solid #475569;background:#1e293b;color:#f8fafc;cursor:pointer">RUN</button>
  <button type="button" onclick="__mockSet('stop')" style="padding:4px 7px;border-radius:6px;border:1px solid #475569;background:#1e293b;color:#f8fafc;cursor:pointer">STOP</button>
  <button type="button" onclick="__mockSet('alarms')" style="padding:4px 7px;border-radius:6px;border:1px solid #ef4444;background:#7f1d1d;color:#fecaca;cursor:pointer">ALARMS</button>
  <button type="button" onclick="__mockSet('sd_warn')" style="padding:4px 7px;border-radius:6px;border:1px solid #f59e0b;background:#78350f;color:#fde68a;cursor:pointer">SD WARN</button>
  <button type="button" onclick="__mockSet('dirty')" style="padding:4px 7px;border-radius:6px;border:1px solid #f59e0b;background:#1e293b;color:#fde68a;cursor:pointer">DIRTY</button>
  <button type="button" onclick="__mockSet('offline')" style="padding:4px 7px;border-radius:6px;border:1px solid #94a3b8;background:#334155;color:#f8fafc;cursor:pointer">OFFLINE</button>
</div>
<script>
async function __mockSet(name){
  await fetch('/_mock/scenario?name='+encodeURIComponent(name),{method:'POST'});
  if(name==='dirty' && typeof setDirty==='function') setDirty(true);
  if(name==='run' || name==='stop'){ if(typeof setDirty==='function') setDirty(false); }
  if(typeof pollOnce==='function') pollOnce();
}
</script>
"""


def extract_index_html() -> str:
    text = WEB_UI_PATH.read_text(encoding="utf-8")
    m = RAW_HTML_RE.search(text)
    if not m:
        raise ValueError(f'Could not find R"rawliteral(...)rawliteral" in {WEB_UI_PATH}')
    return m.group(1)


def default_drivers() -> list[dict]:
    return [
        {"id": 0, "name": "NONE"},
        {"id": 1, "name": "THERMO_42C"},
        {"id": 2, "name": "THERMO_43C"},
        {"id": 3, "name": "THERMO_48I"},
        {"id": 4, "name": "THERMO_49I"},
        {"id": 5, "name": "API_400A"},
        {"id": 6, "name": "BAM_1020"},
        {"id": 7, "name": "PARTISOL_2025"},
    ]


def _default_comm(idx: int) -> dict:
    if idx in (5, 6, 7):
        baud, node_id, ip, remote_port = 9600, (42 if idx == 5 else 1), "", 0
    elif idx == 8:
        baud, node_id, ip, remote_port = 115200, 0, "", 0
    elif idx == 9:
        baud, node_id, ip, remote_port = 0, 0, "192.168.1.50", 5000
    else:
        baud, node_id, ip, remote_port = 9600, 0, "", 0
    return {
        "baud": baud,
        "dataBits": 8,
        "parity": "N",
        "stopBits": 1,
        "nodeId": node_id,
        "ip": ip,
        "remotePort": remote_port,
        "localPort": 0,
        "ethMode": "TCP",
    }


def default_ports() -> list[dict]:
    modes = [0, 0, 0, 0, 0, 1, 1, 1, 3, 4]
    ports = []
    for idx in range(10):
        active = idx in (0, 4, 5)
        driver_id = 5 if idx == 0 else (1 if idx == 4 else (6 if idx == 5 else 0))
        comm = _default_comm(idx)
        ports.append(
            {
                "port": idx,
                "active": active,
                "driverId": driver_id,
                "transportMode": modes[idx],
                "nodeId": comm["nodeId"],
                "flags": 0,
                "customNodeId": idx in (5, 6, 7),
                "ethEndpoint": idx == 9,
                "comm": comm,
            }
        )
    return ports


def default_wireless() -> dict:
    return {
        "wifiEnabled": True,
        "bleEnabled": True,
        "wifiMode": 0,
        "ssid": "DATALOGGER-AP",
        "hasPass": True,
        "bleName": "DATALOGGER-BLE",
        "wifiUp": True,
        "bleUp": True,
        "staConnected": False,
        "lastErr": 0,
        "desiredCfgSeq": 3,
        "appliedCfgSeq": 3,
        "ip": "192.168.4.1",
        "mac": "34:85:18:AB:CD:EF",
        "wifiClients": 2,
        "bleClients": 1,
        "wifiDevices": [
            {"mac": "A4:5E:60:11:22:33", "ip": "192.168.4.2", "rssi": -48, "flags": 1, "name": "Field-Laptop"},
            {"mac": "DC:A9:04:77:88:99", "ip": "192.168.4.3", "rssi": -61, "flags": 1, "name": "Operator-Phone"},
        ],
        "bleDevices": [
            {"mac": "5C:F9:38:44:55:66", "ip": "", "rssi": -54, "flags": 1, "name": "Sensor-Tag-01"},
        ],
    }


class MockState:
    def __init__(self) -> None:
        self.lock = threading.Lock()
        self.started_at = time.monotonic()
        self.offline = False
        self.scenario = "run"
        self.acq_active = True
        self.sd_flags = 0x01
        self.sd_ready = True
        self.sd_safe_to_remove = False
        self.sd_alarm = False
        self.queue_empty = False
        self.queue_full = False
        self.queue_high = False
        self.rx_frames = 1482
        self.tx_frames = 1480
        self.err_sum = 0
        self.link_state = 1
        self.general_mask = 0
        self.alarms: list[dict] = []
        self.drivers = default_drivers()
        self.ports = default_ports()
        self.saved_ports = copy.deepcopy(self.ports)
        self.wireless = default_wireless()
        self.saved_wireless = copy.deepcopy(self.wireless)
        now = dt.datetime.now()
        self.rtc = {
            "year": now.year,
            "month": now.month,
            "day": now.day,
            "hours": now.hour,
            "minutes": now.minute,
            "seconds": now.second,
            "dayOfWeek": now.isoweekday(),
            "valid": True,
        }

    def apply_scenario(self, name: str) -> None:
        with self.lock:
            self.scenario = name
            self.offline = False
            self.link_state = 1
            if name == "run":
                self.acq_active = True
                self.sd_ready = True
                self.sd_safe_to_remove = False
                self.sd_alarm = False
                self.sd_flags = 0x01
                self.queue_empty = False
                self.queue_full = False
                self.queue_high = False
                self.general_mask = 0
                self.err_sum = 0
                self.alarms = []
            elif name == "stop":
                self.acq_active = False
                self.sd_ready = True
                self.sd_safe_to_remove = True
                self.sd_alarm = False
                self.sd_flags = 0x02
                self.queue_empty = True
                self.queue_full = False
                self.queue_high = False
                self.general_mask = 0
                self.alarms = []
            elif name == "alarms":
                self.acq_active = True
                self.sd_ready = False
                self.sd_safe_to_remove = False
                self.sd_alarm = True
                self.sd_flags = 0x04
                self.queue_empty = False
                self.queue_full = False
                self.queue_high = True
                self.general_mask = 0x03
                self.err_sum = 14
                self.alarms = [
                    {"isGeneral": True, "port": 0, "label": "SD card removed - buffering data in RAM"},
                    {"isGeneral": False, "port": 4, "label": "No response from analyzer (timeout)"},
                    {"isGeneral": False, "port": 4, "label": "Sample flow low"},
                    {"isGeneral": False, "port": 4, "label": "Lamp intensity warning"},
                    {"isGeneral": False, "port": 5, "label": "Sensor flow warning"},
                ]
            elif name == "sd_warn":
                self.acq_active = True
                self.sd_ready = False
                self.sd_safe_to_remove = True
                self.sd_alarm = False
                self.sd_flags = 0x02
                self.queue_empty = False
                self.queue_high = True
                self.queue_full = False
                self.general_mask = 0x01
                self.alarms = [
                    {"isGeneral": True, "port": 0, "label": "SD card removed - safe to replace"},
                ]
            elif name == "dirty":
                self.acq_active = True
                self.sd_ready = True
                self.sd_alarm = False
                self.sd_safe_to_remove = False
                self.alarms = []
            elif name == "offline":
                self.offline = True
                self.link_state = 0

    def state_payload(self) -> dict:
        with self.lock:
            self.rx_frames += 1
            self.tx_frames += 1
            uptime_ms = int((time.monotonic() - self.started_at) * 1000) + 12345600
            active_ports = sum(1 for p in self.ports if p["active"])
            return {
                "acqActive": self.acq_active,
                "sdFlags": self.sd_flags,
                "sdReady": self.sd_ready,
                "sdSafeToRemove": self.sd_safe_to_remove,
                "sdAlarm": self.sd_alarm,
                "queueEmpty": self.queue_empty,
                "queueFull": self.queue_full,
                "queueHigh": self.queue_high,
                "activePorts": active_ports,
                "activeAlarms": len(self.alarms),
                "uptimeMs": uptime_ms,
                "generalMask": self.general_mask,
                "rxFrames": self.rx_frames,
                "txFrames": self.tx_frames,
                "errSum": self.err_sum,
                "linkState": self.link_state,
            }

    def alarms_payload(self) -> dict:
        with self.lock:
            return {
                "generalMask": self.general_mask,
                "activeCount": len(self.alarms),
                "packedCount": len(self.alarms),
                "items": copy.deepcopy(self.alarms),
            }

    def config_payload(self) -> dict:
        with self.lock:
            return {"totalPorts": len(self.ports), "ports": copy.deepcopy(self.ports)}

    def drivers_payload(self) -> dict:
        with self.lock:
            return {"count": len(self.drivers), "items": copy.deepcopy(self.drivers)}

    def wireless_payload(self) -> dict:
        with self.lock:
            return copy.deepcopy(self.wireless)

    def rtc_payload(self) -> dict:
        with self.lock:
            return copy.deepcopy(self.rtc)

    def port_comm_payload(self, idx: int) -> dict | None:
        with self.lock:
            if not (0 <= idx < len(self.ports)):
                return None
            p = self.ports[idx]
            return {
                "port": idx,
                "transportMode": p["transportMode"],
                **copy.deepcopy(p["comm"]),
            }


CUSTOM_CMD_MAX = 64
_HEX_DELIMS = set(" \t\r\n,:")
_HEX_DIGITS = set("0123456789abcdefABCDEF")


def _parse_hex_bytes(src: str, max_len: int) -> bytes:
    out = bytearray()
    n = len(src)
    i = 0
    while i < n:
        while i < n and src[i] in _HEX_DELIMS:
            i += 1
        if i >= n:
            break
        if src[i] == "0" and i + 1 < n and src[i + 1] in ("x", "X"):
            i += 2
            if i >= n or src[i] in _HEX_DELIMS:
                raise ValueError("bare 0x prefix")
        start = i
        while i < n and src[i] not in _HEX_DELIMS:
            if src[i] not in _HEX_DIGITS:
                raise ValueError(f"invalid hex char: {src[i]!r}")
            i += 1
        nibbles = i - start
        if nibbles == 0 or (nibbles & 1) != 0:
            raise ValueError("odd hex nibble count")
        for j in range(start, i, 2):
            if len(out) >= max_len:
                raise OverflowError("hex payload exceeds max length")
            out.append(int(src[j:j + 2], 16))
    return bytes(out)


def _mock_port_cmd_response(driver_id: int, tx_bytes: bytes, timeout_ms: int) -> tuple[str, str, int]:
    stripped = tx_bytes
    while stripped and stripped[0] >= 0x80:
        stripped = stripped[1:]
    stripped = stripped.rstrip(b"\r\n")
    cmd = stripped.decode("latin-1")
    upper = cmd.upper()
    if upper == "TIMEOUT":
        return ("TIMEOUT", "", timeout_ms)
    if upper == "ERR":
        return ("ERR", "ERR: invalid syntax", 12)
    low = cmd.lower()
    if 1 <= driver_id <= 4:
        if low == "gas":
            return ("OK", "no 12.4 no2 8.1 nox 20.5 ppb", 22)
        if low == "no":
            return ("OK", "no 12.4 ppb", 18)
        if low == "nox":
            return ("OK", "nox 20.5 ppb", 18)
        if low == "so2":
            return ("OK", "so2 5.3 ppb", 19)
        if low == "o3":
            return ("OK", "o3 34.2 ppb", 19)
        if low == "co":
            return ("OK", "co 0.412 ppm", 19)
        if low == "flags":
            return ("OK", "flags 00000000", 17)
        return ("OK", f"OK: {cmd}", 18)
    if driver_id == 5:
        if low in ("t api", "t o3", "t list"):
            return ("OK", "O3=36.8 PPB TEMP=29.4 C FLOW=650 CC/M", 24)
        return ("OK", "OK", 16)
    if driver_id == 6:
        return ("OK", "CONC=18.5 ug/m3 FLOW=16.7 L/m RH=42% STATUS=OK", 28)
    if driver_id == 7:
        return ("OK", "PM2.5=14.2 ug/m3 FLOW=16.67 STATUS=OK", 26)
    return ("OK", f"ECHO: {cmd}", 15)


STATE = MockState()


class PreviewHandler(BaseHTTPRequestHandler):
    def log_message(self, format: str, *args) -> None:
        return

    def _send_json(self, code: int, payload: dict) -> None:
        raw = json.dumps(payload).encode("utf-8")
        self.send_response(code)
        self.send_header("Content-Type", "application/json; charset=utf-8")
        self.send_header("Cache-Control", "no-store")
        self.send_header("Content-Length", str(len(raw)))
        self.end_headers()
        self.wfile.write(raw)

    def _read_json(self) -> dict:
        length = int(self.headers.get("Content-Length", "0") or "0")
        if length <= 0:
            return {}
        try:
            return json.loads(self.rfile.read(length).decode("utf-8"))
        except Exception:
            return {}

    def _check_offline(self) -> bool:
        if STATE.offline:
            self._send_json(HTTPStatus.SERVICE_UNAVAILABLE, {"error": "STM32 link offline (simulated)"})
            return True
        return False

    def do_GET(self) -> None:
        parsed = urlparse(self.path)
        path = parsed.path

        if path == "/":
            try:
                html = extract_index_html()
                if "</body>" in html:
                    html = html.replace("</body>", DEV_BAR_HTML + "\n</body>", 1)
                else:
                    html += DEV_BAR_HTML
                raw = html.encode("utf-8")
                self.send_response(HTTPStatus.OK)
                self.send_header("Content-Type", "text/html; charset=utf-8")
                self.send_header("Cache-Control", "no-store")
                self.send_header("Content-Length", str(len(raw)))
                self.end_headers()
                self.wfile.write(raw)
            except Exception as exc:
                self._send_json(HTTPStatus.INTERNAL_SERVER_ERROR, {"error": str(exc)})
            return

        if path == "/_mock/scenario":
            qs = parse_qs(parsed.query)
            if "name" in qs:
                STATE.apply_scenario(qs["name"][0])
            self._send_json(HTTPStatus.OK, {"ok": True, "scenario": STATE.scenario, "offline": STATE.offline})
            return

        if self._check_offline():
            return

        if path == "/api/state":
            self._send_json(HTTPStatus.OK, STATE.state_payload())
        elif path == "/api/alarms":
            self._send_json(HTTPStatus.OK, STATE.alarms_payload())
        elif path == "/api/config":
            self._send_json(HTTPStatus.OK, STATE.config_payload())
        elif path == "/api/drivers":
            self._send_json(HTTPStatus.OK, STATE.drivers_payload())
        elif path == "/api/wireless":
            self._send_json(HTTPStatus.OK, STATE.wireless_payload())
        elif path == "/api/rtc":
            self._send_json(HTTPStatus.OK, STATE.rtc_payload())
        elif path == "/api/port/comm":
            raw_port = parse_qs(parsed.query).get("port", [None])[0]
            try:
                idx = int(raw_port) if raw_port is not None else -1
            except (TypeError, ValueError):
                idx = -1
            payload = STATE.port_comm_payload(idx)
            if payload is None:
                self._send_json(HTTPStatus.BAD_REQUEST, {"error": "Invalid port index"})
                return
            self._send_json(HTTPStatus.OK, payload)
        else:
            self._send_json(HTTPStatus.NOT_FOUND, {"error": "Not found"})

    def do_POST(self) -> None:
        parsed = urlparse(self.path)
        path = parsed.path

        if path == "/_mock/scenario":
            qs = parse_qs(parsed.query)
            body = self._read_json()
            name = (qs.get("name", [None])[0] or body.get("name") or "run")
            STATE.apply_scenario(name)
            self._send_json(HTTPStatus.OK, {"ok": True, "scenario": STATE.scenario, "offline": STATE.offline})
            return

        if self._check_offline():
            return

        body = self._read_json()

        if path == "/api/acq":
            with STATE.lock:
                if "run" in body:
                    STATE.acq_active = bool(body["run"])
                elif "state" in body:
                    STATE.acq_active = bool(body["state"])
                else:
                    STATE.acq_active = not STATE.acq_active
                self._send_json(HTTPStatus.OK, {"ok": True, "acqActive": STATE.acq_active})
        elif path == "/api/port":
            idx = int(body.get("port", -1))
            with STATE.lock:
                if not (0 <= idx < len(STATE.ports)):
                    self._send_json(HTTPStatus.BAD_REQUEST, {"error": "Invalid port index"})
                    return
                p = STATE.ports[idx]
                p["active"] = bool(body.get("active", p["active"]))
                p["driverId"] = int(body.get("driverId", p["driverId"]))
                p["transportMode"] = int(body.get("transportMode", p["transportMode"]))
                p["nodeId"] = int(body.get("nodeId", p["nodeId"]))
                p["comm"]["nodeId"] = p["nodeId"]
                p["flags"] = int(body.get("flags", p["flags"]))
                self._send_json(
                    HTTPStatus.OK,
                    {"ok": True, "port": idx, "active": p["active"], "driverId": p["driverId"]},
                )
        elif path == "/api/port/comm":
            try:
                idx = int(body.get("port", -1))
            except (TypeError, ValueError):
                idx = -1
            with STATE.lock:
                if not (0 <= idx < len(STATE.ports)):
                    self._send_json(HTTPStatus.BAD_REQUEST, {"error": "Invalid port index"})
                    return
                p = STATE.ports[idx]
                comm = p["comm"]
                try:
                    comm["baud"] = int(body.get("baud", comm["baud"]))
                    comm["dataBits"] = int(body.get("dataBits", comm["dataBits"]))
                    comm["parity"] = str(body.get("parity", comm["parity"]))
                    comm["stopBits"] = int(body.get("stopBits", comm["stopBits"]))
                    comm["nodeId"] = int(body.get("nodeId", comm["nodeId"]))
                    comm["ip"] = str(body.get("ip", comm["ip"]))
                    comm["remotePort"] = int(body.get("remotePort", comm["remotePort"]))
                    comm["localPort"] = int(body.get("localPort", comm["localPort"]))
                    comm["ethMode"] = str(body.get("ethMode", comm["ethMode"]))
                except (TypeError, ValueError):
                    self._send_json(HTTPStatus.BAD_REQUEST, {"error": "Invalid port comm parameters"})
                    return
                p["nodeId"] = comm["nodeId"]
                self._send_json(HTTPStatus.OK, {"ok": True, "port": idx, "savedToRam": True})
        elif path == "/api/port/cmd":
            try:
                idx = int(body.get("port", -1))
            except (TypeError, ValueError):
                idx = -1
            if not (0 <= idx < len(STATE.ports)):
                self._send_json(HTTPStatus.BAD_REQUEST, {"error": "invalid port"})
                return

            raw_mode = body.get("mode", "ASCII")
            mode = str(raw_mode if raw_mode is not None else "ASCII").upper() or "ASCII"
            if mode not in ("ASCII", "HEX"):
                self._send_json(HTTPStatus.BAD_REQUEST, {"error": "invalid mode"})
                return

            raw_init_mode = body.get("initMode", "HEX")
            init_mode = str(raw_init_mode if raw_init_mode is not None else "HEX").upper() or "HEX"
            if init_mode not in ("ASCII", "HEX"):
                self._send_json(HTTPStatus.BAD_REQUEST, {"error": "invalid initMode"})
                return

            raw_init = body.get("initCmd", "")
            init_str = "" if raw_init is None else str(raw_init)
            raw_cmd = body.get("cmd", "")
            cmd_str = "" if raw_cmd is None else str(raw_cmd)

            suffix_map = {"CR": b"\r", "LF": b"\n", "CRLF": b"\r\n", "NONE": b""}
            if "lineEnding" in body and body.get("lineEnding") is not None:
                le = str(body.get("lineEnding")).upper()
                if le not in suffix_map:
                    self._send_json(HTTPStatus.BAD_REQUEST, {"error": "invalid lineEnding"})
                    return
                suffix = suffix_map[le]
            else:
                suffix = b"\r\n"

            try:
                if init_mode == "HEX":
                    init_bytes = _parse_hex_bytes(init_str, CUSTOM_CMD_MAX)
                else:
                    init_bytes = init_str.encode("utf-8")
                    if len(init_bytes) > CUSTOM_CMD_MAX:
                        raise OverflowError("tx payload exceeds 64 bytes")
            except OverflowError:
                self._send_json(HTTPStatus.BAD_REQUEST, {"error": "tx payload exceeds 64 bytes"})
                return
            except ValueError:
                self._send_json(HTTPStatus.BAD_REQUEST, {"error": "invalid initCmd hex"})
                return

            rem = CUSTOM_CMD_MAX - len(init_bytes)
            try:
                if mode == "HEX":
                    cmd_bytes = _parse_hex_bytes(cmd_str, rem)
                else:
                    cmd_bytes = cmd_str.encode("utf-8")
                    if len(cmd_bytes) > rem:
                        raise OverflowError("tx payload exceeds 64 bytes")
            except OverflowError:
                self._send_json(HTTPStatus.BAD_REQUEST, {"error": "tx payload exceeds 64 bytes"})
                return
            except ValueError:
                self._send_json(HTTPStatus.BAD_REQUEST, {"error": "invalid cmd hex"})
                return

            if len(init_bytes) + len(cmd_bytes) + len(suffix) > CUSTOM_CMD_MAX:
                self._send_json(HTTPStatus.BAD_REQUEST, {"error": "tx payload exceeds 64 bytes"})
                return

            tx_bytes = init_bytes + cmd_bytes + suffix
            if len(tx_bytes) == 0:
                self._send_json(HTTPStatus.BAD_REQUEST, {"error": "empty command payload"})
                return

            try:
                timeout_ms = int(body.get("timeoutMs", 500) or 500)
            except (TypeError, ValueError):
                timeout_ms = 500
            if timeout_ms <= 0:
                timeout_ms = 500
            timeout_ms = min(timeout_ms, 3000)

            with STATE.lock:
                p = STATE.ports[idx]
                driver_id = p["driverId"] if p["active"] else 0
            status, rx, elapsed_ms = _mock_port_cmd_response(driver_id, tx_bytes, timeout_ms)
            tx_hex = " ".join(f"{b:02X}" for b in tx_bytes)
            self._send_json(
                HTTPStatus.OK,
                {
                    "ok": True,
                    "status": status,
                    "rx": rx,
                    "txHex": tx_hex,
                    "txLen": len(tx_bytes),
                    "elapsedMs": elapsed_ms,
                    "savedToSd": False,
                },
            )
        elif path == "/api/wireless":
            with STATE.lock:
                w = STATE.wireless
                wifi_changed = False
                if "wifiEnabled" in body or "wifi" in body:
                    val = bool(body.get("wifiEnabled", body.get("wifi")))
                    wifi_changed = wifi_changed or (val != w["wifiEnabled"])
                    w["wifiEnabled"] = val
                    w["wifiUp"] = val
                if "bleEnabled" in body or "ble" in body:
                    val = bool(body.get("bleEnabled", body.get("ble")))
                    w["bleEnabled"] = val
                    w["bleUp"] = val
                if "wifiMode" in body or "mode" in body:
                    val = int(body.get("wifiMode", body.get("mode")))
                    wifi_changed = wifi_changed or (val != w["wifiMode"])
                    w["wifiMode"] = val
                if "ssid" in body:
                    val = str(body["ssid"])
                    wifi_changed = wifi_changed or (val != w["ssid"])
                    w["ssid"] = val
                if body.get("pass"):
                    wifi_changed = True
                    w["hasPass"] = True
                if "bleName" in body:
                    w["bleName"] = str(body["bleName"])
                w["desiredCfgSeq"] += 1
                w["appliedCfgSeq"] = w["desiredCfgSeq"]
                if body.get("save"):
                    STATE.saved_wireless = copy.deepcopy(w)
                if wifi_changed:
                    self._send_json(HTTPStatus.OK, {"ok": True, "deferred": True, "delayMs": 300})
                else:
                    self._send_json(HTTPStatus.OK, {"ok": True, "deferred": False, "desiredCfgSeq": w["desiredCfgSeq"]})
        elif path == "/api/rtc":
            with STATE.lock:
                STATE.rtc = {
                    "year": int(body.get("year", STATE.rtc["year"])),
                    "month": int(body.get("month", STATE.rtc["month"])),
                    "day": int(body.get("day", STATE.rtc["day"])),
                    "hours": int(body.get("hours", body.get("hour", STATE.rtc["hours"]))),
                    "minutes": int(body.get("minutes", body.get("minute", STATE.rtc["minutes"]))),
                    "seconds": int(body.get("seconds", body.get("second", STATE.rtc["seconds"]))),
                    "dayOfWeek": int(body.get("dayOfWeek", body.get("dow", STATE.rtc["dayOfWeek"]))),
                    "valid": True,
                }
                self._send_json(HTTPStatus.OK, {"ok": True, "valid": True})
        elif path == "/api/alarms/clear":
            with STATE.lock:
                STATE.alarms = []
                STATE.general_mask = 0
                STATE.sd_alarm = False
                STATE.sd_ready = True
                self._send_json(HTTPStatus.OK, {"ok": True})
        elif path == "/api/config/save":
            with STATE.lock:
                STATE.saved_ports = copy.deepcopy(STATE.ports)
                STATE.saved_wireless = copy.deepcopy(STATE.wireless)
                self._send_json(HTTPStatus.OK, {"ok": True})
        elif path == "/api/config/discard":
            with STATE.lock:
                STATE.ports = copy.deepcopy(STATE.saved_ports)
                STATE.wireless = copy.deepcopy(STATE.saved_wireless)
                self._send_json(HTTPStatus.OK, {"ok": True})
        elif path == "/api/config/reset":
            with STATE.lock:
                STATE.ports = default_ports()
                STATE.saved_ports = copy.deepcopy(STATE.ports)
                STATE.wireless = default_wireless()
                STATE.saved_wireless = copy.deepcopy(STATE.wireless)
                STATE.alarms = []
                STATE.general_mask = 0
                self._send_json(HTTPStatus.OK, {"ok": True, "deferred": True, "delayMs": 300})
        else:
            self._send_json(HTTPStatus.NOT_FOUND, {"error": "Not found"})


def main() -> int:
    parser = argparse.ArgumentParser(description="DATALOGGER Web UI local preview server")
    parser.add_argument("--host", default="127.0.0.1", help="Bind host (default: 127.0.0.1)")
    parser.add_argument("--port", type=int, default=8080, help="Bind port (default: 8080)")
    parser.add_argument("--dump-js", action="store_true", help="Print extracted inline JS and exit")
    args = parser.parse_args()

    if args.dump_js:
        html = extract_index_html()
        for m in SCRIPT_RE.finditer(html):
            print(m.group(1))
        return 0

    server = ThreadingHTTPServer((args.host, args.port), PreviewHandler)
    print(f"Serving DATALOGGER Web UI from {WEB_UI_PATH}")
    print(f"Open: http://{args.host}:{args.port}/")
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        print("\nStopped.")
    finally:
        server.server_close()
    return 0


if __name__ == "__main__":
    sys.exit(main())
