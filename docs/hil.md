# Validación Hardware-in-the-Loop (HIL)

Guía de pruebas en campo real con el firmware **DATALOGGER** sobre NUCLEO-H563ZI.

---

## 1. Estado actual del firmware

- **Arquitectura:** bare-metal, sin RTOS.
- **Conectividad validada:** 5 UART RS-232 + `PORT_485` (`LPUART1`, pendiente de prueba física con USB-RS485), microSD, RTC DS3231.
- **Sensores validados en HIL:** Thermo 42C (`COM5`), Met One BAM-1020 (`COM9`), Partisol 2025 (`COM9`, streaming).
- **Hardware usado:** NUCLEO-H563ZI, adaptador USB-RS232 (`CH340` en `COM9`), microSD en slot SPI1.

> El firmware está listo para pruebas continuas en laboratorio y campo. Los logs
> a continuación capturan el comportamiento normal y los escenarios de fallo.

---

## 2. Scripts de automatización

Todos los scripts están en `tools/hil_loop.ps1`. Se ejecutan desde PowerShell con
`ExecutionPolicy Bypass`.

### 2.1 Compilar

```powershell
powershell -ExecutionPolicy Bypass -File tools/hil_loop.ps1 -Action build
```

Resultado esperado:
```
Finished building target: DATALOGGER.elf
   text    data      bss    dec    hex    filename
15:23:35 Build Finished. 0 errors, 0 warnings. (took 3s.12ms)
```

### 2.2 Compilar, flashear y escuchar telemetría

```powershell
powershell -ExecutionPolicy Bypass -File tools/hil_loop.ps1 -Action run -ListenSeconds 15
```

- Compila, flashear con STM32CubeProgrammer y abre la consola `COM3` a 115200 8N1.
- `Thermo.py` se inicia automáticamente si no está corriendo (única vez; nunca se detiene).
- Se muestra telemetría en tiempo real y se guarda `hil_baseline.log`.

### 2.3 Monitoreo en caliente (sin recompilar)

```powershell
powershell -ExecutionPolicy Bypass -File tools/hil_loop.ps1 -Action monitor -ListenSeconds 60 -LogFile session.log
```

- Solo captura por `COM3` durante el tiempo indicado.
- Añade `-LogFile ruta.log` para duplicar la captura con marcas de tiempo.
- Útil para validar extracción en caliente, auto-pause y reanudación sin tocar el firmware.

### 2.4 Depurar fallos (HardFault / Error_Handler)

```powershell
powershell -ExecutionPolicy Bypass -File tools/hil_loop.ps1 -Action debug-crash
```

- Captura backtrace y variables de estado (`hspi1.State`, `thermoStorageRetryCount`,
  estados de `PortManager`) al entrar en `Error_Handler`.

---

## 3. Pruebas en caliente (SD) — Checklist oficial

### 3.1 Escritura en lote automática (RUN)

| Paso | Acción esperada | Log esperado |
| :--- | :--- | :--- |
| 1 | Arranque en RUN (HIL_AUTO_START=1) | `[BOOT] SD=1 ...` |
| 2 | Muestreo continuo, sin escrituras intermedias | `[THERMO] queued port=P5 model=1 q=1..14` sin `written` |
| 3 | Al llenar el lote (15 filas ≈ 15 min) | `[SECURITY] queued file=P5_TH42C.csv pending=15` / `[SECURITY] drained rows=15 files=1 bytes=735 total=15` |
| 4 | Contador reinicia | Nuevas filas empiezan en `q=1` | 

### 3.2 Pausa y desmontaje

| Paso | Acción esperada | Log esperado |
| :--- | :--- | :--- |
| 1 | Pulso botón USER (RUN → PAUSE) | `[STATE] RUN -> PAUSE` |
| 2 | Volcado inmediato de filas pendientes | `[SECURITY] ForceFlushAllDrivers called for N drivers`<br>`[SECURITY] drained rows=N files=1 bytes=X total=T` |
| 3 | Desmontaje seguro de la SD | `[SD] Safe to remove (unmounted)` (aprox. 10 ms después) |
| 4 | Extraer la tarjeta físicamente | Sin corrupción; al reinsertar el firmware la detecta y vuelve a montar |

### 3.3 Reanudación

| Paso | Acción esperada | Log esperado |
| :--- | :--- | :--- |
| 1 | Pulso botón USER (PAUSE → RUN) | `[STATE] PAUSE -> RUN (remount OK)` |
| 2 | El firmware vuelve a escribir en el mismo fichero | `q=1` vuelve a aparecer; cabecera revalidada |
| 3 | `valid_pct` puede bajar (< 1.000) por ventana partida | Comportamiento esperado; refleja cobertura real |

### 3.4 Extracción en caliente sin pausa

