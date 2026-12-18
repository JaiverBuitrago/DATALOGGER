# API.py
#
# Simulador serial de analizadores API / Teledyne (familia M100 / M200 / M300 / M400).
#
# Reproduce el protocolo de terminal descrito en el manual:
#   - Comandos terminados en CR (0x0D) o LF (0x0A), opcionalmente con [id].
#   - Respuestas con el formato observado en "pruebas api":
#         T  274:20:39  0400  RANGE=500.0 PPB
#         ^  ^           ^     ^
#         |  |           |     +-- variable=valor unidad
#         |  |           +-------- ID del instrumento (4 digitos)
#         |  +-------------------- dia del anio : HH:MM
#         +----------------------- comando (T/W/D/V)
#
# IMPORTANTE:
#   - Usa el mismo puerto que Thermo.py (COM5). NO ejecutes ambos a la vez.
#   - Los perfiles O3_400A, O3_400E, SO2_100A y NH3_201A fueron tomados
#     literalmente de las capturas en la carpeta "pruebas api".
#   - Los perfiles CO_300EU, CO_300E, NO2_200E, NO2_200EU y H2S_101A no
#     tienen captura: se infieren del comportamiento de sus hermanos API.
#
# Uso:
#   python ZProbe/API.py                     # abre COM5 con SENSOR por defecto
#   python ZProbe/API.py --sensor SO2_100A   # cambia de analizador
#   python ZProbe/API.py --self-test         # prueba offline, sin puerto serial
#   python ZProbe/API.py --list              # lista los perfiles disponibles
#   python ZProbe/API.py --cmd "T 400 O3"    # ejecuta un comando offline
#
# Requiere: pip install pyserial

import argparse
import copy
import math
import random
import time
from datetime import datetime

try:
    import serial
except ImportError:  # permite --self-test sin pyserial instalado
    serial = None


# =====================================================
# CONFIGURACION
# =====================================================

# Perfil activo. Opciones (ver PROBES al final del archivo):
#   "O3_400A", "O3_400E", "SO2_100A", "NH3_201A",
#   "CO_300EU", "CO_300E", "NO2_200E", "NO2_200EU", "H2S_101A"
SENSOR = "O3_400A"

# Unico cable disponible: adaptador USB-RS232 en COM5.
SERIAL_PORT = "COM9"
BAUDRATE = 19200  # 8 data bits, sin paridad, 1 stop bit (8N1)

# "random" -> concentracion numerica variable.
# "xxxx"   -> el gas siempre responde XXXX (como en algunas capturas reales).
GAS_MODE = "random"

# Cada cuantos segundos se actualiza la concentracion simulada.
GAS_UPDATE_S = 1.0

# Semilla fija para tener lecturas reproducibles (None = aleatorio).
SEED = None


# =====================================================
# HELPERS DE PERFILES
# =====================================================

def _num(name, unit="", base=0.0, decimals=1, jitter=0.0, swing=0.0, period=180.0):
    """Variable de test numerica: base + ruido + ondulacion lenta."""
    return {
        "name": name,
        "kind": "value",
        "unit": unit,
        "base": float(base),
        "decimals": decimals,
        "jitter": float(jitter),
        "swing": float(swing),
        "period": float(period),
    }


def _unknown(name, unit=""):
    """Variable de test que el equipo reporta como XXXX (dato no valido)."""
    return {"name": name, "kind": "unknown", "unit": unit}


def _clock(name="TIME"):
    """Variable de test con la hora actual HH:MM:SS."""
    return {"name": name, "kind": "clock", "unit": ""}


def _io(name, value):
    """Senal de diagnostico (D) con valor fijo."""
    return {"name": name, "value": value}


def _var(name, value, rng=None, unit=None, dynamic=None):
    """Variable de setup (V). dynamic='time_hhmm' usa la hora actual."""
    return {"name": name, "value": value, "range": rng, "unit": unit, "dynamic": dynamic}


HELP_ROWS = [
    "TERMINAL MODE KEYS",
    "    CR      Execute command",
    "    LF      Execute command",
    "    ? [id]                              (Display this help screen)",
    "    LOGOFF [id]               (Terminate connection to instrument)",
    "    T [id] LIST [ALL|name|hexmask] [NAMES|HEX]     (Print test(s))",
    "    T [id] SET ALL|name|hexmask                  (Display test(s))",
    "    T [id] CLEAR ALL|name|hexmask                (Disable test(s))",
    "    W [id] LIST [ALL|name|hexmask]              (Print warning(s))",
    "    W [id] CLEAR ALL|name|hexmask               (Clear warning(s))",
    "    C [id] ZERO|LOWSPAN|SPAN [1|2]        (Enter calibration mode)",
    "    C [id] COMPUTE ZERO|SPAN            (Compute new slope/offset)",
    "    C [id] ASEQ number                (Execute automatic sequence)",
    "    C [id] ABORT                      (Abort calibration sequence)",
    "    D [id] LIST                            (Print all I/O signals)",
    "    D [id] LIST NAMES        (Print names of all diagnostic tests)",
    "    D [id] name[=value]                (Examine or set I/O signal)",
    "    D [id] ENTER name                    (Execute diagnostic test)",
    "    D [id] RESET [RAM|EEPROM]        (Reset instrument/RAM/EEPROM)",
    "    D [id] RECORDS [\"name\"]   (Print number of DAS records stored)",
    "    V [id] LIST                            (Print setup variables)",
    "    V [id] CONFIG                 (Print instrument configuration)",
    "    V [id] name[=value]                   (Modify setup variable)",
    "    V [id] MODE                    (Print current instrument mode)",
]


# =====================================================
# SIMULADOR
# =====================================================

