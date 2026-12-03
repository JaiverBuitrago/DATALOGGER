---
name: stm32-hil-debug
description: Flujo Hardware-in-the-Loop (HIL) para compilar, flashear, capturar telemetría y depurar bloqueos en la Nucleo-H563ZI usando tools/hil_loop.ps1 y el simulador persistente ZProbe/Thermo.py.
---

# STM32 HIL Debug — DATALOGGER (Nucleo-H563ZI)

## 1. Simulador Persistente (`ZProbe/Thermo.py`)
- `ZProbe/Thermo.py` simula los analizadores Thermo en `COM5` (9600 bps, 8N1) y debe correr **de forma continua en segundo plano** (como un sensor físico encendido).
- **Nunca** detengas ni reinicies `Thermo.py` entre pruebas: abrir y cerrar repetidamente el adaptador USB-RS232 en Windows provoca `PermissionError(13)` en `COM5`.
- Si `Thermo.py` aún no está corriendo en `COM5`, lánzalo una sola vez como proceso independiente/daemon (`python ZProbe/Thermo.py`) y déjalo activo.
- `tools/hil_loop.ps1 -Action run` **no** inicia ni detiene `Thermo.py`; únicamente compila, flashea la placa y escucha `COM3` (115200 bps).

## 2. Validación de Telemetría en Hardware
Ejecuta `tools/hil_loop.ps1` desde la raíz del proyecto:
- **Solo compilar:**
  ```powershell
  powershell -ExecutionPolicy Bypass -File tools/hil_loop.ps1 -Action build
  ```
- **Validar ciclos de muestreo (5 s por ciclo, ~15 s):**
  ```powershell
  powershell -ExecutionPolicy Bypass -File tools/hil_loop.ps1 -Action run -ListenSeconds 15
  ```
  Verifica trazas `[PORT5] RX cmd=... len=...` y `[THERMO] sample model=... gas=... val=...`.
- **Validar cierre de minuto y escritura en SD (~65 s):**
  ```powershell
  powershell -ExecutionPolicy Bypass -File tools/hil_loop.ps1 -Action run -ListenSeconds 65
  ```
  Verifica el cierre de la ventana de 60 s (`[THERMO] queued port=P5 ... valid_pct=1.000`). La escritura en microSD solo aparece al llenar el buffer de 15 filas (`[THERMO] written P5_TH42C.csv rows=15 ...`) o al pausar.

## 3. Depuración de Bloqueos / HardFault
Ante cuelgues, `Error_Handler` o fallos de periféricos:
```powershell
powershell -ExecutionPolicy Bypass -File tools/hil_loop.ps1 -Action debug-crash
```
Conecta `ST-LINK_gdbserver.exe` + `arm-none-eabi-gdb.exe`, pone breakpoints en `HardFault_Handler` y `Error_Handler`, imprime `bt full` e inspecciona `sdReady`, `acquisitionActive` y `hspi1.State`.
