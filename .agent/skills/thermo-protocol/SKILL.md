---
name: thermo-protocol
description: Referencia del protocolo serial Thermo serie C/i (42C, 43C, 48C/48I, 49C/49I), tramas TX/RX, unidades (ppb/ppm) y rangos físicos válidos con tolerancia de ruido de cero.
---

# Protocolo Serial Thermo (Serie C / i)

Referencia extraída de `Drivers/Sensors/Src/ThermoDriver.c` y `ZProbe/Thermo.py`.

## 1. Configuración Serial Estándar
- **Baudrate:** `9600` bps (`UART_WORDLENGTH_8B`, `UART_STOPBITS_1`, `UART_PARITY_NONE`).
- **Formato TX:** `[ID_BYTE] + comando ASCII + 0x0D (\r)`.
- **Formato RX:** `<gas> <valor> <unidad>\r\n[sum <checksum>\r\n]` (terminación detectada por `SENSOR_RX_IDLE`).

## 2. Tramas y Modelos Soportados

| Modelo | Byte Init | Comando(s) TX | Gas(es) CSV | Archivo CSV |
| :--- | :--- | :--- | :--- | :--- |
| **Thermo 43C** | `0xAB` | `0xAB, 's', 'o', '2', 0x0D` | `SO2` | `P<puerto>_TH43C.csv` |
| **Thermo 42C** | `0xAA` | `0xAA, 'n', 'o', 0x0D`<br>`0xAA, 'n', 'o', 'x', 0x0D` | `NO`, `NO2` (`NOx - NO`), `NOX` | `P<puerto>_TH42C.csv` |
| **Thermo 48C** | `0xB0` | `0xB0, 'c', 'o', 0x0D` | `CO` | `P<puerto>_TH48C.csv` |
| **Thermo 48I** | `0xB1` | `0xB1, 'c', 'o', 0x0D` | `CO` | `P<puerto>_TH48I.csv` |
| **Thermo 49C** | `0xB1` | `0xB1, 'o', '3', 0x0D` | `O3` | `P<puerto>_TH49C.csv` |
| **Thermo 49I** | `0xB2` | `0xB2, 'o', '3', 0x0D` | `O3` | `P<puerto>_TH49I.csv` |

- **Fichero por puerto:** `<puerto>` es 1..5 (PORT_1..PORT_5), p. ej. `P5_TH42C.csv`. Cada puerto tiene su propio buffer de lote (~15 filas) y su propio timestamp/acumulador, de modo que dos unidades del mismo modelo en puertos distintos no se mezclan.

- **Cálculo en 42C:** El analizador entrega `NO` y `NOx`; `NO2` se calcula internamente como `NOx - NO`. Si por ruido de cero `NOx < NO` ligeramente, acotar `NO2 >= 0.0f` cuando esté dentro del margen de tolerancia.

## 3. Unidades y Validación
- **Unidades esperadas:** `ppb` (estándar en 42C/43C/49C/49I) y `ppm` (frecuente en analizadores de CO 48C/48I; convertir `1 ppm = 1000 ppb` o registrar la unidad real según corresponda).
- **Validación numérica:** Rechazar `NaN`, infinitos (`±FLT_MAX`) y tokens no numéricos.
- **Rangos físicos con tolerancia de ruido de cero:**
  - `43C` (`SO2`, ppb): `-10.0` a `10000.0`
  - `42C` (`NO`, `NO2`, `NOX`, ppb): `-10.0` a `10000.0`
  - `48C` / `48I` (`CO`, ppb): `-500.0` a `100000.0` (equiv. `-0.5` a `100.0` ppm)
  - `49C` / `49I` (`O3`, ppb): `-5.0` a `1000.0`
