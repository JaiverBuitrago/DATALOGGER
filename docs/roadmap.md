# Roadmap

Estado real de implementación y proyección de próximas fases del proyecto **DATALOGGER**.

---

## 1. Conectividad y Drivers Implementados

| Interfaz / Módulo | Estado | Detalle |
| :--- | :---: | :--- |
| 5 × RS-232 (UART + GPDMA1) | ✅ | `PORT_1..PORT_5` operativos; validados con Thermo, BAM-1020 y Partisol 2025 |
| microSD (`SPI1` + `FatFs` + `DataSecurity`) | ✅ | Cola centralizada 160 filas, coalescing por fichero, auto-pause y hot-plug |
| RTC `DS3231` (`I2C1`) | ✅ | Hora cacheada con resincronización horaria |
| Consola CLI `USART3` (ST-Link VCP) | ✅ | 115200 8N1 para telemetría, diagnóstico HIL, configuración (`ConsoleCli`), `alarms`, `wifi`/`ble` y `esplink` |
| Configuración Dinámica + NVM V2 | ✅ | `AppCore` (`HIL_AUTO_START=0`) + `DriverCatalog` + `AppConfig` (todos los puertos OFF por defecto) + `ConfigNvm` (Flash Bank 2 A/B con CRC-32 y migración V1→V2) |
| Gestión de Alarmas (`AlarmManager`) | ✅ | Alarmas generales (`SD`/`Queue`/`RTC`), timeouts por puerto con auto-recuperación y decodificación interna (Thermo `flags`, API `W`, BAM-1020 `status`, Partisol `STATUS`) |
| UI Local OLED `SSD1315` + 4 Botones | ✅ | `I2C1` compartido con `DS3231`, `PF13/PF14/PF15/PE9`, Home (`Alarms: OK/[!]`, iconos row-0 WiFi/BT), menú jerárquico `ALARMS`, `Config Ports` (`RS-232`/`RS-485`/`USB`/`ETH`/`WIRELESS`/`RTC`), lista + detalle de dispositivos wireless y modal `SAVE/DISCARD` |
| Enlace `ESP32-S3` (`SPI4` + `GPDMA2`) | ✅ | Protocolo binario 256 B con CRC-16, handshake 2 fases (`PE10`/`PE15`), proyecto PlatformIO `esp32_link/` y HIL validado (`COM3` + `COM11`, `0` errores) |
| Puertos Wireless (`WiFi` + `BLE`) | ✅ | `ConfigNvm` V2, comandos SPI `0x20U`/`0x21U`, `wireless_mgr` sin heap, caché de `8+8` dispositivos, detección `OFFLINE`/`ONLINE` y HIL validado |
| Auditoría de Robustez (P0/P1/P2) | ✅ | 35 hallazgos corregidos y consolidados (`1b12625`, `4722b62`, `9ed54dc`) |
| `PORT_485` (`LPUART1` + `PF12` + `GPDMA1_Ch7`) | 🟡 Base lista | Control `DE`/`/RE`, `RX_ONLY` y multi-drop (`Thermo`/`API`); pendiente prueba física con USB-RS485 (`US-05`) |
| `PORT_USB` (`USB_DRD_FS` Host CDC-ACM) | 🟡 Base lista | `USBX UX_STANDALONE` + `UsbTransport` + `PortTransportOps_t`; pendiente sensor USB + hub 5V OTG |
| `PORT_ETH` (`HAL_ETH` + `LAN8742` + `EthTransport`) | 🟡 Base lista | IPv4/ARP/ICMP/UDP/TCP estático + `ZProbe/EthSensorSim.py`; pendiente prueba en red física |

---

## 2. Próximas Fases

### Fase A — Validación HIL de los Nuevos Transportes
- **RS-485 (`US-05`):** validar `PORT_485` punto a punto y multi-drop (`Thermo.py` + `API.py`) con adaptador USB-RS485 y transceptor MAX3485.
- **USB Host CDC-ACM:** validar `PORT_USB` con sensor meteorológico USB (o puente CDC-ACM) usando hub 5V externo en `CN13`.
- **Ethernet:** validar `PORT_ETH` contra `ZProbe/EthSensorSim.py` y analizadores TCP/UDP en red local.

### Fase B — Expansión Adicional
- **SDI-12:** interfaz single-wire a 1200 baudios sobre UART/GPIO para sensores hidrológicos/meteorológicos.
- **Sensores analógicos (ADC):** canales internos del STM32H563.
- **Telemetría remota adicional (LoRa / GSM fijo):** envío de resúmenes o alertas fuera de cobertura WiFi/Ethernet.
- **Migración a `STM32H563AG`:** adaptación de pinout y BSP para la revisión final de hardware.
- **Modo bajo consumo (`WFI`):** dormir CPU entre eventos cuando la adquisición esté en reposo.

---

## 3. Filosofía del Roadmap

> **"Diseñar para el caso real conocido → medir → agregar complejidad solo si se justifica por evidencia."**

- Mantener arquitectura bare-metal y memoria estática mientras los márgenes de CPU, pila (`16 KB`) y RAM (`~531 KiB` libres) sigan holgados.
- Todo cambio nuevo se valida con `tools/hil_loop.ps1` y se refleja en `docs/` y `README.md`.
