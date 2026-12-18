# Contexto Maestro, Reglas y Flujo HIL — Proyecto DATALOGGER (STM32H563ZI)

Este archivo es la **fuente de contexto principal** del repositorio. Si una nueva conversación inicia sin historial previo, debe leer este documento completo junto con el último sprint para retomar el trabajo con continuidad exacta.

---

## 1. Protocolo de Continuidad entre Sesiones
1. **Leer el último sprint:** Antes de planificar o editar código, verifica si existe `.scrum/sprint.md` (sprint activo). Si no existe, lee el archivo más reciente en `.scrum/sprint-archive-*.md` (último completado: `.scrum/sprint-archive-2026-12-16-eth.md`) y `docs/roadmap.md`.
2. **Actualizar hitos:** Cada vez que se complete un sprint, hito técnico o cambio arquitectónico relevante, **agrega una entrada** en la sección **Hitos Completados** de este `GEMINI.md` con fecha/commit, resumen y archivo de sprint asociado.
3. **No duplicar ni romper lo validado:** Mantén intactos los puertos, drivers y reglas de `DataSecurity`/`PortManager` ya verificados salvo petición explícita.

---

## 2. Contexto General y Arquitectura del Proyecto
- **Objetivo:** Datalogger multipuerto bare-metal para analizadores ambientales y sensores meteorológicos/industriales sobre **STM32H563ZITx (`NUCLEO-H563ZI`)**, con almacenamiento seguro en microSD (`FatFs` + `DataSecurity`), sellado temporal por RTC (`DS3231`) y arquitectura desacoplada por transporte (`PortTransportOps_t`).
- **Modelo de ejecución:** Bare-metal cooperativo (`while(1)` sin RTOS / sin ThreadX), `HCLK = 64 MHz`, compilado con `arm-none-eabi-gcc --specs=nano.specs`.
- **Reglas estrictas de código:**
  - **Código generado por CubeMX:** Nunca edites fuera de los bloques `/* USER CODE BEGIN ... */` y `/* USER CODE END ... */` en `Core/Src/main.c`, `Core/Src/stm32h5xx_it.c` o `Core/Src/stm32h5xx_hal_msp.c`.
  - **Cero asignación dinámica:** Prohibido usar `malloc`/`calloc`/`free` en drivers y transportes (`PortManager`, `ThermoDriver`, `APIDriver`, `BAM1020Driver`, `PartisolDriver`, `UsbTransport`, `EthTransport`, `sd_spi`, `storage`, `DataSecurity`).
  - **Parsing numérico:** Usar `strtof` (no `sscanf("%f")` bajo `--specs=nano.specs`).
- **Memoria y Enlazador (`STM32H563ZITX_FLASH.ld` / build `1d1fe03`):**
  - Flash: `2048 KB` (`text = 198,100 B`).
  - RAM: `640 KB` (`bss = 94,040 B`, `data = 628 B`), `_Min_Heap_Size = 0x200` (512 B), `_Min_Stack_Size = 0x4000` (16,384 B) → **~531 KiB de RAM libres**.

### Puertos y Transportes (`Core/Src/main.c` → `portConfiguration[]` y `PortManager`)
`TOTAL_PORTS = 10U` en `PortManager` (`PORT_1..PORT_5`, `PORT_485`, `PORT_485_2`, `PORT_485_3`, `PORT_USB`, `PORT_ETH`) usando la interfaz `PortTransportOps_t`:
- `PORT_1`: `{PORT_1, false, NULL}` *(slot RS-232 de referencia)*
- `PORT_2`: `{PORT_2, true, &API400A_Driver}` *(RS-232 + GPDMA1)*
- `PORT_3`: `{PORT_3, true, &Thermo42C_Driver}` *(RS-232 + GPDMA1)*
- `PORT_4`: `{PORT_4, true, &Partisol2025_Driver}` *(RS-232 continuo 9600 8N1)*
- `PORT_5`: `{PORT_5, true, &BAM1020_Driver}` *(RS-232 + GPDMA1)*
- `PORT_485`: `{PORT_485, false, NULL}` *(base lista: `LPUART1` en `PB6`/`PB7` + `PF12` `RS485_DE` + `GPDMA1_Ch7`, half-duplex y multi-drop)*
- `PORT_USB`: `{PORT_USB, false, NULL}` *(base lista: `USB_DRD_FS` `PA11`/`PA12` + `HSI48`/`CRS` + `USBX UX_STANDALONE` pool estático 16 KB + `UsbTransport`)*
- `PORT_ETH`: `{PORT_ETH, false, NULL}` *(base lista: `HAL_ETH` RMII + `LAN8742` + `EthTransport` estático IPv4/ARP/ICMP/UDP/TCP-cliente)*