class Analyzer:
    """Estado y protocolo de un analizador API simulado."""

    def __init__(self, probe, pid=None, require_id=False, warnings=None):
        self.probe = probe
        self.pid = probe["id"] if pid is None else pid
        self.require_id = require_id
        self.gas = probe["gas"]
        self.gas_value = float(probe["gas_base"])
        self.gas_min = float(probe.get("gas_min", 0.0))
        self.gas_max = float(probe.get("gas_max", probe["range"]))
        self._gas_last = time.monotonic()
        self.gas_signal = {
            "name": probe["gas"],
            "kind": "gas",
            "unit": probe["units"],
            "decimals": probe.get("gas_decimals", 1),
        }
        self.enabled = None          # None = todos los tests de LIST
        self.warnings = list(probe["warnings"]) if warnings is None else list(warnings)
        self.io_overrides = {}       # D name=value
        self.var_overrides = {}      # V name=value

    # ------------------------- estado -------------------------

    def _update_gas(self):
        now = time.monotonic()
        elapsed = now - self._gas_last
        if elapsed < GAS_UPDATE_S:
            return
        steps = min(int(elapsed / GAS_UPDATE_S), 20)
        for _ in range(steps):
            self.gas_value += random.gauss(0.0, self.probe["gas_step"])
        self.gas_value = min(max(self.gas_value, self.gas_min), self.gas_max)
        self._gas_last = now

    # ------------------------- formato -------------------------

    def _line(self, tag, body):
        now = datetime.now()
        day = now.timetuple().tm_yday
        stamp = self.probe["day_field"].format(day)
        stamp += ":{:02d}:{:02d}".format(now.hour, now.minute)
        return "{} {}  {:04d}  {}\r\n".format(tag, stamp, self.pid, body)

    def _render_test(self, sig):
        kind = sig["kind"]
        if kind == "clock":
            value = datetime.now().strftime("%H:%M:%S")
        elif kind == "unknown":
            value = "XXXX"
        elif kind == "gas":
            self._update_gas()
            if GAS_MODE == "xxxx":
                value = "XXXX"
            else:
                value = "{:.{}f}".format(self.gas_value, sig["decimals"])
        else:
            t = time.monotonic()
            v = sig["base"]
            if sig["jitter"]:
                v += random.gauss(0.0, sig["jitter"])
            if sig["swing"]:
                v += sig["swing"] * math.sin(2.0 * math.pi * t / sig["period"])
            value = "{:.{}f}".format(v, sig["decimals"])
        if sig["unit"]:
            return "{}={} {}".format(sig["name"], value, sig["unit"])
        return "{}={}".format(sig["name"], value)

    def _render_io(self, io):
        value = self.io_overrides.get(io["name"].upper(), io["value"])
        return "{}={}".format(io["name"], value)

    def _render_var(self, var):
        name = var["name"]
        value = self.var_overrides.get(name.upper())
        if value is None:
            value = var["value"]
            if var["dynamic"] == "time_hhmm":
                value = datetime.now().strftime("%H:%M")
        text = "{}={}".format(name, value)
        if var["range"]:
            text += " " + var["range"]
        if var["unit"]:
            text += " " + var["unit"]
        return text

    def _help(self):
        title = self.probe["help_title"]
        lines = ["-" * 70, "|" + title.center(68)[:68] + "|", "-" * 70]
        for row in HELP_ROWS:
            lines.append("| " + row.ljust(67)[:67] + "|")
        lines.append("-" * 70)
        return "\r\n".join(lines) + "\r\n"

    # ------------------------- comandos T/W -------------------------

    def _tests(self, subset=None):
        out = []
        for sig in self.probe["tests"]:
            if subset is not None and sig["name"].upper() not in subset:
                continue
            if self.enabled is not None and sig["name"].upper() not in self.enabled:
                continue
            out.append(self._line("T", self._render_test(sig)))
        return "".join(out)

    def _cmd_t(self, argtext, upper):
        tests = self.probe["tests"]
        if not upper or upper in ("LIST", "LIST ALL", "LIST NAMES", "LIST HEX"):
            return self._tests()

        if upper.startswith("SET"):
            target = upper[3:].strip()
            if target in ("", "ALL"):
                self.enabled = {s["name"].upper() for s in tests}
            else:
                self.enabled = (self.enabled or set()) | {target}
            return ""
        if upper.startswith("CLEAR"):
            target = upper[5:].strip()
            known = {s["name"].upper() for s in tests}
            if target in ("", "ALL"):
                self.enabled = set()
            else:
                self.enabled = (self.enabled if self.enabled is not None else known) - {target}
            return ""

        if upper in (self.gas.upper(), "CONC"):
            return self._line("T", self._render_test(self.gas_signal))
        for sig in tests:
            if sig["name"].upper() == upper:
                return self._line("T", self._render_test(sig))
        return ""

    def _cmd_w(self, upper):
        if not upper or upper in ("LIST", "LIST ALL", "NAMES", "HEX"):
            return "".join(self._line("W", w) for w in self.warnings)
        if upper.startswith("CLEAR"):
            target = upper[5:].strip()
            if target in ("", "ALL"):
                self.warnings = []
            else:
                self.warnings = [w for w in self.warnings if w.upper() != target]
            return ""
        for warning in self.warnings:
            if warning.upper() == upper:
                return self._line("W", warning)
        return ""

    # ------------------------- comandos D/V -------------------------

    def _records(self, upper):
        tail = upper[len("RECORDS"):].strip()
        if any(flag in tail.split() for flag in ("COMPACT", "VERBOSE", "HEX")):
            return ""  # el equipo real no devuelve registros en estas capturas
        records = self.probe["records"]
        if tail.startswith('"'):
            name = tail.strip('"').split('"')[0]
            for channel, count in records:
                if channel.upper() == name:
                    return self._line("D", '"{}" RECORDS={}'.format(channel, count))
            return ""
        return "".join(
            self._line("D", '"{}" RECORDS={}'.format(channel, count))
            for channel, count in records
        )

    def _cmd_d(self, argtext, upper):
        diag = self.probe["diag"]
        if not upper:
            upper = "LIST"
        if upper == "LIST":
            return "".join(self._line("D", self._render_io(io)) for io in diag)
        if upper == "LIST NAMES":
            return "".join(self._line("D", name) for name in self.probe["diag_names"])
        if upper.startswith("RECORDS"):
            return self._records(upper)
        if upper in ("EXIT", "CANCEL"):
            return ""
        if upper.startswith("ENTER "):
            return ""
        if upper.startswith("RESET"):
            self.io_overrides.clear()
            return ""
        if "=" in argtext:
            name, _, value = argtext.partition("=")
            self.io_overrides[name.strip().upper()] = value.strip()
            return ""
        for io in diag:
            if io["name"].upper() == upper:
                return self._line("D", self._render_io(io))
        return ""

    def _cmd_v(self, argtext, upper):
        var_list = self.probe["setup"]
        if not upper or upper == "LIST":
            return "".join(self._line("V", self._render_var(v)) for v in var_list)
        if upper == "CONFIG":
            return "".join(
                self._line("V", "CONFIG[{}]={}".format(index, text))
                for index, text in self.probe["config"]
            )
        if upper == "MODE":
            return self._line("V", "MODE=" + self.probe.get("mode", "SAMPLE"))
        if "=" in argtext:
            name, _, value = argtext.partition("=")
            self.var_overrides[name.strip().upper()] = value.strip()
            return ""
        for var in var_list:
            if var["name"].upper() == upper:
                return self._line("V", self._render_var(var))
        return ""

    # ------------------------- despacho -------------------------

    def handle(self, raw):
        """Procesa una linea de comando y devuelve la respuesta cruda."""
        cmd = raw.strip(" \t\r\n\x00")
        if not cmd:
            return ""

        tokens = cmd.split()
        head = tokens[0].upper()
        args = tokens[1:]

        # [id] opcional: si viene y no es el nuestro, el equipo no responde.
        if args and args[0].isdigit():
            addr = int(args[0])
            args = args[1:]
            if addr != self.pid:
                return ""
        elif self.require_id:
            return ""

        argtext = " ".join(args)
        upper = argtext.upper()

        if head == "?":
            return self._help()
        if head == "T":
            return self._cmd_t(argtext, upper)
        if head == "W":
            return self._cmd_w(upper)
        if head == "D":
            return self._cmd_d(argtext, upper)
        if head == "V":
            return self._cmd_v(argtext, upper)
        if head == "C":
            return ""  # calibraciones: el equipo real no responde por este puerto
        if head in ("X", "LOGOFF", "LOGON"):
            return ""  # seleccion de instrumento / conexion
        return ""


