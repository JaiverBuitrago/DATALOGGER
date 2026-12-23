#!/usr/bin/env python3
"""
Simulador del sensor Met One BAM-1020 para pruebas del firmware DATALOGGER.

Protocolo implementado: Terminal Mode + CSV STANDARD/7500 (15 campos):
  * Entrada a Terminal Mode (TERMINAL_IDLE -> TERMINAL_READY):
      - 3 bytes CR estrictos (0x0D) consecutivos con intervalo <= 3.0 s.
      - Cualquier otro byte (incluido 0x0A '\\n') reinicia el contador de CR.
      - Al completar los 3 CR responde "*\\r\\n".
  * En TERMINAL_READY:
      - CR vacio (0x0D): responde "*\\r\\n".
      - Comando '3' + CR (New Data): eco limpio "3\\r\\n" seguido de cabecera
        "New Data Report", timestamp, "Station, 1, SIM1020", cabecera de
        15 columnas, 1-2 registros CSV de 15 campos y terminador "*\\r\\n".
      - Otros comandos + CR: eco limpio "<cmd>\\r\\n" y "*\\r\\n".
      - Salida a TERMINAL_IDLE: <Esc> (0x1B), 'q'/'Q' + CR, o timeout de
        inactividad (300 s por defecto, configurable).
  * Buffer RX acotado a 256 B con purga por timeout de fragmento sin CR y
    limpieza de residuos para evitar corrupcion de tramas.

Uso:
  python ZProbe/BAM1020.py --port COM9 --baudrate 19200
  python ZProbe/BAM1020.py --self-test
"""

import argparse
import datetime as _dt
import random
import sys
import time

try:
    import serial
except ImportError:  # permite --self-test sin pyserial instalado
    serial = None

# =====================================================
# CONFIGURACION UART Y PROTOCOLO
# =====================================================

SERIAL_CONFIG = {
    "port": "COM9",
    "baudrate": 19200,
    "timeout": 0.1,
}

TERMINAL_IDLE = 0
TERMINAL_READY = 1

CR_HANDSHAKE_WINDOW_S = 3.0
DEFAULT_INACTIVITY_TIMEOUT_S = 300.0
DEFAULT_FRAGMENT_TIMEOUT_S = 2.0
MAX_PENDING_BYTES = 256

CSV_HEADER = (
    "Time,Conc(ug/m3),ConcS(ug/m3),Qtot(m3),QtotS(m3),Flow(lpm),"
    "WS(m/s),WD(Deg),AT(C),RH(%),BP(mmHg),FT(C),FRH(%),Memb(mg/cm2),Status"
)


# =====================================================
# RESPUESTAS DEL SENSOR
# =====================================================

def _now_str():
    return _dt.datetime.now().strftime("%Y-%m-%d %H:%M:%S")


def _drift(values):
    values["conc"] += random.uniform(-0.5, 0.5)
    if values["conc"] < 0:
        values["conc"] = 0.0
    values["flow"] += random.uniform(-0.05, 0.05)
    if values["flow"] < 10:
        values["flow"] = 16.67
    values["at"] += random.uniform(-0.2, 0.2)
    values["bp"] += random.uniform(-0.3, 0.3)


def _fmt(value, width=8, dec=1, sign=True):
    if sign:
        return f"{value:+{width}.{dec}f}"
    return f"{value:{width}.{dec}f}"


def _response_new_data(values):
    """Comando 3: New Data en formato CSV STANDARD/7500 (15 campos)."""
    _drift(values)
    lines = [
        "New Data Report",
        _now_str(),
        "Station, 1, SIM1020",
        CSV_HEADER,
    ]
    n_records = random.randint(1, 2)
    for _ in range(n_records):
        ts = _now_str()
        conc = values["conc"]
        concs = conc * 0.98
        qtot = round(random.uniform(0.6, 1.2), 3)
        qtots = qtot * 0.98
        flow = values["flow"]
        ws = round(random.uniform(0.0, 5.0), 1)
        wd = random.randint(0, 359)
        at = values["at"]
        rh = random.randint(20, 90)
        bp = values["bp"]
        ft = round(at + random.uniform(1, 3), 1)
        frh = random.randint(20, 60)
        memb = round(random.uniform(0.5, 1.5), 3)
        status = f"{values['status']:05d}"
        line = (
            f"{ts},{_fmt(conc, 9, 1)},{_fmt(concs, 9, 1)},"
            f"{qtot:.3f},{qtots:.3f},{_fmt(flow, 7, 2)},"
            f"{ws:04.1f},{wd:03d},{_fmt(at, 7, 1)},{rh:02d},"
            f"{bp:06.1f},{_fmt(ft, 7, 1)},{frh:02d},{memb:06.3f},{status}"
        )
        lines.append(line)
    lines.append("*")
    return "\r\n".join(lines) + "\r\n"


