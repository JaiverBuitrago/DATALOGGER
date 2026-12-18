
# Thermo.py

import argparse
import random
import time

try:
    import serial
except ImportError:  # permite --self-test sin pyserial instalado
    serial = None

# =====================================================
# CONFIGURACION UART
# =====================================================

SERIAL_CONFIG = {
    "port": "COM9",
    "baudrate": 9600,
    "bytesize": serial.EIGHTBITS,
    "parity": serial.PARITY_NONE,
    "stopbits": serial.STOPBITS_ONE,
    "timeout": 0.1,
}

# =====================================================
# CONFIGURACION DE SENSORES
# =====================================================

SENSOR_CONFIG = {
    "\xAB": {
        "name": "Thermo 43C",
        "commands": ["so2", "flags"],
    },

    "\xAA": {
        "name": "Thermo 42C",
        "commands": ["no", "no2", "nox", "flags"],
    },

    "\xB0": {
        "name": "Thermo 48C",
        "commands": ["co", "flags"],
    },

    "\xB1": {
        "name": "Thermo 48I",
        "commands": ["co", "flags"],
    },

    "\xB2": {
        "name": "Thermo 49I",
        "commands": ["o3", "flags"],
    },
}


# =====================================================
# PROCESAMIENTO DE COMANDOS
# =====================================================

def send_command(
    command: str,
    device_id: int = None,
    multi_drop: bool = False,
    flags: str = "00000000",
) -> str:
    if not command:
        return ""

    if device_id is not None:
        expected_addr = chr(device_id + 128)
        if command[0] != expected_addr:
            return ""
    elif multi_drop:
        if command[0] not in SENSOR_CONFIG:
            return ""

    if len(command) < 3:
        return "bad cmd\r\n"

    init_cmd = command[0]
    sensor_command = command[1:-1]
    cmd_end = command[-1]

    if cmd_end != "\x0D":
        return "bad cmd\r\n"

    if init_cmd not in SENSOR_CONFIG:
        if device_id is not None:
            sensor = {
                "name": f"Thermo ID {device_id}",
                "commands": ["no", "no2", "nox", "so2", "co", "o3", "flags"],
            }
        else:
            return "bad cmd\r\n"
    else:
        sensor = SENSOR_CONFIG[init_cmd]

    if sensor_command not in sensor["commands"]:
        return "bad cmd\r\n"

    if sensor_command == "flags":
        return f"flags {flags}\r\nsum 0438\r\n"

    concentration = random.uniform(-1.0, 10.0)

    return f"{sensor_command} {concentration:.3E} ppb\r\nsum 0438\r\n"


def self_test(device_id: int = 42, multi_drop: bool = True, flags: str = "00000000") -> int:
    """Prueba offline de filtrado por ID y silenciamiento en bus RS-485."""
    addr_own = chr(device_id + 128)
    other_id = 43 if device_id != 43 else 42
    addr_other = chr(other_id + 128)

    own_cmd = SENSOR_CONFIG.get(addr_own, {}).get("commands", ["no"])[0]
    other_cmd = SENSOR_CONFIG.get(addr_other, {}).get("commands", ["so2"])[0]

    cases = [
        (f"{addr_own}{own_cmd}\r", True, "own ID"),
        (f"{addr_own}flags\r", True, "own ID flags"),
        (f"{addr_other}{other_cmd}\r", False, "other Thermo ID"),
        ("T 400 O3\r", False, "foreign API frame"),
        (f"{addr_own}bad\r", True, "own ID invalid command"),
    ]

    print(f"Thermo self-test (id={device_id}, addr=0x{device_id + 128:02X}, multi_drop={multi_drop})")
    print("-" * 60)
    failures = 0
    for frame, expect_reply, label in cases:
        resp = send_command(frame, device_id=device_id, multi_drop=multi_drop, flags=flags)
        has_reply = bool(resp)
        status = "OK" if has_reply == expect_reply else "FAIL"
        if status == "FAIL":
            failures += 1
        print(f"[{status}] {label:<24} RX={repr(frame)} -> TX={repr(resp) if resp else '<sin respuesta>'}")

    return 0 if failures == 0 else 1


# =====================================================
# SIMULADOR SERIAL
# =====================================================

def run_simulator(device_id: int = None, multi_drop: bool = False, flags: str = "00000000"):
    if serial is None:
        print("ERROR: falta pyserial. Instala con:  pip install pyserial")
        return 1

    try:
        with serial.Serial(**SERIAL_CONFIG) as ser:

            print("===================================")
            print("       THERMO SIMULATOR")
            print("===================================")
            print(f"Puerto: {ser.port}")
            print(f"Baudrate: {ser.baudrate}")
            print(f"Data bits: {ser.bytesize}")
            print(f"Parity: {ser.parity}")
            print(f"Stop bits: {ser.stopbits}")
            if device_id is not None:
                print(f"Device ID: {device_id} (addr 0x{device_id + 128:02X}, multi-drop)")
            elif multi_drop:
                print("Modo: multi-drop (silencia tramas ajenas)")
            print("-----------------------------------")
            print("Esperando comandos...")
            print("-----------------------------------")

            while True:

                # Esperar datos entrantes
                if ser.in_waiting:

                    # Leer hasta encontrar CR
                    received = ser.read_until(b'\r')

                    # Convertir bytes a string
                    command = received.decode(
                        "latin-1",
                        errors="replace"
                    )

                    print(f"RX: {repr(command)}")

                    # Procesar comando
                    response = send_command(command, device_id=device_id, multi_drop=multi_drop, flags=flags)

                    # Enviar respuesta solo si hay contenido (silencio en bus multi-drop)
                    if response:
                        ser.write(response.encode("latin-1"))
                        ser.flush()
                        print(f"TX: {repr(response)}")
                    else:
                        print("TX: <sin respuesta>")

                time.sleep(0.005)

    except serial.SerialException as error:
        print(f"Error serial: {error}")
        return 1

    except KeyboardInterrupt:
        print("\nSimulador detenido.")
    return 0


# =====================================================
# MAIN
# =====================================================

if __name__ == "__main__":
    parser = argparse.ArgumentParser(description="Simulador serial de Thermo")
    parser.add_argument("--port", default="COM9", help="Puerto serial (default: COM9)")
    parser.add_argument("--baudrate", type=int, default=9600, help="Baudrate (default: 9600)")
    parser.add_argument("--id", type=int, default=None, help="ID Thermo (0..127); filtra por id+128 y silencia IDs ajenos")
    parser.add_argument("--multi-drop", action="store_true", help="Modo bus RS-485 multi-drop: silencia tramas ajenas")
    parser.add_argument("--flags", default="00000000", help="Valor hex de flags internos para comando 'flags' (default: 00000000)")
    parser.add_argument("--self-test", action="store_true", help="Prueba offline sin abrir el puerto serial")
    args = parser.parse_args()

    if args.id is not None and not (0 <= args.id <= 127):
        parser.error("--id debe estar en el rango 0..127")

    if args.self_test:
        test_id = 42 if args.id is None else args.id
        raise SystemExit(self_test(device_id=test_id, multi_drop=True, flags=args.flags))

    SERIAL_CONFIG["port"] = args.port
    SERIAL_CONFIG["baudrate"] = args.baudrate

    raise SystemExit(run_simulator(device_id=args.id, multi_drop=args.multi_drop, flags=args.flags))