# =====================================================
# BANCO OPTICO UV (comun a M100A / M101A / M300E)
# =====================================================

def _uv_tests(range_ppb=500.0, flow=424.0):
    return [
        _num("RANGE", "PPB", range_ppb, 1),
        _num("STABIL", "PPB", 0.7, 1, jitter=0.2),
        _num("SAMP FL", "CC/M", flow, 0, jitter=6.0),
        _num("PMT", "MV", 101.8, 1, jitter=3.0),
        _num("UV LAMP", "MV", 4451.6, 1, jitter=12.0),
        _num("LAMP RATIO", "%", 127.2, 1, jitter=0.5),
        _num("STR. LGT", "PPB", 36.9, 1, jitter=1.5),
        _num("DRK PMT", "MV", 0.0, 1, jitter=0.2),
        _num("DRK LMP", "MV", 6.6, 1, jitter=0.4),
        _num("SLOPE", "", 1.122, 3),
        _num("OFFSET", "MV", 65.8, 1, jitter=1.0),
        _num("HVPS", "VOLTS", 619.0, 0),
        _num("RCELL TEMP", "C", 50.0, 1, jitter=0.1),
        _num("IZS TEMP", "C", 50.0, 1, jitter=0.1),
        _num("BOX TEMP", "C", 32.7, 1, jitter=0.2),
        _num("PMT TEMP", "C", 6.3, 1, jitter=0.1),
        _num("NORM PMT", "MV", 119.9, 1, jitter=4.0),
        _num("DCPS", "MV", 2526.0, 0, jitter=3.0),
        _num("PRES", "IN-HG-A", 18.5, 1, jitter=0.05),
        _num("TEST", "MV", 42.4, 1, jitter=0.6),
        _clock("TIME"),
    ]


def _uv_diag():
    return [
        _io("DISP_BROWNOUT", "OFF"),
        _io("EXT_ZERO_CAL", "OFF"),
        _io("LANG2_SELECT", "OFF"),
        _io("CAL_VALVE", "OFF"),
        _io("IZS_HEATER", "OFF"),
        _io("BROWNOUT_RESET", "OFF"),
        _io("ST_HIGH_RANGE", "OFF"),
        _io("ST_ZERO_CAL", "OFF"),
        _io("ST_TEMP_ALARM", "OFF"),
        _io("ST_SYSTEM_OK", "OFF"),
        _io("PMT_SIGNAL", "101.6 MV"),
        _io("BOX_TEMP", "2236.5 MV"),
        _io("PMT_TEMP", "4384.0 MV"),
        _io("DCPS_VOLTAGE", "2527.0 MV"),
        _io("SAMPLE_PRESSURE", "2942.6 MV"),
        _io("DAC_CHAN_0", "750.0 MV"),
        _io("DAC_CHAN_1", "746.4 MV"),
        _io("DAC_CHAN_2", "-2.7 MV"),
        _io("DAC_CHAN_3", "0.1 MV"),
        _io("UVLAMP_SIGNAL", "4453.6 MV"),
        _io("CONC_OUT_1", "746.7 MV"),
        _io("CONC_OUT_2", "749.0 MV"),
        _io("FAULT_LED", "OFF"),
        _io("PREAMP_RANGE_HI", "OFF"),
        _io("ST_POWER_OK", "ON"),
        _io("IZS_TEMP", "3579.3 MV"),
        _io("SAMPLE_FLOW", "3905.9 MV"),
        _io("SAMPLE_LED", "ON"),
        _io("MANUAL_MODE", "OFF"),
        _io("ST_SHUT_ALARM", "OFF"),
        _io("HVPS_VOLTAGE", "618.7 MV"),
        _io("SPAN_VALVE", "OFF"),
        _io("DARK_SHUTTER", "OFF"),
        _io("ELEC_TEST", "OFF"),
        _io("ST_DIAG_MODE", "OFF"),
        _io("CAL_LED", "OFF"),
        _io("ST_SPAN_CAL", "OFF"),
        _io("ST_HVPS_ALARM", "OFF"),
        _io("ST_LAMP_ALARM", "OFF"),
        _io("ST_FLOW_ALARM", "OFF"),
        _io("RCELL_TEMP", "3580.1 MV"),
        _io("TEST_OUTPUT", "42.3 MV"),
        _io("EXT_SPAN_CAL", "OFF"),
        _io("OPTIC_TEST", "OFF"),
    ]


def _uv_setup():
    return [
        _var("DAS_HOLD_OFF", "15.0", "(0.5 to 20.0)", "Minutes"),
        _var("TPC_ENABLE", "ON", "(OFF or ON)"),
        _var("RCELL_SET", "50.0 45.0 55.0", "(30.0 to 70.0)", "DegC"),
        _var("IZS_SET", "50.0 45.0 55.0", "(30.0 to 70.0)", "DegC"),
        _var("RS232_MODE", "3", "(0 to 65535)", "BitFlag"),
        _var("DYN_ZERO", "OFF", "(OFF or ON)"),
        _var("MODEM_INIT", '"AT Y0 &D0 &H0 &I0 S0=2 &B0 &N6 &M0 E0 Q1 &W0"'),
        _var("CLOCK_ADJ", "0", "(-60 to 60)", "Sec/Day"),
        _var("CURR_TIME", None, "(00:00 to 23:59)", dynamic="time_hhmm"),
        _var("CURR_DATE", "01/01/2000", "(01/01/1970 to 12/31/2105)"),
    ]


