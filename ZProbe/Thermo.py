
# Thermo.py

import random
import serial
import time

# =====================================================
# CONFIGURACION UART
# =====================================================

SERIAL_CONFIG = {
    "port": "COM5",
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
        "commands": ["so2"],
    },

    "\xAA": {
        "name": "Thermo 42C",
        "commands": ["no", "no2", "nox"],
    },

    "\xB0": {
        "name": "Thermo 48C",
        "commands": ["co"],
    },

    "\xB1": {
        "name": "Thermo 48I",
        "commands": ["co"],
    },

    "\xB2": {
        "name": "Thermo 49I",
        "commands": ["o3"],
    },
}


# =====================================================
# PROCESAMIENTO DE COMANDOS
# =====================================================

def send_command(command: str) -> str:

    if len(command) < 3:
        return "bad cmd\r\n"

    init_cmd = command[0]
    sensor_command = command[1:-1]
    cmd_end = command[-1]

    if cmd_end != "\x0D":
        return "bad cmd\r\n"

    if init_cmd not in SENSOR_CONFIG:
        return "bad cmd\r\n"

    sensor = SENSOR_CONFIG[init_cmd]

    if sensor_command not in sensor["commands"]:
        return "bad cmd\r\n"

    concentration = random.uniform(-1.0, 10.0)

    return f"{sensor_command} {concentration:.3E} ppb\r\nsum 0438\r\n"


# =====================================================
# SIMULADOR SERIAL
# =====================================================

def run_simulator():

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
                    response = send_command(command)

                    # Enviar respuesta
                    ser.write(response.encode("latin-1"))
                    ser.flush()

                    print(f"TX: {repr(response)}")

                time.sleep(0.005)

    except serial.SerialException as error:
        print(f"Error serial: {error}")

    except KeyboardInterrupt:
        print("\nSimulador detenido.")


# =====================================================
# MAIN
# =====================================================

if __name__ == "__main__":
    run_simulator()