| Paso | Acción esperada | Log esperado |
| :--- | :--- | :--- |
| 1 | SD retirada mientras adquiere en RUN | `[THERMO] SD not present (retry=N)` cada 5 s (watchdog CMD58) |
| 2 | Después de 3 reintentos rápidos (3 s) | Sondeo de recuperación cada 5 s |
| 3 | SD reinsertada | Detected; re-mount automático; reanudación de escritura |
| 4 | Si la SD se mantiene ausente | `SD` LED rojo; al reinsertar, `[STATE] PAUSE -> RUN (remount OK)` |

---

## 4. Evidencias de referencia

### 4.1 Log de lote automático (`hil_batch_auto.log`)

Fragmento típico:

```text
[   30.090] [PORT5] RX cmd=0 len=28
[   30.094] [THERMO] sample port=P5 model=1 gas=no val=7.748
...
[   64.787] [THERMO] queued port=P5 model=1 q=1 line=...
...
[  814.188] [THERMO] queued port=P5 model=1 q=15 line=2026-12-03 16:07:48,3.690,3.423,5.493,ppb,1.000
[  814.330] [SECURITY] queued file=P5_TH42C.csv pending=15 / [SECURITY] drained rows=15 files=1 bytes=735 total=15
```

### 4.2 Log de pausa (`hil_batch_pause.log`)

Fragmento típico:

```text
[   25.193] [THERMO] queued port=P5 model=1 q=3 ...
[   25.293] [STATE] RUN -> PAUSE
[   25.371] [SECURITY] ForceFlushAllDrivers called for 5 drivers
[   25.380] [SECURITY] drained rows=3 files=1 bytes=147 total=18
[   25.380] [SD] Safe to remove (unmounted)
[   58.077] [STATE] PAUSE -> RUN (remount OK)
```

### 4.3 Post-remontaje

```text
[  118.048] [THERMO] queued port=P5 model=1 q=1 line=2026-12-03 16:12:23,3.711,2.589,4.991,ppb,1.000
[  178.646] [THERMO] queued port=P5 model=1 q=2 ... ppb,0.917
```

> `valid_pct = 0.917` refleja que la ventana quedó partida por la pausa; muestra con
> honestidad la cobertura, no un error.

---

## 5. Flujo de validación en laboratorio

1. **Flasear** el firmware sobre la NUCLEO-H563ZI.
2. **Arrancar** `Thermo.py` (simulador) y verificar que el puerto COM5 aparece.
3. **Ejecutar** `run` (15 s): confirmar muestras `port=P5`.
4. **Ejecutar** `monitor 600` (10 min): ver el lote llenarse y volcarse automáticamente.
5. **Pulsar USER**: validar RUN → PAUSE → volcado → desmontaje.
6. **Pulsar USER nuevamente**: validar PAUSE → RUN → remontaje.
7. **Extraer SD** en caliente: validar `SD not present (retry=N)` y recuperación.
8. **Reinsertar SD**: validar re-mount y reanudación.

> Cada paso deja huella en `hil_*.log`. Los logs se encuentran en `.gitignore` pero se
> conservan en el workspace para referencia.

---

## 6. Consejos de depuración

| Síntoma | Causa probable | Acción |
| :--- | :--- | :--- |
| `Error_Handler` / HardFault | Corrupción de pila, uso no permitido de DMA | Ejecutar `-Action debug-crash`; inspeccionar `hspi1.State`, `thermoStorageRetryCount`. |
| Sin muestras en COM3 | `Thermo.py` no corriendo o puerto wrong | Verificar `$THERMO_COM = "COM5"` en `hil_loop.ps1`. |
| `q=1..9` sin `written` | Normal en RUN; el lote aún no llena | Esperar a que llene 15 filas (~15 min) o forzar pausa. |
| `SD removed (pending=N)` | SD retirada en RUN | El firmware sigue intentando reintentos cada 5 s; si se reinserta, se reanuda. |
| `SD not present (retry=N)` | SD ausente prolongadamente | El LED rojo se enciende; al reinsertar, se remounta automáticamente. |
| `written ... rows=N` inesperado | Pausa manual o buffer lleno | Comprobar pulsaciones de USER y estado de LEDs. |


---

## 5. Simuladores Adicionales y Self-Tests Offline

```powershell
# BAM-1020 (self-test offline 8/8 y simulación serial en COM9)
python ZProbe/BAM1020.py --self-test
python ZProbe/BAM1020.py --port COM9 --baudrate 19200

# Partisol 2025 (streaming RealTime cada 2 s)
python ZProbe/Partisol.py --self-test
python ZProbe/Partisol.py --port COM9 --baudrate 9600 --interval 2

# Thermo / API con filtrado multi-drop (silencia IDs ajenos)
python ZProbe/Thermo.py --id 43 --multi-drop --self-test
python ZProbe/API.py --id 123 --multi-drop --self-test

# Simulador Ethernet TCP/UDP para PORT_ETH (modos echo, thermo, api)
python ZProbe/EthSensorSim.py --self-test
python ZProbe/EthSensorSim.py --proto tcp --host 0.0.0.0 --port 5000 --mode thermo
```