# =====================================================
# PERFILES CAPTURADOS
# =====================================================

O3_400A = {
    "label": "API O3 400A (M400A, banco UV, sin Ethernet)",
    "id": 400,
    "gas": "O3",
    "units": "PPB",
    "range": 500.0,
    "gas_base": 45.0,
    "gas_step": 0.8,
    "gas_decimals": 1,
    "day_field": "{:4d}",
    "help_title": "Model M400A, Software Revision C.7, Help Screen",
    "config": [
        (0, "Model M400A O3 Analyzer"),
        (1, "Serial Number M400A-781"),
        (2, "Software Revision C.7"),
        (3, "Library Revision 3.0"),
        (4, "Rear Panel V1.02A"),
        (5, "SBC40 CPU, AMX86 V03.05"),
    ],
    "tests": [
        _num("RANGE", "PPB", 500.0, 1),
        _num("STABIL", "PPB", 0.4, 1, jitter=0.15),
        _num("O3 MEAS", "MV", 2100.0, 1, jitter=40.0, swing=950.0, period=90.0),
        _num("O3 REF", "MV", 2100.0, 1, jitter=40.0, swing=980.0, period=90.0),
        _num("VAC", "IN-HG-A", 10.8, 1, jitter=0.05),
        _num("PRES", "IN-HG-A", 26.4, 1, jitter=0.05),
        _num("SAMP FL", "CC/M", 836.0, 0, jitter=5.0),
        _num("SAMPLE TEMP", "C", 26.4, 1, jitter=0.1),
        _num("PHOTO LAMP", "C", 34.0, 1, jitter=0.4, swing=2.0, period=240.0),
        _num("BOX TEMP", "C", 27.0, 1, jitter=0.2),
        _num("DCPS", "MV", 2527.0, 0, jitter=3.0),
        _num("SLOPE", "", 1.012, 3),
        _num("OFFSET", "PPB", 0.3, 1, jitter=0.05),
        _num("TEST", "MV", 5060.0, 1, jitter=5.0),
        _clock("TIME"),
    ],
    "warnings": ["SYSTEM RESET", "RAM INITIALIZED"],
    "diag_names": ["SIG"],
    "diag": [
        _io("MANUAL_MODE", "ON"),
        _io("SPAN_VALVE", "OFF"),
        _io("CAL_VALVE", "OFF"),
        _io("PHOTO_REF_VALVE", "OFF"),
        _io("PHOTO_LAMP_HTR", "ON"),
        _io("O3_GEN_HTR", "OFF"),
        _io("LAMP_POWER", "ON"),
        _io("O3_PUMP", "ON"),
        _io("ORIFICE_HEATER", "OFF"),
        _io("PHOTO_DET", "2417.6 MV"),
        _io("O3_GEN_DET", "142.6 MV"),
        _io("SAMPLE_PRESSURE", "4095.1 MV"),
        _io("VACUUM_PRESSURE", "1834.7 MV"),
        _io("DCPS_VOLTAGE", "2530.0 MV"),
        _io("DAC_CHAN_0", "0.0 MV"),
        _io("DAC_CHAN_1", "0.0 MV"),
        _io("DAC_CHAN_2", "1.3 MV"),
        _io("DAC_CHAN_3", "3764.8 MV"),
        _io("REF_TEMP_0", "670.0 MV"),
        _io("BOX_TEMP", "1742.8 MV"),
        _io("ORIFICE_TEMP", "1.1 MV"),
        _io("O3_GEN_TEMP", "1.2 MV"),
        _io("SAMPLE_TEMP", "1727.5 MV"),
        _io("PHOTO_LAMP_TEMP", "2007.4 MV"),
        _io("REF_TEMP_70", "3633.5 MV"),
        _io("CONC_OUT_1", "0.0 MV"),
        _io("CONC_OUT_2", "0.0 MV"),
        _io("O3_GEN_DRIVE", "0.0 MV"),
        _io("TEST_OUTPUT", "5050.5 MV"),
        _io("EXT_ZERO_CAL", "OFF"),
        _io("EXT_SPAN_CAL", "OFF"),
        _io("CONTROL_IN_1", "OFF"),
        _io("CONTROL_IN_2", "OFF"),
        _io("CONTROL_IN_3", "OFF"),
        _io("ST_SYSTEM_OK", "OFF"),
        _io("ST_HIGH_RANGE", "OFF"),
        _io("ST_LAMP_ALARM", "OFF"),
        _io("ST_FLOW_ALARM", "OFF"),
        _io("ST_TEMP_ALARM", "OFF"),
        _io("ST_ZERO_CAL", "OFF"),
        _io("ST_SPAN_CAL", "OFF"),
        _io("ST_LOW_SPAN_CAL", "OFF"),
        _io("ST_PRESS_ALARM", "OFF"),
        _io("ST_POWER_OK", "ON"),
        _io("STATUS_OUT_1", "OFF"),
        _io("FAULT_LED", "ON"),
        _io("CAL_LED", "OFF"),
    ],
    "setup": [
        _var("DAS_HOLD_OFF", "15.0", "(0.5 to 20.0)", "Minutes"),
        _var("PHOTO_LAMP", "52.0 51.0 61.0", "(0.0 to 100.0)", "DegC"),
        _var("O3_GEN_LAMP", "48.0 43.0 53.0", "(0.0 to 100.0)", "DegC"),
        _var("O3_GEN_LOW1", "100.0", "(0.0 to 1500.0)", "PPB"),
        _var("O3_GEN_LOW2", "100.0", "(0.0 to 1500.0)", "PPB"),
        _var("ORIFICE_SET", "48.0 43.0 53.0", "(0.0 to 100.0)", "DegC"),
        _var("SAMP_FLOW_SET", "800 200 1000", "(100 to 1000)", "cc/m"),
        _var("RS232_MODE", "11", "(0 to 65535)", "BitFlag"),
        _var("CLOCK_ADJ", "14", "(-60 to 60)", "Sec/Day"),
        _var("CURR_TIME", None, "(00:00 to 23:59)", dynamic="time_hhmm"),
        _var("CURR_DATE", "10/01/2025", "(01/01/1970 to 12/31/2105)"),
    ],
    "records": [("NONE", 0), ("CONC", 0), ("PNUMTC", 0), ("O3GEN", 0), ("O3REF", 0), ("CALDAT", 0)],
}