### Hardware y Periféricos de Banco
- **Consola / Telemetría:** `USART3` (ST-Link VCP en `COM3`, 115200 8N1).
- **Adaptador RS-232 de pruebas:** CH340 USB-RS232 en `COM9` (conectado físicamente al puerto bajo prueba; si aparece `WinError 31`, requiere desconectar/reconectar el USB físico).
- **Adaptador USB-RS485:** No disponible aún en banco (motivo por el cual `US-05` de RS-485 quedó `PENDIENTE`).
- **Periféricos libres relevantes para expansión:** `GPDMA2` (`Ch0..7`), `USART1`, `USART2`, `UART8`, `USART10`, `USART11`, `UART12`, `I2C2` (o compartir `I2C1` con `DS3231`), `SPI2..6`.

---

## 3. Estado Actual y Continuidad
- **Estado del repositorio:** Rama `master` sincronizada con `origin/master` en el commit `7742484`. Sin sprint activo en `.scrum/sprint.md`.
- **Último sprint ejecutado:** `.scrum/sprint-archive-2026-12-18-oled.md` (`Ssd1315Oled` en `I2C1`, `UiButtons` `OK=PF13/BACK=PF14/HOME=PF15/NEXT=PE9`, `OledUi` en inglés con Home `HH:MM` + `State: RUN/STOP`, `RS-232`/`RS-485`/`USB`/`ETH`/`RTC` + `[Apply]` y modal seguro `SAVE/DISCARD`; validado en hardware con `0 errors, 0 warnings`).
- **Pendiente de validación física:**
  - `US-05` del sprint RS-485 (`.scrum/sprint-archive-2026-12-16-rs485.md`): prueba física punto a punto / multi-drop en `PORT_485` cuando se disponga de adaptador USB-RS485 y transceptor MAX3485.
  - Pruebas físicas de `PORT_USB` (sensor CDC-ACM + hub 5V OTG) y `PORT_ETH` en red local con `ZProbe/EthSensorSim.py`.
- **Dirección acordada en conversación (pendiente de iniciar sprint si el usuario lo solicita):**
  - **Versión 1 rápida (en análisis):** Pantalla OLED I2C + 4 botones (`OK`, `Atrás`, `Arriba`, `Abajo`) para monitoreo/configuración local + módulo Bluetooth por UART, dejando para fases posteriores ESP32 (WiFi+BLE), GSM fijo, LoRa modular y migración a `STM32H563AG`.

---