# =====================================================
# MAQUINA DE ESTADO DEL PROTOCOLO BAM-1020
# =====================================================

class BAM1020Protocol:
    """Maquina de estado byte-a-byte del protocolo Terminal Mode del BAM-1020."""

    def __init__(
        self,
        inactivity_timeout=DEFAULT_INACTIVITY_TIMEOUT_S,
        fragment_timeout=DEFAULT_FRAGMENT_TIMEOUT_S,
        max_pending=MAX_PENDING_BYTES,
        status=0,
        log_fn=None,
    ):
        self.inactivity_timeout = float(inactivity_timeout)
        self.fragment_timeout = float(fragment_timeout)
        self.max_pending = int(max_pending)
        self._log = log_fn or (lambda _msg: None)

        self.state = TERMINAL_IDLE
        self.cr_count = 0
        self.last_cr_time = 0.0
        self.last_activity_time = 0.0
        self.last_rx_time = 0.0
        self.pending = bytearray()
        self.values = {
            "conc": 12.5,
            "flow": 16.67,
            "at": 24.4,
            "bp": 792.7,
            "status": int(status),
        }

    def tick(self, now=None):
        """Evalua timeouts de fragmento sin CR e inactividad de modo terminal."""
        if now is None:
            now = time.monotonic()

        if self.pending and (now - self.last_rx_time) >= self.fragment_timeout:
            self._log(
                f"WARN: RX fragment timeout sin CR ({len(self.pending)} B), buffer purgado"
            )
            self.pending.clear()
            if self.state == TERMINAL_IDLE:
                self.cr_count = 0

        if (
            self.state == TERMINAL_READY
            and (now - self.last_activity_time) >= self.inactivity_timeout
        ):
            self._log(
                f">>> TIMEOUT DE INACTIVIDAD ({self.inactivity_timeout:.0f}s) -> TERMINAL_IDLE <<<"
            )
            self.state = TERMINAL_IDLE
            self.cr_count = 0
            self.pending.clear()

    def process_bytes(self, new_data, now=None):
        """Procesa bytes entrantes y devuelve lista de bloques TX (bytes)."""
        if now is None:
            now = time.monotonic()

        self.tick(now)

        if not new_data:
            return []

        self._log(f"RX raw: {new_data.hex(' ')}")
        self.last_rx_time = now

        if len(new_data) > self.max_pending:
            self._log(
                f"WARN: RX rafaga excede {self.max_pending} B ({len(new_data)} B), buffer purgado"
            )
            self.pending.clear()
            if self.state == TERMINAL_IDLE:
                self.cr_count = 0
            return []

        if len(self.pending) + len(new_data) > self.max_pending:
            self._log(
                f"WARN: RX buffer excede {self.max_pending} B, purgando residuo previo"
            )
            self.pending.clear()
            if self.state == TERMINAL_IDLE:
                self.cr_count = 0

        self.pending.extend(new_data)
        outputs = []

        while self.pending:
            esc_pos = self.pending.find(b"\x1b")
            cr_pos = self.pending.find(b"\r")

            if esc_pos == -1 and cr_pos == -1:
                break

            # <Esc> (0x1B) tiene prioridad si aparece antes que CR
            if esc_pos != -1 and (cr_pos == -1 or esc_pos < cr_pos):
                del self.pending[: esc_pos + 1]
                self.cr_count = 0
                if self.state == TERMINAL_READY:
                    self.state = TERMINAL_IDLE
                    self.pending.clear()
                    outputs.append(b"*\r\n")
                    self._log("TX: '*\\r\\n' (<Esc> -> TERMINAL_IDLE)")
                    break
                self._log("RX <Esc> en TERMINAL_IDLE (contador CR reiniciado)")
                continue

            # Extraer trama hasta CR inclusive
            line_bytes = bytes(self.pending[: cr_pos + 1])
            del self.pending[: cr_pos + 1]

            # Handshake estricto: unicamente 0x0D (b"\r")
            if line_bytes == b"\r":
                if self.state == TERMINAL_IDLE:
                    if (
                        self.cr_count == 0
                        or (now - self.last_cr_time) <= CR_HANDSHAKE_WINDOW_S
                    ):
                        self.cr_count += 1
                    else:
                        self.cr_count = 1
                    self.last_cr_time = now

                    if self.cr_count >= 3:
                        self.state = TERMINAL_READY
                        self.cr_count = 0
                        self.last_activity_time = now
                        outputs.append(b"*\r\n")
                        self._log("TX: '*\\r\\n'")
                        self._log(">>> MODO TERMINAL ACTIVADO <<<")
                else:
                    self.last_activity_time = now
                    outputs.append(b"*\r\n")
                    self._log("TX: '*\\r\\n' (CR vacio en TERMINAL_READY)")
                continue

            # Trama con bytes previos a CR
            if self.state == TERMINAL_IDLE:
                self.cr_count = 0
                self._log(f"Comando ignorado (TERMINAL_IDLE): {line_bytes!r}")
                continue

            self.last_activity_time = now
            raw_cmd = line_bytes[:-1].decode("latin-1", errors="replace")
            cmd = raw_cmd.strip(" \t\r\n\x00")
            self._log(f"RX cmd: {cmd!r}")

            if cmd == "":
                outputs.append(b"*\r\n")
                self._log("TX: '*\\r\\n'")
                continue

            # Eco limpio terminado en CRLF
            echo = f"{cmd}\r\n".encode("latin-1")
            outputs.append(echo)
            self._log(f"TX echo: {echo!r}")

            if cmd in ("q", "Q"):
                outputs.append(b"*\r\n")
                self._log("TX: '*\\r\\n' (salida por 'q/Q' -> TERMINAL_IDLE)")
                self.state = TERMINAL_IDLE
                self.cr_count = 0
                self.pending.clear()
                break

            if cmd == "3":
                resp = _response_new_data(self.values).encode("latin-1")
                outputs.append(resp)
                self._log(f"TX: {resp[:80]!r}... (len={len(resp)})")
            else:
                outputs.append(b"*\r\n")
                self._log("TX: '*\\r\\n'")

        return outputs


