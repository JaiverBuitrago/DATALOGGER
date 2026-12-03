#!/usr/bin/env python3
"""Monitor serial con marcas de tiempo para el bucle HIL del DATALOGGER.

Lee la UART de telemetria (COM3 del ST-Link, 115200 8N1) e imprime cada
linea precedida por el tiempo transcurrido desde la apertura del puerto.
Opcionalmente duplica la salida a un archivo de log para analisis posterior.

Uso:
    python tools/serial_monitor.py --port COM3 --seconds 65
    python tools/serial_monitor.py --port COM3 --seconds 0 --log hil.log
"""

import argparse
import sys
import time

import serial


def main() -> int:
    parser = argparse.ArgumentParser(description="Monitor serial HIL")
    parser.add_argument("--port", default="COM3")
    parser.add_argument("--baud", type=int, default=115200)
    parser.add_argument(
        "--seconds",
        type=float,
        default=12.0,
        help="Duracion de la captura; 0 o negativo = indefinida",
    )
    parser.add_argument("--log", default=None, help="Archivo donde duplicar la salida")
    args = parser.parse_args()

    log_file = open(args.log, "w", encoding="utf-8") if args.log else None

    def emit(text: str) -> None:
        print(text, flush=True)
        if log_file is not None:
            log_file.write(text + "\n")
            log_file.flush()

    try:
        with serial.Serial(
            args.port,
            args.baud,
            timeout=0.2,
            dsrdtr=False,
            rtscts=False,
        ) as port:
            port.reset_input_buffer()
            start = time.time()
            emit(f"[HIL] escuchando {args.port} @ {args.baud} 8N1")

            while True:
                elapsed = time.time() - start
                if args.seconds > 0 and elapsed >= args.seconds:
                    break

                raw = port.readline()
                if not raw:
                    continue

                line = raw.decode("utf-8", errors="replace").rstrip("\r\n")
                if line:
                    emit(f"[{elapsed:9.3f}] {line}")

    except KeyboardInterrupt:
        emit("[HIL] captura detenida por el usuario")
    except serial.SerialException as error:
        emit(f"[HIL] error serial: {error}")
        return 1
    finally:
        if log_file is not None:
            log_file.close()

    return 0


if __name__ == "__main__":
    sys.exit(main())