## 4. Hitos Completados
| Fecha / Commit | Hito | Resumen | Sprint / Evidencia |
| :--- | :--- | :--- | :--- |
| `843f1cc` | Centralización `DataSecurity` y 5 puertos RS-232 | Cola CSV global (160 filas), coalescing por fichero (`1152 B`), hot-plug SD y auto-pause | Base consolidada en `master` |
| 2026-12-16 / `afe60bb` | Corrección y HIL completo de `BAM1020` | Ajuste de `BAM1020Driver`, `ZProbe/BAM1020.py`, `PortManager` y `DataSecurity_EnqueueCsv`; validado en HIL (`COM3` + `COM9`) con 3 ciclos `RUN/PAUSE/SD` | `.scrum/sprint-archive-2026-12-16.md` (`US-01..US-05 DONE`) |
| 2026-12-16 | Validación HIL `Partisol 2025` | Prueba de `Partisol2025_Driver` en `PORT_5` (`COM9`), fix de `write_timeout` en `ZProbe/Partisol.py`, streaming de 12 canales y drenaje a SD | Verificado en banco (`drained rows=15`) |
| 2026-12-16 / `f8f337e` | Puerto dedicado RS-485 (`PORT_485`) | `LPUART1` (`PB6`/`PB7`) + `PF12` (`RS485_DE`) + `GPDMA1_Ch7`, arbitraje multi-drop, IDs configurables `Thermo`/`API` y simuladores `ZProbe/Thermo.py` / `ZProbe/API.py` | `.scrum/sprint-archive-2026-12-16-rs485.md` (`US-01..US-04 DONE`, `US-05 PENDIENTE`) |
| 2026-12-16 / `63a6966` | Base USB Host CDC-ACM (`PORT_USB`) | `HAL_HCD` (`USB_DRD_FS`), `HSI48`+`CRS`, `USBX UX_STANDALONE` (pool 16 KB), `UsbTransport` no bloqueante y abstracción `PortTransportOps_t` | `.scrum/sprint-archive-2026-12-16-usb.md` (`US-01..US-04 DONE`) |
| 2026-12-16 / `1d1fe03` | Base Ethernet (`PORT_ETH`) | `HAL_ETH` RMII + `LAN8742` + `EthTransport` estático (IPv4/ARP/ICMP/UDP/TCP), `TOTAL_PORTS = 10U`, `ZProbe/EthSensorSim.py` y análisis de pila/RAM | `.scrum/sprint-archive-2026-12-16-eth.md` (`US-01..US-04 DONE`) |
| 2026-12-16 / `7742484` | Documentación y sincronización remota | Actualización de `README.md` (presentación en 5 partes), `docs/architecture.md`, `docs/port-manager.md`, `docs/drivers.md`, `docs/hil.md`, `docs/roadmap.md` y push a `origin/master` | `git push origin master` (`7742484`) |
| 2026-12-17 | Configuración dinámica, NVM y CLI previa a OLED | `AppCore` desacoplado (`Init`/`Tick` genéricos), `DriverCatalog`, `PartisolDriver` multi-puerto, `AppConfig` en RAM + `PortManager_ResetAll`/`DataSecurity_ClearDriverRefs`, `ConfigNvm` en Flash Bank 2 (`126`/`127`) y `ConsoleCli` en `COM3` | `.scrum/sprint-archive-2026-12-17-config.md` (`US-00..US-05 DONE`) |
| 2026-12-18 | Capa física OLED `SSD1315` + 4 botones | Driver `Ssd1315Oled` (`I2C1` compartido con `DS3231`), `UiButtons` (`PF13/PF14/PF15/PE9`), `OledUi` Home/Config Puertos/NodeID/NVM/Run-Stop con `OK` | `.scrum/sprint-archive-2026-12-18-oled.md` (`US-01..US-05 DONE`) |

---

## 5. Comandos de Compilación, Flasheo y Debug en Hardware
Usa siempre el script `tools/hil_loop.ps1` en lugar de invocar herramientas GUI:
- **Simulador Thermo persistente (dejar corriendo):** `python ZProbe/Thermo.py` (iniciar una sola vez en segundo plano / daemon y **no** se cierra ni se reinicia entre pruebas, para simular un sensor real y evitar `PermissionError(13)` en `COM5` por reinicio del adaptador USB-RS232).
- **Solo compilar:** `powershell -ExecutionPolicy Bypass -File tools/hil_loop.ps1 -Action build`
- **Compilar, flashear y leer logs:** `powershell -ExecutionPolicy Bypass -File tools/hil_loop.ps1 -Action run -ListenSeconds 12`
  - `-Action run` **no** inicia ni detiene `Thermo.py` si ya está corriendo: solo compila, flashea y escucha `COM3`.
  - Excepción: si detecta que `Thermo.py` **no** está iniciado, lo arranca una vez como daemon y lo deja vivo. Nunca lo detiene.
