# Reglas y Flujo Hardware-in-the-Loop — Proyecto DATALOGGER (STM32H563ZI)

## Arquitectura y Seguridad de Código
- **MCU:** STM32H563ZITx (Nucleo-H563ZI).
- **Código generado por CubeMX:** Nunca edites fuera de los bloques `/* USER CODE BEGIN ... */` y `/* USER CODE END ... */` en `Core/Src/main.c`, `stm32h5xx_it.c` o `stm32h5xx_hal_msp.c`.
- **Cero asignación dinámica:** Prohibido usar `malloc`/`calloc` en drivers (`PortManager`, `ThermoDriver`, `sd_spi`, `storage`).

## Comandos de Compilación, Flasheo y Debug en Hardware
Usa siempre el script `tools/hil_loop.ps1` en lugar de invocar herramientas GUI:
- **Simulador Thermo persistente (dejar corriendo):** `python ZProbe/Thermo.py` (iniciar una sola vez en segundo plano / daemon y **no** se cierra ni se reinicia entre pruebas, para simular un sensor real y evitar `PermissionError(13)` en `COM5` por reinicio del adaptador USB-RS232).
- **Solo compilar:** `powershell -ExecutionPolicy Bypass -File tools/hil_loop.ps1 -Action build`
- **Compilar, flashear y leer logs:** `powershell -ExecutionPolicy Bypass -File tools/hil_loop.ps1 -Action run -ListenSeconds 12`
  - `-Action run` **no** inicia ni detiene `Thermo.py` si ya está corriendo: solo compila, flashea y escucha `COM3`.
  - Excepción: si detecta que `Thermo.py` **no** está iniciado, lo arranca una vez como daemon y lo deja vivo. Nunca lo detiene.
- **Escuchar telemetría sin compilar ni flashear (pruebas en caliente):** `powershell -ExecutionPolicy Bypass -File tools/hil_loop.ps1 -Action monitor -ListenSeconds 60`
  - Añade `-LogFile ruta.log` para duplicar la captura con marcas de tiempo.
- **Capturar backtrace en HardFault / Error_Handler:** `powershell -ExecutionPolicy Bypass -File tools/hil_loop.ps1 -Action debug-crash`

## Protocolo al Depurar Fallos
1. Antes de editar código, corre `-Action run` para reproducir el síntoma en logs reales.
2. Si el firmware se cuelga o entra en `Error_Handler`, ejecuta `-Action debug-crash` para inspeccionar el `backtrace` y variables de estado (`hspi1.State`, `thermoStorageRetryCount`, estados de `PortManager`).
3. Aplica el parche mínimo, recompila y vuelve a ejecutar `-Action run` para verificar que el error desapareció.

## Protocolo de Pruebas en Caliente (SD)
- El operador humano es quien inserta, extrae la microSD y pulsa el botón USER (azul) de la Nucleo; el agente solo observa telemetría y ordena cada acción.
- Antes de retirar la tarjeta, el firmware debe haber desmontado la SD: espera `[SD] Safe to remove (unmounted)` (solo ocurre en pausa con la cola de CSV vacía).
- **Escritura en lote por puerto:** cada sensor tiene su fichero `P<puerto>_<modelo>.csv` (p. ej. `P5_TH42C.csv`) y su propio buffer en RAM. En RUN solo se abre la SD al llenar el buffer del puerto (`THERMO_CSV_BUFFER_ROWS` = 15 filas, ~15 min). Es normal ver `[THERMO] queued port=P5 ... q=1..14` sin `written`; al llegar al umbral aparece `[THERMO] written P5_TH42C.csv rows=15 bytes=... total=...`. Al pausar se vuelca de inmediato todo lo pendiente (`rows=N`) antes del desmontaje.
- Durante la prueba se valida en `COM3`:
  - `[THERMO] queued port=P5 model=1 q=N` / `[THERMO] written P5_TH42C.csv rows=N` para el almacenamiento.
  - `[THERMO] SD removed (pending=N)` (watchdog CMD58 cada 5 s), `[THERMO] SD not present (retry=N)` y `[THERMO] header err` / `write err` ante extracción en caliente.
  - `[STATE] PAUSE -> RUN (remount OK)` y ausencia de bloques de más de ~1 s al reinsertar.
  - `[SD] Auto-pause (queue full)` si el buffer de un puerto (15 filas) se llena con la SD ausente.
- Nunca desconectes la alimentación ni reinicies `Thermo.py` durante la prueba.