O3_400E = {
    "label": "Teledyne O3 400E (M400E, banco UV, con Ethernet)",
    "id": 400,
    "gas": "O3",
    "units": "PPB",
    "range": 500.0,
    "gas_base": 30.0,
    "gas_step": 0.7,
    "gas_decimals": 1,
    # En las capturas del 400E el dia sale " 001" (ancho 4, relleno con ceros a 3).
    "day_field": " {:03d}",
    "help_title": "Model M400E, Software Revision D.4, Help Screen",
    "config": [
        (0, "M400E O3 Analyzer"),
        (1, "Part Number 0451400"),
        (3, "Software Revision D.4"),
        (4, "Library Revision 5.5"),
        (6, "Factory Cfg. Saved 18-JUN-07"),
    ],
    "tests": [
        _num("RANGE", "PPB", 500.0, 1),
        _num("STABIL", "PPB", 0.4, 1, jitter=0.15),
        _num("O3 REF", "MV", 190.0, 1, jitter=6.0),
        _num("O3 DRIVE", "MV", 1880.0, 1, jitter=45.0),
        _num("SAMP FL", "CC/M", 827.0, 0, jitter=4.0),
        _num("PHOTO LAMP", "C", 23.3, 1, jitter=0.2),
        _num("SAMPLE TEMP", "C", 23.6, 1, jitter=0.1),
        _num("BOX TEMP", "C", 25.0, 1, jitter=0.2),
        _num("SLOPE", "", 0.996, 3),
        _num("OFFSET", "PPB", -15.6, 1, jitter=0.2),
        _num("TEST", "MV", 27.2, 1, jitter=0.5),
        _num("O3 GEN", "MV", -50.9, 1, jitter=1.5),
        _num("O3 GEN TMP", "C", 27.6, 1, jitter=0.2),
        _clock("TIME"),
    ],
    "warnings": ["SYSTEM RESET"],
    "diag_names": ["SIG", "O3GEN"],
    "diag": [
        _io("EXT_ZERO_CAL", "OFF"),
        _io("EXT_LOW_SPAN_CAL", "OFF"),
        _io("MAINT_MODE", "OFF"),
        _io("SAMPLE_LED", "OFF"),
        _io("AUDIBLE_BEEPER", "OFF"),
        _io("ST_CONC_VALID", "OFF"),
        _io("ST_SPAN_CAL", "OFF"),
        _io("ST_FLOW_ALARM", "OFF"),
        _io("ST_DIAG_MODE", "OFF"),
        _io("ST_LAMP_ALARM", "OFF"),
        _io("RELAY_WATCHDOG", "ON"),
        _io("PHOTO_REF_VALVE", "OFF"),
        _io("PHOTO_LAMP_HEATER", "ON"),
        _io("PHOTO_DET", "305.8 MV"),
        _io("SAMPLE_PRESSURE", "3799.2 MV"),
        _io("TEST_INPUT_7", "-0.0 MV"),
        _io("REF_4096_MV", "4067.7 MV"),
        _io("O3_GEN_TEMP", "1259.1 MV"),
        _io("DAC_CHAN_2", "2.8 MV"),
        _io("CONC_OUT_1", "-67.0 MV"),
        _io("O3_GEN_DRIVE", "2017.6 MV"),
        _io("LANG2_SELECT", "ON"),
        _io("ST_ZERO_CAL", "OFF"),
        _io("O3_SCRUB_HEATER", "OFF"),
        _io("O3_GEN_REF_DET", "-50.9 MV"),
        _io("TEST_INPUT_8", "-35.8 MV"),
        _io("REF_GND", "-0.0 MV"),
        _io("BOX_TEMP", "1217.5 MV"),
        _io("TEMP_INPUT_7", "-0.1 MV"),
        _io("DAC_CHAN_1", "-50.9 MV"),
        _io("DAC_CHAN_3", "3.9 MV"),
        _io("DAC_CHAN_4", "650.3 MV"),
        _io("CONC_OUT_2", "0.0 MV"),
        _io("CAL_LED", "OFF"),
        _io("ST_LOW_SPAN_CAL", "OFF"),
        _io("O3_SCRUB_TEMP", "-0.0 MV"),
        _io("SAMPLE_TEMP", "1183.5 MV"),
        _io("TEMP_INPUT_6", "-0.1 MV"),
        _io("PHOTO_LAMP_DRIVE", "4500.0 MV"),
        _io("ST_SYSTEM_OK", "OFF"),
        _io("ST_TEMP_ALARM", "OFF"),
        _io("ST_PRESS_ALARM", "OFF"),
        _io("ST_SYSTEM_OK2", "OFF"),
        _io("SPAN_VALVE", "OFF"),
        _io("O3_GEN_HEATER", "ON"),
        _io("SAMPLE_FLOW", "4383.8 MV"),
    ],
    "setup": [
        _var("DAS_HOLD_OFF", "15.0", "(0.5 to 20.0)", "Minutes"),
        _var("CONC_PRECISION", "AUTO", "(AUTO,0,1,2,3,4)"),
        _var("O3_GEN_LAMP", "48.0 43.0 53.0", "(0.0 to 100.0)", "DegC"),
        _var("O3_GEN_LOW2", "100.0", "(0.0 to 1500.0)", "PPB"),
        _var("O3_SCRUB_SET", "110.0 100.0 120.0", "(0.0 to 200.0)", "DegC"),
        _var("SAMP_FLOW_SET", "800 200 1000", "(100 to 1000)", "cc/m"),
        _var("CLOCK_ADJ", "0", "(-60 to 60)", "Sec/Day"),
        _var("CURR_TIME", None, "(00:00 to 23:59)", dynamic="time_hhmm"),
        _var("CURR_DATE", "01/01/2000", "(01/01/1970 to 12/31/2105)"),
    ],
    "records": [("CONC", 800), ("O3REF", 334), ("PNUMTC", 334), ("CALDAT", 79)],
}


SO2_100A = {
    "label": "API SO2 100A (M100A, banco UV, sin Ethernet)",
    "id": 100,
    "gas": "SO2",
    "units": "PPB",
    "range": 500.0,
    "gas_base": 37.5,
    "gas_step": 0.5,
    "gas_decimals": 1,
    "day_field": "{:4d}",
    "help_title": "Model M100A, Software Revision D.9, Help Screen",
    "config": [
        (0, "Model M100A SO2 Analyzer"),
        (1, "Serial Number M100A-169600"),
        (2, "Software Revision D.9"),
        (3, "Library Revision 2.5"),
        (4, "SBC40 CPU, AMX86 V03.05"),
    ],
    "tests": _uv_tests(500.0, 424.0),
    "warnings": ["SYSTEM RESET", "RAM INITIALIZED"],
    "diag_names": ["SIG", "OTEST", "ETEST"],
    "diag": _uv_diag(),
    "setup": _uv_setup(),
    "records": [("NONE", 0), ("CONC", 0), ("PNUMTC", 0), ("CALDAT", 0)],
}

