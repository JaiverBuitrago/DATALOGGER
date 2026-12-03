<div align="center">

# DATALOGGER

**Registro continuo de datos ambientales multicanal sobre STM32H563**

Firmware bare-metal para adquisición RS-232, promediado temporal y almacenamiento CSV en microSD.

[![MCU](https://img.shields.io/badge/MCU-STM32H563ZITx-03234B)](https://www.st.com/en/microcontrollers-microprocessors/stm32h563zi.html)
[![Core](https://img.shields.io/badge/Cortex--M33-64%20MHz-1F6FEB)](https://www.st.com/en/microcontrollers-microprocessors/stm32h563zi.html)
[![RTOS](https://img.shields.io/badge/RTOS-bare--metal-6E7781)](#principios-de-diseño)
[![C](https://img.shields.io/badge/Lenguaje-C11-00599C?logo=c&logoColor=white)](#)
[![IDE](https://img.shields.io/badge/IDE-STM32CubeIDE%202.1.1-0B5FA5)](https://www.st.com/en/development-tools/stm32cubeide.html)
[![Storage](https://img.shields.io/badge/Storage-FatFs%20%2B%20microSD-2EA043)](#almacenamiento)
[![Estado](https://img.shields.io/badge/Estado-HIL%20validado-brightgreen)](#validación-en-hardware)

</div>

---

## Descripción general

**DATALOGGER** es el firmware de un registrador de datos de campo pensado para operar de forma
continua sobre una placa **NUCLEO-H563ZI**. El sistema consulta analizadores y sensores por puertos
serie, valida y promedia las muestras, y las registra en una microSD con marca de tiempo real
obtenida de un RTC **DS3231**.

El diseño prioriza la **robustez en campo**: comunicación no bloqueante con DMA, memoria estática,
recuperación automática de la tarjeta SD y un protocolo de operación seguro (RUN/PAUSE) que permite
retirar la tarjeta sin corromper datos.

> Estado actual: 5 canales UART de adquisición disponibles en firmware, con el
> **Thermo 42C** habilitado en `PORT_5` y validado en hardware. El resto de conectividad
> (RS-485, USB, Ethernet, SDI-12, Bluetooth) forma parte de la proyección del producto.

---

## Arquitectura en un vistazo

```mermaid
flowchart LR
    subgraph FIELD["Sensores de campo"]
        T42C["Thermo 42C<br/>NO · NO2 · NOx"]
        FUT["RS-232 / RS-485 / SDI-12<br/>(proyección)"]
    end

    subgraph MCU["STM32H563ZI · 64 MHz"]
        APP["main.c<br/>máquina RUN / PAUSE"]
        PM["PortManager<br/>UART + GPDMA"]
        DRV["ThermoDriver<br/>promedio 60 s + lote CSV"]
        ST["Storage<br/>FatFs"]
        RTC["RTC Service<br/>DS3231 · I2C1"]
    end

    SD[("microSD<br/>SPI1")]
    PC["PC · COM3<br/>115200 8N1"]

    T42C -->|"RS-232 · 9600 8N1"| PM
    FUT -.-> PM
    APP --> PM
    RTC --> DRV
    PM -->|"muestras"| DRV
    DRV -->|"P5_TH42C.csv"| ST
    ST --> SD
    MCU -->|"telemetría"| PC
```

| Capa | Responsabilidad |
| :--- | :--- |
| `main.c` | Arranque, estado RUN/PAUSE, LEDs, orquestación del `while(1)` |
| `PortManager` | Transporte UART + DMA, planificación de comandos, buffers ping-pong |
| Drivers de sensor | Protocolo, parsing, validación y promediado de cada familia |
| `Storage` | FatFs, montaje/desmontaje, escritura atómica por lote |
| `RTC Service` | Hora real cacheada del DS3231, resincronización horaria |

Documentación detallada: **[Arquitectura](docs/architecture.md)** ·
**[PortManager](docs/port-manager.md)** · **[Drivers](docs/drivers.md)** ·
**[HIL](docs/hil.md)** · **[Roadmap](docs/roadmap.md)**

---

## Características

### Adquisición
- **5 puertos UART** con recepción por DMA y detección de fin de trama por *UART IDLE*.
- Planificación independiente **por comando** (periodo y timeout propios).
- Buffers **ping-pong** por comando: sin copias innecesarias ni asignación dinámica.
- Familia Thermo soportada: **42C, 43C, 48C, 48I, 49C y 49I**.

### Procesamiento
- Muestreo cada **5 s**, promedio por ventana de **60 s**.
- Validación por rango físico y tolerancia de ruido de cero.
- Métrica **`valid_pct`** que refleja la cobertura real de cada ventana.
- Cálculo de **NO₂ = NOx − NO** en el Thermo 42C.

### Registro
- Un fichero CSV **por puerto y modelo**: `P5_TH42C.csv`.
- Escritura en lote de **15 filas** (~15 min): una sola apertura/escritura/cierre.
- Volcado inmediato al pausar, antes del desmontaje seguro de la tarjeta.
- Watchdog de presencia de SD y **auto-pausa** si el buffer se llena sin tarjeta.

### Operación
- Botón **USER** para alternar RUN/PAUSE; LEDs verde/amarillo/rojo de estado.
- RTC **DS3231** con caché en RAM y resincronización cada hora.
- Registro de eventos y diagnóstico por consola (`COM3`, 115200 8N1).

---

## Hardware

| Elemento | Detalle |
| :--- | :--- |
| **MCU** | STM32H563ZITx · Cortex-M33 · 64 MHz · 2 MB Flash · 640 KB RAM |
| **Placa** | NUCLEO-H563ZI |
| **Puertos de adquisición** | `PORT_1`→UART4 · `PORT_2`→UART5 · `PORT_3`→USART6 · `PORT_4`→UART7 · `PORT_5`→UART9 |
| **Consola** | USART3 vía ST-LINK Virtual COM Port · 115200 8N1 |
| **Almacenamiento** | microSD por SPI1 + GPDMA · FatFs |
| **RTC** | DS3231 por I2C1 |
| **Interfaz de usuario** | Botón USER (EXTI) · LEDs verde, amarillo y rojo |

> `PORT_5` es el puerto habilitado por defecto en `Core/Src/main.c` (`portConfiguration[]`).
> Los puertos `PORT_1`…`PORT_4` quedan libres para nuevos sensores.

---

## Estructura del repositorio

```text
DATALOGGER/
├── Core/
│   ├── Inc/                  Cabeceras de aplicación, HAL MSP y PortManager
│   └── Src/
│       ├── main.c            Arranque, RUN/PAUSE, LEDs y bucle principal
│       ├── PortManager.c     Transporte UART + GPDMA y planificación
│       └── ...
├── Drivers/
│   ├── RTC_I2C/              DS3231 + servicio de hora cacheada
│   ├── SD_SPI/               Driver de bajo nivel de la microSD
│   ├── STORAGE/              FatFs, montaje y API de ficheros
│   ├── Sensors/
│   │   ├── Inc/              SensorDriver.h, ThermoDriver.h
│   │   └── Src/              ThermoDriver.c
│   ├── BSP/                  Soporte de la NUCLEO-H563ZI
│   ├── FatFs/                Sistema de ficheros
│   └── STM32H5xx_HAL_Driver/ HAL de ST
├── ZProbe/
│   └── Thermo.py             Simulador persistente del analizador (COM5)
├── tools/
│   ├── hil_loop.ps1          Build, flash, monitor y captura de fallos
│   └── serial_monitor.py     Captura de COM3 con marcas de tiempo
├── docs/                     Documentación técnica
├── DATALOGGER.ioc            Proyecto CubeMX
└── STM32H563ZITX_FLASH.ld    Enlazador
```

---

## Puesta en marcha

### Requisitos

- **STM32CubeIDE 2.1.1** (toolchain GNU Arm 14.3) y STM32CubeProgrammer.
- **Python 3** con `pyserial` para el simulador y el monitor serie.
- Adaptador **USB-RS232** para el sensor o el simulador.

### Compilar y flashear

```powershell
# Compilar
powershell -ExecutionPolicy Bypass -File tools/hil_loop.ps1 -Action build

# Compilar, flashear y escuchar telemetría 15 s
powershell -ExecutionPolicy Bypass -File tools/hil_loop.ps1 -Action run -ListenSeconds 15
```

### Operación en caliente

```powershell
# Solo escuchar COM3 (sin recompilar ni flashear)
powershell -ExecutionPolicy Bypass -File tools/hil_loop.ps1 -Action monitor -ListenSeconds 60 -LogFile session.log
```

### Simulador de sensor

```powershell
# Dejar corriendo en segundo plano; no reiniciar durante una prueba
python ZProbe/Thermo.py
```

El simulador escucha en `COM5` y responde a los comandos de los modelos Thermo soportados.
El protocolo completo está en **[docs/drivers.md](docs/drivers.md)**.

---

## Formato de datos

Cada puerto y modelo genera su propio fichero:

```text
P5_TH42C.csv
timestamp,NO,NO2,NOX,unit,valid_pct
2026-12-03 15:53:41,4.386,2.307,4.937,ppb,1.000
2026-12-03 15:54:41,5.294,0.619,2.943,ppb,1.000
```

| Columna | Descripción |
| :--- | :--- |
| `timestamp` | Fecha y hora real del cierre de ventana (`YYYY-MM-DD HH:MM:SS`) |
| gas(es) | Promedio de la ventana de 60 s en `ppb` |
| `unit` | Unidad de la medida |
| `valid_pct` | Fracción de muestras válidas de la ventana (`0.000`–`1.000`) |

---

## Validación en hardware

El proyecto se valida con un bucle **Hardware-in-the-Loop** documentado en
**[docs/hil.md](docs/hil.md)**:

| Prueba | Evidencia esperada |
| :--- | :--- |
| Lote automático | `[THERMO] written P5_TH42C.csv rows=15 bytes=735 total=15` |
| Pausa + volcado | `[STATE] RUN -> PAUSE` → `written ... rows=N` → `[SD] Safe to remove (unmounted)` |
| Reanudación | `[STATE] PAUSE -> RUN (remount OK)` |
| Extracción en caliente | `[THERMO] SD removed (pending=N)` y recuperación al reinsertar |

---

## Conectividad objetivo

| Interfaz | Estado | Notas |
| :--- | :---: | :--- |
| 5 × RS-232 | ✅ | 5 UART con DMA; `PORT_5` validado con Thermo 42C |
| microSD | ✅ | SPI1 + FatFs, hot-plug seguro |
| RTC | ✅ | DS3231 por I2C |
| 1 × RS-485 | 🚧 | Transceptor externo + control de dirección |
| 1 × USB | 🚧 | Device CDC/MSC sobre USB FS |
| 1 × Ethernet | 🚧 | MAC + PHY externo, pila LwIP |
| 1 × SDI-12 | 🚧 | Interfaz single-wire a 1200 baudios |
| Bluetooth | 🚧 | Módulo externo UART/SPI |
| WiFi / LoRa | 🔭 | Expansión por SPI/UART |
| Sensores analógicos | 🔭 | Expansión por ADC |

Detalle y fases en **[docs/roadmap.md](docs/roadmap.md)**.

---

## Principios de diseño

- **Bare-metal, sin RTOS:** `while(1)` cooperativo; las ISR solo señalizan.
- **Cero asignación dinámica:** todos los buffers son estáticos y acotados.
- **Diseñar para el caso real:** se añade complejidad solo cuando una limitación medida lo exige.
- **Código CubeMX intocable:** los cambios viven dentro de los bloques `USER CODE`.
- **Operación segura:** la SD solo se desmonta cuando no quedan datos pendientes.

---

## Licencia y créditos

El código generado por STM32CubeMX se rige por los términos de STMicroelectronics incluidos con
el paquete. El código de aplicación de este repositorio no declara todavía una licencia de
distribución; consulta con el autor antes de reutilizarlo fuera del proyecto.

Desarrollado para el monitoreo ambiental continuo con analizadores Thermo Scientific y sensores
de campo.
