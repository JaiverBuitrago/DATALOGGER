<div align="center">

# DATALOGGER

**Sistema de adquisición ambiental multi-sensor y multi-transporte sobre STM32H563**

Firmware **bare-metal** de grado industrial (sin RTOS y sin asignación dinámica) para adquisición simultánea por **RS-232, RS-485, USB Host CDC-ACM y Ethernet**, con enlace inalámbrico **ESP32-S3 (WiFi + BLE por SPI4)**, promediado temporal, cola de resiliencia `DataSecurity` y almacenamiento CSV en microSD.

[![MCU](https://img.shields.io/badge/MCU-STM32H563ZITx-03234B)](https://www.st.com/en/microcontrollers-microprocessors/stm32h563zi.html)
[![Core](https://img.shields.io/badge/Cortex--M33-64%20MHz-1F6FEB)](https://www.st.com/en/microcontrollers-microprocessors/stm32h563zi.html)
[![RTOS](https://img.shields.io/badge/RTOS-Bare--Metal%20(Cero%20malloc)-6E7781)](#5-principios-de-diseño)
[![Transport](https://img.shields.io/badge/Transporte-RS232%20%7C%20RS485%20%7C%20USB%20%7C%20ETH%20%7C%20ESP32--S3-0969DA)](#2-alcances-y-arquitectura)
[![Storage](https://img.shields.io/badge/Storage-FatFs%20%2B%20DataSecurity-2EA043)](#3-logros-actuales)
[![Estado](https://img.shields.io/badge/Estado-HIL%20Validado-brightgreen)](#3-logros-actuales)

</div>

---

## 1. Resumen y Objetivo del Proyecto

**DATALOGGER** es el firmware embebido de un registrador de datos ambientales diseñado para operar de forma continua sobre la placa **NUCLEO-H563ZI (STM32H563ZITx)**.

### Objetivo
Centralizar la lectura periódica y por streaming de múltiples analizadores de calidad del aire y sensores meteorológicos sobre distintos medios físicos, aplicando validación de rangos, promediado temporal y almacenamiento seguro en tarjeta microSD con marca de tiempo real (**DS3231**), garantizando **cero pérdida de datos** ante extracciones en caliente o fallos de comunicación.

### Pilares de diseño
- **100 % Bare-Metal Cooperativo:** bucle `while(1)` determinista sin RTOS; las interrupciones y DMA solo señalizan banderas.
- **Memoria 100 % Estática:** cero `malloc` / `calloc` / `free` en drivers, transporte y almacenamiento (`~531 KiB` de RAM libre tras reservar `16 KB` de pila).
- **Arquitectura Agnóstica:** `PortManager` desacopla el transporte (`PortTransportOps_t`) del protocolo de cada sensor (`SensorDriver_t`).

---

## 2. Alcances y Arquitectura

El sistema soporta hasta **`TOTAL_PORTS = 10`** puertos lógicos de sensores sobre cuatro tecnologías de transporte cableado (orquestados desde `PortManager` y persistidos por `DataSecurity`), además de un coprocesador inalámbrico **ESP32-S3 (`SPI4` + `GPDMA2`)** para **WiFi y BLE** sin alterar los 10 slots de sensores:

```mermaid
flowchart LR
    subgraph SENSORS["Sensores y Analizadores"]
        RS232["5 × RS-232 (PORT_1..PORT_5)<br/>Thermo · API · Partisol · BAM-1020"]
        RS485["RS-485 Multi-Drop (PORT_485*)<br/>LPUART1 + DE/RE (PF12)"]
        USB["USB Host CDC-ACM (PORT_USB)<br/>USB_DRD_FS + USBX Standalone"]
        ETH["Ethernet TCP/UDP (PORT_ETH)<br/>HAL_ETH + LAN8742 + EthTransport"]
    end

    subgraph CORE["STM32H563ZI · Bare-Metal (64 MHz)"]
        APP["AppCore · AppConfig<br/>ConfigNvm V2 (Bank 2 A/B)"]
        PM["PortManager<br/>PortTransportOps_t · Ping-Pong RX"]
        DRV["Drivers (DriverCatalog)<br/>Thermo · API · Partisol · BAM1020"]
        SEC["DataSecurity<br/>Cola 160 filas · Coalescing · Backoff"]
        ALM["AlarmManager<br/>SD · RTC · Timeouts · Flags"]
        ESP_L["EspLink · EspLinkDispatch<br/>EspProtocol (256 B · CRC-16)"]
        RTC["RTC Service<br/>DS3231 (I2C1)"]
        ST["Storage<br/>FatFs (SPI1 + GPDMA)"]
        UI["OledUi · Ssd1315Oled<br/>UiButtons (4 GPIOs)"]
    end

    SD[("microSD<br/>P<n>_<MODELO>.csv")]
    PC["Consola CLI COM3<br/>115200 8N1"]
    OLED["OLED SSD1315 (I2C1)<br/>+ 4 Botones"]
    ESP["ESP32-S3 (esp32_link/)<br/>WiFi AP/STA · BLE GATT"]

    RS232 --> PM
    RS485 --> PM
    USB --> PM
    ETH --> PM
    APP <--> PM
    APP <--> ESP_L
    ESP_L <-->|"SPI4 + GPDMA2<br/>PE10..PE15"| ESP
    PM <--> DRV
    DRV --> ALM
    RTC --> DRV
    DRV --> SEC
    SEC --> ST --> SD
    CORE --> PC
    UI <--> OLED
```

### Mapa de Puertos e Interfaces (`PortManager` + Enlace Inalámbrico)

| Puerto / Enlace | Transporte / Periférico | Pines / DMA | Estado |
| :--- | :--- | :--- | :--- |
| `PORT_1` | RS-232 (`UART4`) | `PC10`/`PC11` · `GPDMA1_Ch0` | `false` *(configurable vía OLED/CLI + NVM)* |
| `PORT_2` | RS-232 (`UART5`) | `PC12`/`PD2` · `GPDMA1_Ch1` | `false` *(configurable vía OLED/CLI + NVM)* |
| `PORT_3` | RS-232 (`USART6`) | `PG14`/`PG9` · `GPDMA1_Ch2` | `false` *(configurable vía OLED/CLI + NVM)* |
| `PORT_4` | RS-232 (`UART7`) | `PF7`/`PF6` · `GPDMA1_Ch3` | `false` *(configurable vía OLED/CLI + NVM)* |
| `PORT_5` | RS-232 (`UART9`) | `PG1`/`PG0` · `GPDMA1_Ch6` | `false` *(configurable vía OLED/CLI + NVM)* |
| `PORT_485` *(+ `_2`, `_3`)* | RS-485 (`LPUART1`) | `PB6`/`PB7` + `PF12` (`DE`) · `GPDMA1_Ch7` | `false` *(base lista)* |
| `PORT_USB` | USB Host CDC-ACM (`USB_DRD_FS`) | `PA11`/`PA12` (`UX_STANDALONE`) | `false` *(base lista)* |
| `PORT_ETH` | Ethernet TCP/UDP (`HAL_ETH`) | RMII + PHY `LAN8742` | `false` *(base lista)* |
| `ESP32-S3` *(WiFi + BLE)* | `SPI4` Slave (`EspLink`) | `PE10`..`PE15` · `GPDMA2_Ch0/1` | **HIL validado** *(config independiente en `ConfigNvm` V2)* |

Documentación técnica detallada: **[Arquitectura](docs/architecture.md)** · **[PortManager](docs/port-manager.md)** · **[Drivers](docs/drivers.md)** · **[ESP32-S3 Link](docs/esp32-link.md)** · **[HIL](docs/hil.md)** · **[Roadmap](docs/roadmap.md)**

---

## 3. Logros Actuales

### A. Familias de Sensores Implementadas (`Drivers/Sensors/`)
- **Thermo Scientific Serie C/i (`ThermoDriver`):** 42C (`NO`/`NO2`/`NOx`), 43C (`SO2`), 48C/48I (`CO`), 49C/49I (`O3`), con muestreo cada 5 s, promedio por ventana de 60 s, métrica `valid_pct` e IDs configurables (`ThermoDriver_SetPortDeviceId`) para multi-drop.
- **Teledyne API (`APIDriver`):** 100A/100E, 200A/200E, 300E, 400A/400E, T300 y T400, con promediado y validación de ID de nodo configurable (`APIDriver_SetPortDeviceId`).
- **Partisol 2025 (`PartisolDriver`):** adquisición por streaming continuo (`continuous_rx = 1U`) de 12 canales PRC sin TX bloqueante — **validado en HIL**.
- **Met One BAM-1020 (`BAM1020Driver`):** Terminal Mode no bloqueante (`0x0D x 3` → `'*'`, consulta `'3\r'`), parsing `strtof`, re-handshake automático ante timeouts y volcado en pausa — **validado en HIL (3 ciclos `RUN/PAUSE/SD`)**.

### B. Persistencia y Seguridad de Datos (`DataSecurity` + `Storage`)
- **Cola única centralizada (`160` filas):** todos los drivers encolan en RAM mediante `DataSecurity_EnqueueCsv()` (con retorno `bool`).
- **Coalescing por fichero:** agrupa filas pendientes del mismo sensor en bloques de hasta `1152 B` para minimizar escrituras `f_open`/`f_write`/`f_close` en la microSD (`P<puerto>_<MODELO>.csv`).
- **Resiliencia ante extracción en caliente:** watchdog CMD58 cada 5 s, reintentos con backoff exponencial sin descartar filas, `ForceFlushAllDrivers()` al pausar y desmontaje seguro (`[SD] Safe to remove (unmounted)`).

### C. Infraestructura Multi-Transporte Lista (`PortTransportOps_t`)
- **RS-485 (`PORT_485*`):** control automático de dirección `DE`/`/RE` (`PF12`) en `USART_ISR_TC`, modo `RX_ONLY` para streaming y arbitraje multi-drop con guarda de `30 ms`.
- **USB Host CDC-ACM (`PORT_USB`):** pila `USBX UX_STANDALONE` con pool estático de 16 KB, ring buffers protegidos por `PRIMASK` y `SET_LINE_CODING` no bloqueante en EP0.
- **Ethernet (`PORT_ETH`):** `HAL_ETH` + `LAN8742` + mini-motor bare-metal `EthTransport` (IPv4, ARP, ICMP Echo/ping, UDP y TCP cliente) con recuperación automática ante `HAL_ETH_STATE_ERROR`.

### D. Configuración Dinámica, NVM, Alarmas, CLI y UI Local (`OLED + 4 Botones`)
- **Orquestación desacoplada (`AppCore` + `DriverCatalog` + `AppConfig`):** `main.c` mínimo; arranque seguro en `STOP`/`PAUSE` (`HIL_AUTO_START = 0`) hasta acción del usuario por botón o UI. Inicialización y `Tick()` selectivos mediante hooks genéricos solo para los drivers/transportes activos, con todos los puertos apagados por defecto.
- **Persistencia No Volátil (`ConfigNvm`):** almacenamiento A/B fail-safe en Flash Bank 2 (sectores `126`/`127`, `16 KB` reservados en el linker script) con CRC-32 software, migración retrocompatible V1 → V2 (puertos + red + wireless) y fallback automático a defaults.
- **Gestión de Alarmas (`AlarmManager`):** supervisión centralizada de alarmas generales (`SD_MISSING`, `SD_WRITE_ERR`, `QUEUE_FULL`, `RTC_INVALID`) y por puerto (timeouts de comunicación con auto-recuperación en el siguiente ciclo válido + decodificación interna de sensores: Thermo `flags` cada 30 s, Teledyne API `W` cada 30 s, BAM-1020 `status` `P,F,N,R,L,I,M,U,E` y Partisol `STATUS`).
- **UI Local (`Ssd1315Oled` + `UiButtons` + `OledUi`):** pantalla OLED `SSD1315` 128×64 compartiendo `I2C1` con `DS3231` (flush por página sucia) y 4 botones (`OK=PF13`, `BACK=PF14`, `HOME=PF15`, `NEXT=PE9` con pull-up interno y debounce `30 ms`). Home (`HH:MM`, `State: RUN/STOP`, `Alarms: OK` / `[!] <N>`, puertos activos, iconos row-0 WiFi `7×7` y BT `5×7` sin solapar títulos), menú jerárquico `ALARMS` (`SD`, `RTC`, `RS-232`, `RS-485`, `USB`, `ETH` con detalle por sensor), submenús `Config Ports` (`RS-232`, `RS-485`, `USB`, `ETH`, `WIRELESS`, `RTC [Apply]`), lista compacta de dispositivos wireless (`OK:Info` → detalle con IP/MAC/RSSI) y modal obligatorio `SAVE CHANGES?` (`>SAVE` / `>DISCARD`).
- **Consola CLI (`ConsoleCli`):** comandos por `USART3` (`COM3`) (`help`, `status`, `alarms`, `drivers`, `port list`, `port set`, `cfg save/load/reset`, `acq run/pause`, `wifi`, `ble`, `esplink status|reset|selftest`).

### E. Enlace Inalámbrico ESP32-S3 (`SPI4` + `WiFi` + `BLE`)
- **Transporte SPI bidireccional (`EspLink` + `EspLinkDispatch` + `EspProtocol`):** `SPI4` slave + `GPDMA2_Ch0/1` + handshake 2 fases (`PE10`/`PE15`), tramas fijas de `256 B` con CRC-16/CCITT-FALSE y secciones críticas `PRIMASK`.
- **Firmware ESP32-S3 (`esp32_link/`):** proyecto PlatformIO (`SPI2_HOST` master, partición `huge_app.csv`, `wireless_mgr.h/.cpp` sin heap, CLI serial en `COM11` y `test_protocol.py` `8/8 PASS`).
- **Sincronización y dispositivos (`0x20U` / `0x21U`):** control de WiFi (`AP`/`STA`/`AP_STA`) y BLE sin alterar `TOTAL_PORTS = 10U`, caché estático de hasta `8` clientes WiFi y `8` BLE, detección de enlace `OFFLINE` (> `3.5 s`) y recuperación automática tras reset — **validado en HIL (`COM3` + `COM11`, `0` errores)**.

### F. Ecosistema de Simulación y Pruebas HIL (`ZProbe/` + `tools/`)
- Simuladores Python con `--self-test` offline: `Thermo.py`, `API.py`, `Partisol.py`, `BAM1020.py` (`8/8 PASS`), `EthSensorSim.py` (TCP/UDP loopback) y `Esp32Sim.py`.
- Script unificado `tools/hil_loop.ps1` para compilación (`0 errors, 0 warnings`), flasheo SWD, monitoreo `COM3` y depuración `debug-crash`.
- Endurecimiento por auditoría completa: hallazgos P0, P1 y P2 corregidos y consolidados (`1b12625`, `4722b62`, `9ed54dc`).

---

## 4. Estructura del Repositorio y Puesta en Marcha

```text
DATALOGGER/
├── Core/
│   ├── Inc/                  main.h, AppCore.h, AppConfig.h, ConfigNvm.h, ConsoleCli.h, AlarmManager.h,
│   │                         OledUi.h, Ssd1315Oled.h, UiButtons.h, PortManager.h, UsbTransport.h, EthTransport.h,
│   │                         EspProtocol.h, EspLink.h, EspLinkDispatch.h
│   └── Src/                  main.c, AppCore.c, AppConfig.c, ConfigNvm.c, ConsoleCli.c, AlarmManager.c,
│                             OledUi.c, Ssd1315Oled.c, UiButtons.c, PortManager.c, UsbTransport.c, EthTransport.c,
│                             EspProtocol.c, EspLink.c, EspLinkDispatch.c
├── esp32_link/               Proyecto PlatformIO ESP32-S3 (SPI2 master, WiFi/BLE, CLI COM11, tests)
├── Drivers/
│   ├── Sensors/              SensorDriver.h, DriverCatalog, ThermoDriver, APIDriver, PartisolDriver, BAM1020Driver
│   ├── STORAGE/              data_security.c/.h, storage.c/.h
│   ├── SD_SPI/ · FatFs/      Driver microSD por SPI1 + sistema de archivos FAT
│   ├── RTC_I2C/              DS3231 + servicio de hora cacheada
│   └── BSP/ · STM32H5xx_HAL_Driver/
├── Middlewares/ST/usbx/      USBX Standalone (Host CDC-ACM)
├── ZProbe/                   Thermo.py, API.py, Partisol.py, BAM1020.py, EthSensorSim.py, Esp32Sim.py
├── tools/                    hil_loop.ps1, serial_monitor.py
└── docs/                     architecture.md, port-manager.md, drivers.md, esp32-link.md, hil.md, roadmap.md
```

### Comandos principales

```powershell
# Compilar firmware (STM32CubeIDE headless)
powershell -ExecutionPolicy Bypass -File tools/hil_loop.ps1 -Action build

# Compilar, flashear Nucleo-H563ZI y escuchar telemetría COM3
powershell -ExecutionPolicy Bypass -File tools/hil_loop.ps1 -Action run -ListenSeconds 25

# Monitorear COM3 en caliente sin recompilar
powershell -ExecutionPolicy Bypass -File tools/hil_loop.ps1 -Action monitor -ListenSeconds 60 -LogFile session.log

# Self-tests offline de simuladores
python ZProbe/BAM1020.py --self-test
python ZProbe/Thermo.py --id 43 --multi-drop --self-test
python ZProbe/API.py --id 123 --multi-drop --self-test
python ZProbe/Partisol.py --self-test
python ZProbe/EthSensorSim.py --self-test
```

---

## 5. Principios de Diseño y Créditos

- **Bare-metal determinista:** sin RTOS, sin `HAL_Delay()` en rutas de adquisición y sin asignación dinámica.
- **CubeMX-safe:** todas las extensiones viven dentro de bloques `/* USER CODE BEGIN ... */` y `/* USER CODE END ... */`.
- **Integridad de datos:** la tarjeta microSD solo se desmonta cuando la cola de `DataSecurity` queda vacía.

*El código generado por STM32CubeMX se rige por los términos de STMicroelectronics. Desarrollado para monitoreo ambiental continuo multi-sensor sobre STM32H563ZI.*