NH3_201A = {
    "label": "API NH3 201A (M201A, convertidor de molibdeno)",
    "id": 201,
    "gas": "NH3",
    "units": "PPB",
    "range": 2500.0,
    "gas_base": 8.0,
    "gas_step": 0.25,
    "gas_decimals": 1,
    "day_field": "{:4d}",
    "help_title": "M201A NH3 Analyzer, Software Revision H.9, Help Screen",
    "config": [
        (0, "M201A NH3 Analyzer"),
        (1, "Serial Number M201A-000000"),
        (3, "Library Revision 3.3"),
        (4, "SBC40 CPU, AMX86 V03.05"),
    ],
    "tests": [
        _num("RANGE", "PPB", 2500.0, 1),
        _num("TNX STB", "PPB", 30.0, 1, jitter=8.0),
        _num("SAMP FLW", "CC/M", 550.0, 0, jitter=6.0),
        _num("PMT", "MV", -8.3, 1, jitter=0.8),
        _num("NORM PMT", "MV", 41.1, 1, jitter=4.0),
        _unknown("AZERO", "MV"),
        _num("DCPS", "MV", 2574.0, 0, jitter=3.0),
        _num("RCELL TEMP", "C", 50.1, 1, jitter=0.1),
        _num("BOX TEMP", "C", 31.9, 1, jitter=0.2),
        _num("PMT TEMP", "C", 6.9, 1, jitter=0.1),
        _num("MOLY TEMP", "C", 167.0, 1, jitter=1.5),
        _num("SAMP", "IN-HG-A", 26.2, 1, jitter=0.05),
        _num("TNX OFFS", "MV", 1.3, 1, jitter=0.1),
        _num("TN OFFS", "MV", 0.8, 1, jitter=0.1),
        _num("OZONE FL", "CC/M", 0.0, 0),
        _num("TNX SLOPE", "", 1.196, 3),
        _clock("TIME"),
    ],
    "warnings": ["SYSTEM RESET", "OZONE GEN OFF"],
    "diag_names": ["SIG", "OT"],
    "diag": [
        _io("DISP_BROWNOUT", "OFF"),
        _io("EXT_ZERO_CAL", "OFF"),
        _io("LANG2_SELECT", "OFF"),
        _io("MAINT_MODE", "OFF"),
        _io("FAULT_LED", "ON"),
        _io("ZERO_VALVE", "OFF"),
        _io("NOX_VALVE", "ON"),
        _io("CAL_VALVE", "OFF"),
        _io("ELEC_TEST", "OFF"),
        _io("OPTIC_TEST", "OFF"),
        _io("CONV_HEATER", "ON"),
        _io("BROWNOUT_RESET", "OFF"),
        _io("ST_RCELL_PRESS", "OFF"),
        _io("ST_DIAG_MODE", "OFF"),
        _io("ST_FLOW_ALARM", "OFF"),
        _io("ST_SYSTEM_OK", "OFF"),
        _io("ST_POWER_OK", "ON"),
        _io("PREAMP_RANGE_HI", "ON"),
        _io("PMT_SIGNAL", "-9.3 MV"),
        _io("IZS_TEMP", "-253.5 MV"),
        _io("PMT_TEMP", "4330.4 MV"),
        _io("RCELL_PRESSURE", "3843.8 MV"),
        _io("SAMPLE_PRESSURE", "3845.3 MV"),
        _io("DCPS_VOLTAGE", "2567.8 MV"),
        _io("HVPS_VOLTAGE", "755.1 MV"),
        _io("CONV_TEMP", "1599.9 MV"),
        _io("DAC_CHAN_0", "-5000.0 MV"),
        _io("DAC_CHAN_1", "483.5 MV"),
        _io("DAC_CHAN_2", "9.9 MV"),
        _io("DAC_CHAN_3", "0.0 MV"),
        _io("NOX_CONC", "9.9 MV"),
        _io("NO2_CONC", "13.8 MV"),
        _io("NO_CONC", "438.0 MV"),
        _io("O3GEN_STATUS", "OFF"),
        _io("SAMPLE_LED", "OFF"),
        _io("CAL_LED", "OFF"),
    ],
    "setup": [
        _var("DAS_HOLD_OFF", "15.0", "(0.5 to 20.0)", "Minutes"),
        _var("TPC_ENABLE", "ON", "(OFF or ON)"),
        _var("SFLOW_SET", "550 350 600", "(0 to 1000)", "cc/m"),
        _var("OFLOW_SET", "80 50 150", "(0 to 500)", "cc/m"),
        _var("IZS_SET", "60.0 45.0 65.0", "(30.0 to 70.0)", "DegC"),
        _var("RS232_MODE", "3", "(0 to 65535)", "BitFlag"),
        _var("CLOCK_ADJ", "1", "(-60 to 60)", "Sec/Day"),
        _var("CURR_TIME", None, "(00:00 to 23:59)", dynamic="time_hhmm"),
        _var("CURR_DATE", "07/15/2026", "(01/01/1970 to 12/31/2105)"),
    ],
    "records": [("CONC", 800), ("PNUMTC", 360), ("CALDAT", 97)],
}


# =====================================================
# PERFILES INFERIDOS (sin captura en "pruebas api")
# =====================================================

_CO_DIAG = copy.deepcopy(_uv_diag())
_NO2_DIAG = copy.deepcopy(_uv_diag()) + [
    _io("CONV_TEMP", "1792.0 MV"),
    _io("CONV_HEATER", "ON"),
    _io("MOLY_TEMP", "2790.0 MV"),
]

CO_300EU = {
    "label": "Teledyne CO 300EU (M300EU) [perfil inferido]",
    "id": 300,
    "gas": "CO",
    "units": "PPB",
    "range": 500.0,
    "gas_base": 120.0,
    "gas_step": 0.9,
    "gas_decimals": 1,
    "day_field": "{:4d}",
    "help_title": "Model M300EU, Software Revision H.9, Help Screen",
    "config": [
        (0, "M300EU CO Analyzer"),
        (1, "Serial Number M300EU-000000"),
        (2, "Software Revision H.9"),
        (3, "Library Revision 3.3"),
        (4, "SBC40 CPU, AMX86 V03.05"),
    ],
    "tests": _uv_tests(500.0, 600.0),
    "warnings": ["SYSTEM RESET"],
    "diag_names": ["SIG", "OTEST", "ETEST"],
    "diag": _CO_DIAG,
    "setup": _uv_setup(),
    "records": [("NONE", 0), ("CONC", 800), ("PNUMTC", 360), ("CALDAT", 97)],
}