# =====================================================
# SIMULADOR SERIAL
# =====================================================

def _log_stdout(msg):
    print(msg)
    sys.stdout.flush()


def run_simulator(port, baudrate, inactivity_timeout=DEFAULT_INACTIVITY_TIMEOUT_S, status=0):
    if serial is None:
        print("ERROR: falta pyserial. Instala con: pip install pyserial")
        return 1

    proto = BAM1020Protocol(
        inactivity_timeout=inactivity_timeout,
        status=status,
        log_fn=_log_stdout,
    )

    try:
        with serial.Serial(
            port=port,
            baudrate=baudrate,
            bytesize=serial.EIGHTBITS,
            parity=serial.PARITY_NONE,
            stopbits=serial.STOPBITS_ONE,
            timeout=0.1,
        ) as ser:
            ser.reset_input_buffer()
            ser.reset_output_buffer()

            print("===================================")
            print("       BAM-1020 SIMULATOR")
            print("===================================")
            print(f"Puerto: {ser.port}")
            print(f"Baudrate: {ser.baudrate}")
            print(f"Inactivity timeout: {inactivity_timeout:.0f} s")
            print("-----------------------------------")
            print("Esperando 3x 0x0D (<= 3.0 s) para entrar en Terminal Mode...")
            print("-----------------------------------")
            sys.stdout.flush()

            while True:
                now = time.monotonic()
                if ser.in_waiting:
                    new_data = ser.read(ser.in_waiting)
                    tx_chunks = proto.process_bytes(new_data, now=now)
                    for chunk in tx_chunks:
                        ser.write(chunk)
                    if tx_chunks:
                        ser.flush()
                else:
                    proto.tick(now=now)

                time.sleep(0.005)

    except serial.SerialException as error:
        print(f"Error serial: {error}")
        return 1

    except KeyboardInterrupt:
        print("\nSimulador detenido.")
        return 0


# =====================================================
# SELF-TEST OFFLINE (sin puerto serial)
# =====================================================