- **Escuchar telemetría sin compilar ni flashear (pruebas en caliente):** `powershell -ExecutionPolicy Bypass -File tools/hil_loop.ps1 -Action monitor -ListenSeconds 60`
  - Añade `-LogFile ruta.log` para duplicar la captura con marcas de tiempo.
- **Capturar backtrace en HardFault / Error_Handler:** `powershell -ExecutionPolicy Bypass -File tools/hil_loop.ps1 -Action debug-crash`

---

## 6. Protocolo al Depurar Fallos
1. Antes de editar código, corre `-Action run` para reproducir el síntoma en logs reales.
2. Si el firmware se cuelga o entra en `Error_Handler`, ejecuta `-Action debug-crash` para inspeccionar el `backtrace` y variables de estado (`hspi1.State`, `storageRetryCount`, `storageAlarmActive`, `dataSecurityQueue.count`, estados de `PortManager`).
3. Aplica el parche mínimo, recompila y vuelve a ejecutar `-Action run` para verificar que el error desapareció.

---

## 7. Protocolo de Pruebas en Caliente (SD)
- El operador humano es quien inserta, extrae la microSD y pulsa el botón USER (azul) de la Nucleo; el agente solo observa telemetría y ordena cada acción.
- Antes de retirar la tarjeta, el firmware debe haber desmontado la SD: espera `[SD] Safe to remove (unmounted)` (solo ocurre en pausa con la cola de CSV vacía).
- **Cola única centralizada (`DataSecurity`):** todos los drivers encolan sus filas en `data_security` (capacidad 160 filas). Cada sensor tiene su fichero `P<puerto>_<modelo>.csv` (p. ej. `P5_TH42C.csv`, `P1_API400A.csv`).
  - En RUN solo se escribe al alcanzar el umbral global de lote (`DATA_SECURITY_BATCH_THRESHOLD` = 15 filas, ~3 min con 5 sensores a 1 fila/min).
  - El drenaje hace **coalescing por fichero**: agrupa todas las filas pendientes del mismo fichero que caben en 1152 B y las escribe con un único `f_open`/`f_write`/`f_close`. Por eso el volcado típico de 15 filas aparece como `files=5` (uno por sensor) y no como 15 aperturas.
  - Es normal ver `[SECURITY] queued file=P5_TH42C.csv pending=1..14` sin `drained`; al llegar al umbral aparece `[SECURITY] drained rows=15 files=5 bytes=... pending=0 total=...`.
  - Al pausar (`[STATE] RUN -> PAUSE`) se cierra el promedio parcial (`[SECURITY] ForceFlushAllDrivers called for N drivers`) y se vuelca toda la cola con `flushAll=true` antes del desmontaje.
- Durante la prueba se valida en `COM3`:
  - `[SECURITY] queued file=P5_TH42C.csv pending=N` / `[SECURITY] drained rows=N files=N bytes=N pending=0 total=N` para el almacenamiento.
  - `[SECURITY] SD removed (pending=N rows in RAM)` (watchdog CMD58 cada 5 s), `[SECURITY] SD reinserted (pending=N rows)` al volver la tarjeta, y `[SECURITY] header err filename=...` / `[SECURITY] write err filename=... detail=N (retry=N pending=N)` ante extracción en caliente. Ante cualquier fallo la fila **no** se descarta: se reintenta con backoff (1 s hasta 3 intentos, luego cada 5 s) y `Storage_Remount()`.
  - `[STATE] PAUSE -> RUN (remount OK)` (con `DataSecurity_InvalidateHeaderCache()`) y ausencia de bloques de más de ~1 s al reinsertar.
  - `[SECURITY] Queue full (160 rows) -> forcing PAUSE` + `[SD] Auto-pause (queue full)` si la cola global se llena con la SD ausente.
  - `[SECURITY] SD ready again (queue empty)` cuando la tarjeta vuelve con la cola ya vacía (permite retirar la alarma `LED_RED` sin esperar al siguiente dato).
- Nunca desconectes la alimentación ni reinicies `Thermo.py` durante la prueba.