CO_300E = {
    "label": "Teledyne CO 300E (M300E) [perfil inferido]",
    "id": 300,
    "gas": "CO",
    "units": "PPB",
    "range": 500.0,
    "gas_base": 120.0,
    "gas_step": 0.9,
    "gas_decimals": 1,
    "day_field": "{:4d}",
    "help_title": "Model M300E, Software Revision F.5, Help Screen",
    "config": [
        (0, "M300E CO Analyzer"),
        (1, "Part Number 0450300"),
        (3, "Software Revision F.5"),
        (4, "Library Revision 5.5"),
        (6, "Factory Cfg. Saved 18-JUN-07"),
    ],
    "tests": _uv_tests(500.0, 600.0),
    "warnings": ["SYSTEM RESET"],
    "diag_names": ["SIG", "OTEST", "ETEST"],
    "diag": copy.deepcopy(_CO_DIAG),
    "setup": _uv_setup(),
    "records": [("CONC", 800), ("PNUMTC", 334), ("CALDAT", 79)],
}

NO2_200E = {
    "label": "Teledyne NO2 200E (M200E) [perfil inferido]",
    "id": 200,
    "gas": "NO2",
    "units": "PPB",
    "range": 500.0,
    "gas_base": 25.0,
    "gas_step": 0.5,
    "gas_decimals": 1,
    "day_field": "{:4d}",
    "help_title": "Model M200E, Software Revision A.6, Help Screen",
    "config": [
        (0, "M200E NO2 Analyzer"),
        (1, "Part Number 0450200"),
        (3, "Software Revision A.6"),
        (4, "Library Revision 5.5"),
        (6, "Factory Cfg. Saved 18-JUN-07"),
    ],
    "tests": [
        _num("RANGE", "PPB", 500.0, 1),
        _num("STABIL", "PPB", 0.5, 1, jitter=0.2),
        _num("SAMP FL", "CC/M", 650.0, 0, jitter=5.0),
        _num("PMT", "MV", 120.0, 1, jitter=3.0),
        _num("UV LAMP", "MV", 4450.0, 1, jitter=12.0),
        _num("LAMP RATIO", "%", 127.0, 1, jitter=0.5),
        _num("STR. LGT", "PPB", 20.0, 1, jitter=1.0),
        _num("DRK PMT", "MV", 0.0, 1, jitter=0.2),
        _num("SLOPE", "", 1.050, 3),
        _num("OFFSET", "MV", 30.0, 1, jitter=0.8),
        _num("HVPS", "VOLTS", 619.0, 0),
        _num("RCELL TEMP", "C", 50.0, 1, jitter=0.1),
        _num("IZS TEMP", "C", 50.0, 1, jitter=0.1),
        _num("CONV TEMP", "C", 315.0, 1, jitter=1.0),
        _num("BOX TEMP", "C", 32.0, 1, jitter=0.2),
        _num("PMT TEMP", "C", 6.5, 1, jitter=0.1),
        _num("NORM PMT", "MV", 120.0, 1, jitter=4.0),
        _num("DCPS", "MV", 2526.0, 0, jitter=3.0),
        _num("PRES", "IN-HG-A", 26.0, 1, jitter=0.05),
        _num("TEST", "MV", 45.0, 1, jitter=0.6),
        _clock("TIME"),
    ],
    "warnings": ["SYSTEM RESET", "RAM INITIALIZED"],
    "diag_names": ["SIG", "OTEST", "ETEST"],
    "diag": copy.deepcopy(_NO2_DIAG),
    "setup": _uv_setup(),
    "records": [("CONC", 800), ("PNUMTC", 334), ("CALDAT", 79)],
}

NO2_200EU = {
    "label": "Teledyne NO2 200EU (M200EU) [perfil inferido]",
    "id": 200,
    "gas": "NO2",
    "units": "PPB",
    "range": 500.0,
    "gas_base": 25.0,
    "gas_step": 0.5,
    "gas_decimals": 1,
    "day_field": "{:4d}",
    "help_title": "Model M200EU, Software Revision H.9, Help Screen",
    "config": [
        (0, "M200EU NO2 Analyzer"),
        (1, "Serial Number M200EU-000000"),
        (2, "Software Revision H.9"),
        (3, "Library Revision 3.3"),
        (4, "SBC40 CPU, AMX86 V03.05"),
    ],
    "tests": copy.deepcopy(NO2_200E["tests"]),
    "warnings": ["SYSTEM RESET"],
    "diag_names": ["SIG", "OTEST", "ETEST"],
    "diag": copy.deepcopy(_NO2_DIAG),
    "setup": _uv_setup(),
    "records": [("CONC", 800), ("PNUMTC", 360), ("CALDAT", 97)],
}

H2S_101A = {
    "label": "API H2S 101A (M101A) [perfil inferido]",
    "id": 101,
    "gas": "H2S",
    "units": "PPB",
    "range": 500.0,
    "gas_base": 15.0,
    "gas_step": 0.4,
    "gas_decimals": 1,
    "day_field": "{:4d}",
    "help_title": "Model M101A, Software Revision D.9, Help Screen",
    "config": [
        (0, "Model M101A H2S Analyzer"),
        (1, "Serial Number M101A-000000"),
        (2, "Software Revision D.9"),
        (3, "Library Revision 2.5"),
        (4, "SBC40 CPU, AMX86 V03.05"),
    ],
    "tests": _uv_tests(500.0, 550.0),
    "warnings": ["SYSTEM RESET", "RAM INITIALIZED"],
    "diag_names": ["SIG", "OTEST", "ETEST"],
    "diag": _uv_diag(),
    "setup": _uv_setup(),
    "records": [("NONE", 0), ("CONC", 800), ("PNUMTC", 360), ("CALDAT", 97)],
}


PROBES = {
    "O3_400A": O3_400A,
    "O3_400E": O3_400E,
    "SO2_100A": SO2_100A,
    "NH3_201A": NH3_201A,
    "CO_300EU": CO_300EU,
    "CO_300E": CO_300E,
    "NO2_200E": NO2_200E,
    "NO2_200EU": NO2_200EU,
    "H2S_101A": H2S_101A,
}


# =====================================================
# SALIDA / MODO OFFLINE
# =====================================================