def run_self_test():
    """Valida offline el protocolo BAM-1020 sin requerir hardware ni pyserial."""
    print("===================================")
    print("   BAM-1020 PROTOCOL SELF-TEST")
    print("===================================")

    logs = []
    proto = BAM1020Protocol(
        inactivity_timeout=300.0,
        fragment_timeout=2.0,
        log_fn=logs.append,
    )

    # 1. Bytes distintos de 0x0D estricto no activan handshake
    assert proto.process_bytes(b"\n\r\r", now=10.0) == []
    assert proto.state == TERMINAL_IDLE
    print("[PASS] Bytes distintos de 0x0D no activan handshake")

    # 2. Ventana > 3.0 s reinicia contador de CR; 3x 0x0D <= 3.0 s activa TERMINAL_READY
    assert proto.process_bytes(b"\r", now=20.0) == []
    assert proto.process_bytes(b"\r", now=23.5) == []  # > 3.0 s -> reinicia a 1
    assert proto.state == TERMINAL_IDLE
    assert proto.process_bytes(b"\r", now=24.0) == []  # 2
    tx = proto.process_bytes(b"\r", now=24.5)          # 3
    assert tx == [b"*\r\n"], f"Handshake inesperado: {tx}"
    assert proto.state == TERMINAL_READY
    print("[PASS] Handshake estricto 3x 0x0D (<= 3.0 s)")

    # 3. CR vacio en TERMINAL_READY responde *\r\n
    tx_empty = proto.process_bytes(b"\r", now=25.0)
    assert tx_empty == [b"*\r\n"], f"CR vacio inesperado: {tx_empty}"
    print("[PASS] CR vacio en TERMINAL_READY -> *\\r\\n")

    # 4. Comando '3' devuelve eco limpio y CSV de 15 campos terminado en *\r\n
    tx_cmd3 = proto.process_bytes(b"3\r", now=26.0)
    assert len(tx_cmd3) == 2 and tx_cmd3[0] == b"3\r\n", f"Eco inesperado: {tx_cmd3}"
    payload = tx_cmd3[1].decode("latin-1")
    assert payload.endswith("*\r\n"), "Respuesta CSV no termina en *\\r\\n"
    lines = payload.split("\r\n")
    assert lines[0] == "New Data Report"
    assert lines[3] == CSV_HEADER
    data_lines = [ln for ln in lines[4:] if ln and ln != "*"]
    assert len(data_lines) >= 1
    for row in data_lines:
        fields = row.split(",")
        assert len(fields) == 15, f"Se esperaban 15 campos, hay {len(fields)}: {row}"
    print(f"[PASS] Comando '3' -> eco + CSV 15 campos ({len(data_lines)} fila(s)) + *\\r\\n")

    # 5. Purga de fragmento sin CR y limite de 256 B sin corromper trama siguiente
    assert proto.process_bytes(b"RESIDUO_SIN_CR", now=30.0) == []
    proto.tick(now=32.5)  # fragment_timeout = 2.0 s
    assert len(proto.pending) == 0
    assert proto.process_bytes(b"X" * 300, now=33.0) == []
    assert len(proto.pending) == 0
    tx_after_purge = proto.process_bytes(b"3\r", now=33.5)
    assert len(tx_after_purge) == 2 and tx_after_purge[0] == b"3\r\n"
    assert tx_after_purge[1].endswith(b"*\r\n")
    print("[PASS] Buffer acotado (256 B) y purga de residuos sin corromper framing")

    # 6. Salida por <Esc> (0x1B)
    tx_esc = proto.process_bytes(b"\x1b", now=34.0)
    assert tx_esc == [b"*\r\n"]
    assert proto.state == TERMINAL_IDLE
    print("[PASS] Salida por <Esc> (0x1B) -> TERMINAL_IDLE")

    # 7. Salida por 'q'/'Q'
    assert proto.process_bytes(b"\r\r\r", now=40.0) == [b"*\r\n"]
    assert proto.state == TERMINAL_READY
    tx_q = proto.process_bytes(b"q\r", now=41.0)
    assert tx_q == [b"q\r\n", b"*\r\n"]
    assert proto.state == TERMINAL_IDLE
    print("[PASS] Salida por 'q' -> TERMINAL_IDLE")

    # 8. Timeout de inactividad (300 s)
    assert proto.process_bytes(b"\r\r\r", now=100.0) == [b"*\r\n"]
    assert proto.state == TERMINAL_READY
    proto.tick(now=400.0)  # 300.0 s sin actividad
    assert proto.state == TERMINAL_IDLE
    assert proto.process_bytes(b"3\r", now=400.1) == []
    assert any(line.startswith("RX raw:") for line in logs)
    print("[PASS] Timeout de inactividad (300 s) -> TERMINAL_IDLE y RX raw registrado")

    print("-----------------------------------")
    print("SELF-TEST COMPLETADO: 8/8 PASS")
    return 0


# =====================================================
# MAIN
# =====================================================

def main():
    parser = argparse.ArgumentParser(description="Simulador serial de BAM-1020")
    parser.add_argument("--port", default="COM9", help="Puerto serial (default: COM9)")
    parser.add_argument(
        "--baud",
        "--baudrate",
        dest="baudrate",
        type=int,
        default=19200,
        help="Baudrate (default: 19200)",
    )
    parser.add_argument(
        "--inactivity-timeout",
        type=float,
        default=DEFAULT_INACTIVITY_TIMEOUT_S,
        help="Timeout de inactividad en segundos para salir de Terminal Mode (default: 300)",
    )
    parser.add_argument(
        "--status",
        type=int,
        default=0,
        help="Codigo entero de estado/falla BAM-1020 (default: 0)",
    )
    parser.add_argument(
        "--self-test",
        action="store_true",
        help="Ejecuta validacion offline del protocolo sin abrir puerto serial",
    )
    args = parser.parse_args()

    if args.self_test:
        return run_self_test()

    SERIAL_CONFIG["port"] = args.port
    SERIAL_CONFIG["baudrate"] = args.baudrate
    return run_simulator(
        port=args.port,
        baudrate=args.baudrate,
        inactivity_timeout=args.inactivity_timeout,
        status=args.status,
    )


if __name__ == "__main__":
    sys.exit(main())
