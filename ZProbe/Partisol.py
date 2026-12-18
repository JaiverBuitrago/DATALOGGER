# Partisol.py
#
# Simulador serial de Partisol 2025 (muestreo de particulas).
#
# Reproduce el protocolo de streaming RealTime por RS232:
#   - El dispositivo NO recibe comandos de solicitud.
#   - Envía líneas CSV constantemente cada vez que se cumple el intervalo
#     configurado en el equipo (Setup -> System -> I/O -> RS232 ->
#     Protocol = RealTime).
#   - Formato de linea:
#         Hora, Fecha, #,Value,#,Value,#,Value...
#     donde # es el codigo PRC del canal y Value es la lectura.
#
# Canales simulados (orden segun tabla PRC del Partisol 2025):
#   Canal  PRC  Variable
#   ------ ----- -------------------------------------------
#   1        3   Operating Mode
#   2        5   Status Code
#   3      136   Current Flow 1 (Standard)
#   4      133   Current Flow 1 (Volumetric)
#   5      140   Current Ambient Temperature
#   6      142   Current Ambient Pressure
#   7      144   Current Ambient Relative Humidity
#   8      313   Volume 1
#   9      317   Filter Count
#   10     322   Filter Exchange Status
#   11     146   Current Filter Temperature 1
#   12     139   Current Electronics Compartment Temperature
#
# Uso:
#   python ZProbe/Partisol.py                     # abre COM9 y envia streaming
#   python ZProbe/Partisol.py --self-test         # imprime a consola sin puerto serial
#   python ZProbe/Partisol.py --port COM9 --interval 2
#   python ZProbe/Partisol.py --port COM9 --baudrate 19200
#
# Requiere: pip install pyserial

import argparse
import math
import random
import sys
import time
from datetime import datetime

try:
    import serial
    import serial.serialutil
except ImportError:  # permite --self-test sin pyserial instalado
    serial = None


# =====================================================
# CONFIGURACION
# =====================================================

SERIAL_PORT = "COM9"   # Puerto por defecto (cambiar segun el adaptador USB-RS232)
BAUDRATE = 9600        # 8N1, igual que el driver del firmware

# Canal: (PRC, nombre, valor_base, jitter, swing, period, decimales)
# swing/period generan una ondulacion lenta tipo seno para simular
# variaciones reales del entorno.
CHANNELS = [
    # (PRC, name, base, jitter, swing, period, decimals)
    (3,   "OPMODE",     1.0,   0.0,   0.0,   0.0,   0),  # Operating Mode
    (5,   "STATUS",     0.0,   0.0,   0.0,   0.0,   0),  # Status Code
    (136, "FLOW_STD",  16.7,   0.05,  0.5,  120.0,  3),  # Current Flow 1 (Standard) LPM
    (133, "FLOW_VOL",  16.7,   0.05,  0.5,  120.0,  3),  # Current Flow 1 (Volumetric) LPM
    (140, "TEMP_AMB",  22.0,   0.1,   1.0,  300.0,  1),  # Current Ambient Temperature C
    (142, "PRES_AMB", 1013.25, 0.1,   2.0,  300.0,  1),  # Current Ambient Pressure hPa
    (144, "HUM_AMB",   45.0,   0.2,   3.0,  300.0,  1),  # Current Ambient Relative Humidity %
    (313, "VOL_1",     12.5,   0.01,  0.0,   0.0,   2),  # Volume 1 m3 (acumulativo simulado)
    (317, "FILTER_CNT", 5.0,   0.0,   0.0,   0.0,   0),  # Filter Count
    (322, "FILTER_EXCH",0.0,   0.0,   0.0,   0.0,   0),  # Filter Exchange Status
    (146, "FILTER_TMP", 22.0,   0.1,   0.5,  300.0,  1),  # Current Filter Temperature 1 C
    (139, "ELEC_TMP",  24.0,   0.1,   0.5,  300.0,  1),  # Current Electronics Compartment Temperature C
]

INTERVAL_S = 2.0   # segundos entre lineas simuladas
SEED = None        # None = aleatorio; fijo para reproducibilidad
STATUS_CODE = 0    # codigo de estado simulado (PRC 5)


# =====================================================
# HELPERS
# =====================================================

def _value_at(t, base, jitter, swing, period):
    """Devuelve un valor simulado: base + ruido + ondulacion lenta."""
    v = base
    if jitter > 0:
        v += random.uniform(-jitter, jitter)
    if swing > 0 and period > 0:
        v += swing * math.sin(2.0 * math.pi * (t % period) / period)
    return v


def _format_value(v, decimals):
    return f"{v:.{decimals}f}"