def _print_response(response):
    if not response:
        print("DEV  | <sin respuesta>")
        return
    for line in response.rstrip("\r\n").split("\r\n"):
        print("DEV  | " + line)


def _offline_command(analyzer, command):
    print("HOST > " + command)
    _print_response(analyzer.handle(command))


def self_test(probe_name, pid=None, require_id=False, warnings=None):
    probe = PROBES[probe_name]
    analyzer = Analyzer(probe, pid=pid, require_id=require_id, warnings=warnings)
    pid = analyzer.pid
    wrong_id = 999 if pid != 999 else 998
    print("Sensor: {}  (id {}, gas {}, multi_drop={})".format(
        probe["label"], pid, probe["gas"], require_id))
    print("-" * 60)
    commands = [
        "T {} {}".format(pid, probe["gas"]),
        "T {} LIST".format(pid),
        "W {} LIST".format(pid),
        "D {} LIST NAMES".format(pid),
        "D {} LIST".format(pid),
        "V {} LIST".format(pid),
        "V {} CONFIG".format(pid),
        "D {} RECORDS".format(pid),
        "V {} MODE".format(pid),
        "? {}".format(pid),
        "T {} {}".format(wrong_id, probe["gas"]),   # id equivocado: debe callar
        "ZZZ",                                      # comando invalido: debe callar
        "\xAAno",                                   # trama Thermo ajena: debe callar
    ]
    if require_id:
        commands.append("T {}".format(probe["gas"]))  # sin [id] en multi-drop: debe callar
    for command in commands:
        _offline_command(analyzer, command)
    return 0


# =====================================================
# SIMULADOR SERIAL
# =====================================================

def _read_command(buffer):
    """Devuelve (linea, buffer_restante) o (None, buffer)."""
    indexes = [i for i in (buffer.find(b"\r"), buffer.find(b"\n")) if i >= 0]
    if not indexes:
        return None, buffer
    index = min(indexes)
    return buffer[:index], buffer[index + 1:]


def run_serial(probe_name, port, baud, pid=None, require_id=False, warnings=None):
    if serial is None:
        print("ERROR: falta pyserial. Instala con:  pip install pyserial")
        return 1

    probe = PROBES[probe_name]
    analyzer = Analyzer(probe, pid=pid, require_id=require_id, warnings=warnings)

    try:
        ser = serial.Serial(
            port=port,
            baudrate=baud,
            bytesize=serial.EIGHTBITS,
            parity=serial.PARITY_NONE,
            stopbits=serial.STOPBITS_ONE,
            timeout=0.05,
        )
    except PermissionError:
        print("ERROR: {} esta ocupado. Cierra Thermo.py u otro monitor serial.".format(port))
        return 1
    except (serial.SerialException, OSError) as error:
        print("ERROR abriendo {}: {}".format(port, error))
        print("Revisa que el adaptador USB-RS232 este conectado y libre.")
        return 1

    print("===================================")
    print("        API ANALYZER SIMULATOR")
    print("===================================")
    print("Sensor   : " + probe["label"])
    print("Model ID : {:04d}   Gas: {} ({})".format(analyzer.pid, probe["gas"], probe["units"]))
    if require_id:
        print("Modo bus : multi-drop (requiere [id])")
    print("Puerto   : {}  {} 8N1".format(ser.port, baud))
    print("Modo gas : " + GAS_MODE)
    print("-----------------------------------")
    print("Esperando comandos (Ctrl+C para salir)...")
    print("-----------------------------------")

    buffer = b""
    try:
        while True:
            chunk = ser.read(ser.in_waiting or 1)
            if not chunk:
                time.sleep(0.005)
                continue

            buffer += chunk
            while True:
                raw, buffer = _read_command(buffer)
                if raw is None:
                    break
                text = raw.decode("latin-1", errors="replace").strip()
                if not text:
                    continue

                print("HOST > " + text)
                response = analyzer.handle(text)
                if response:
                    _print_response(response)
                    ser.write(response.encode("latin-1", errors="replace"))
                    ser.flush()
                else:
                    print("DEV  | <sin respuesta>")

    except KeyboardInterrupt:
        print("\nSimulador detenido.")
    except serial.SerialException as error:
        print("\nError serial: {}".format(error))
        return 1
    finally:
        ser.close()
    return 0


# =====================================================
# MAIN
# =====================================================

def main(argv=None):
    parser = argparse.ArgumentParser(description="Simulador de analizadores API/Teledyne")
    parser.add_argument("--sensor", default=SENSOR, help="perfil a simular (ver --list)")
    parser.add_argument("--id", type=int, default=None, help="sobrescribe el ID del instrumento (0..9999)")
    parser.add_argument("--multi-drop", action="store_true", help="modo bus RS-485 multi-drop (ignora comandos sin [id])")
    parser.add_argument("--port", default=SERIAL_PORT, help="puerto serie (default COM5)")
    parser.add_argument("--baud", type=int, default=BAUDRATE, help="baudrate (default 19200)")
    parser.add_argument("--list", action="store_true", help="lista los perfiles disponibles")
    parser.add_argument("--self-test", action="store_true", help="prueba offline sin abrir el puerto")
    parser.add_argument("--cmd", action="append", default=[], help="comando offline (repetible)")
    parser.add_argument("--warnings", default=None, help="lista separada por comas de warnings activos (ej. 'SAMPLE FLOW,LAMP'; '' para ninguno)")
    args = parser.parse_args(argv)

    if args.id is not None and not (0 <= args.id <= 9999):
        parser.error("--id debe estar en el rango 0..9999")

    if args.list:
        for name, probe in PROBES.items():
            print("{:<10} id={:04d}  gas={:<3} {}".format(
                name, probe["id"], probe["gas"], probe["label"]))
        return 0

    name = args.sensor.upper()
    if name not in PROBES:
        print("Sensor desconocido: {}".format(args.sensor))
        print("Opciones: " + ", ".join(PROBES))
        return 2

    if SEED is not None:
        random.seed(SEED)

    warnings_override = None
    if args.warnings is not None:
        warnings_override = [w.strip() for w in args.warnings.split(",") if w.strip()]

    if args.self_test:
        return self_test(name, pid=args.id, require_id=args.multi_drop, warnings=warnings_override)

    if args.cmd:
        analyzer = Analyzer(PROBES[name], pid=args.id, require_id=args.multi_drop, warnings=warnings_override)
        for command in args.cmd:
            _offline_command(analyzer, command)
        return 0

    return run_serial(name, args.port, args.baud, pid=args.id, require_id=args.multi_drop, warnings=warnings_override)


if __name__ == "__main__":
    raise SystemExit(main())