def build_line(t=None, status=None):
    """Construye una linea CSV estilo Partisol RealTime.

    Formato: HH:MM:SS, DD/MM/YYYY, PRC,Valor,PRC,Valor,...
    """
    if t is None:
        t = time.time()
    now = datetime.fromtimestamp(t)

    hora = now.strftime("%H:%M:%S")
    fecha = now.strftime("%d/%m/%Y")

    fields = [hora, fecha]
    status_val = STATUS_CODE if status is None else status

    for prc, name, base, jitter, swing, period, decimals in CHANNELS:
        v = float(status_val) if name == "STATUS" else _value_at(t, base, jitter, swing, period)
        fields.append(str(prc))
        fields.append(_format_value(v, decimals))

    return ", ".join(fields) + "\r\n"


# =====================================================
# SIMULADOR SERIAL (streaming RealTime)
# =====================================================

def run_serial(interval_s):
    if serial is None:
        print("ERROR: pyserial no instalado. Ejecuta: pip install pyserial")
        sys.exit(1)

    try:
        with serial.Serial(
            port=SERIAL_PORT,
            baudrate=BAUDRATE,
            bytesize=serial.EIGHTBITS,
            parity=serial.PARITY_NONE,
            stopbits=serial.STOPBITS_ONE,
            timeout=0.1,
        ) as ser:
            print("===================================")
            print("     PARTISOL 2025 SIMULATOR")
            print("===================================")
            print(f"Puerto: {ser.port}")
            print(f"Baudrate: {ser.baudrate}")
            print(f"Intervalo: {interval_s} s")
            print("Modo: RealTime streaming (sin comandos RX)")
            print("Presiona Ctrl+C para detener")
            print("-----------------------------------")

            next_tick = time.time()
            count = 0
            error_count = 0

            while True:
                now = time.time()
                if now >= next_tick:
                    line = build_line(now)
                    try:
                        bytes_written = ser.write(line.encode("ascii"))
                        ser.flush()
                        if bytes_written != len(line.encode("ascii")):
                            print(f"[ADVERTENCIA] Se escribieron {bytes_written} de {len(line)} bytes")
                        count += 1
                        print(f"[{count:04d}] TX: {line.rstrip()}")
                        error_count = 0  # Resetear contador de errores tras exito
                    except serial.SerialException as e:
                        error_count += 1
                        print(f"[ERROR] Escribiendo en puerto (intento {error_count}): {e}")
                        if error_count >= 5:
                            print("[ERROR] Demasiados errores de escritura. Saliendo.")
                            break
                        time.sleep(1.0)
                        continue

                    next_tick += interval_s

                time.sleep(0.05)

    except KeyboardInterrupt:
        print("\nSimulador detenido por el usuario.")
    except serial.SerialException as e:
        print(f"ERROR de puerto serial: {e}")
        print(f"Asegurate de que el puerto {SERIAL_PORT} este disponible y no lo use otro programa.")
        sys.exit(1)


# =====================================================
# SELF-TEST (consola, sin puerto serial)
# =====================================================

def run_self_test(interval_s, lines):
    print("===================================")
    print("     PARTISOL 2025 SELF-TEST")
    print("===================================")
    print(f"Intervalo: {interval_s} s")
    print(f"Lineas: {lines if lines else 'infinito'}")
    print("-----------------------------------")

    count = 0
    try:
        while True:
            line = build_line(time.time())
            count += 1
            print(f"[{count:04d}] {line.rstrip()}")

            if lines and count >= lines:
                break

            time.sleep(interval_s)
    except KeyboardInterrupt:
        print("\nSelf-test detenido por el usuario.")


# =====================================================
# MAIN
# =====================================================

def main():
    # Sobreescribir globales si se indican por CLI
    global SERIAL_PORT, BAUDRATE, STATUS_CODE

    parser = argparse.ArgumentParser(
        description="Simulador serial de Partisol 2025 (streaming RealTime)."
    )
    parser.add_argument(
        "--self-test",
        action="store_true",
        help="Imprime lineas a consola sin abrir puerto serial.",
    )
    parser.add_argument(
        "--interval",
        type=float,
        default=INTERVAL_S,
        help=f"Segundos entre lineas (default: {INTERVAL_S}).",
    )
    parser.add_argument(
        "--lines",
        type=int,
        default=0,
        help="Cantidad de lineas a imprimir en self-test (0 = infinito).",
    )
    parser.add_argument(
        "--port",
        default=SERIAL_PORT,
        help=f"Puerto serial (default: {SERIAL_PORT}).",
    )
    parser.add_argument(
        "--baudrate",
        type=int,
        default=BAUDRATE,
        help=f"Baudrate (default: {BAUDRATE}).",
    )
    parser.add_argument(
        "--status",
        type=int,
        default=0,
        help="Codigo entero de estado/alarma Partisol (PRC 5, default: 0).",
    )
    args = parser.parse_args()

    SERIAL_PORT = args.port
    BAUDRATE = args.baudrate
    STATUS_CODE = args.status

    if args.self_test:
        run_self_test(args.interval, args.lines)
    else:
        run_serial(args.interval)


if __name__ == "__main__":
    main()
