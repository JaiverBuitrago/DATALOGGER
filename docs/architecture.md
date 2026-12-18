# Arquitectura

Documento de referencia del firmware **DATALOGGER** sobre STM32H563ZI.

---

## 1. Vista general

El firmware es un sistema **bare-metal cooperativo**: no hay RTOS ni tareas con prioridad. El
trabajo se organiza en un `while(1)` que atiende eventos ya señalizados por interrupciones o DMA.
Toda la memoria es estática.

```mermaid
flowchart TB
    subgraph APP["Aplicación y Configuración"]
        MAIN["main.c<br/>Init CubeMX/HAL mínimo"]
        AC["AppCore · AppConfig · ConfigNvm<br/>RUN / PAUSE · NVM Bank 2 · LEDs"]
        UI["OledUi · Ssd1315Oled · UiButtons<br/>ConsoleCli (COM3)"]
    end

    subgraph SERVICES["Servicios"]
        PM["PortManager<br/>planificación + transporte"]
        RTCS["RTC Service<br/>hora cacheada"]
        STG["Storage<br/>FatFs + SD"]
    end

    subgraph DRIVERS["Drivers de sensor"]
        TH["ThermoDriver<br/>42C · 43C · 48C · 48I · 49C · 49I"]
        LB["LoopbackTestDriver<br/>pruebas de transporte"]
    end

    subgraph HAL["HAL / BSP"]
        UART["UART + GPDMA"]
        SPI["SPI1 + GPDMA"]
        I2C["I2C1"]
        GPIO["GPIO · EXTI · LEDs"]
    end

    MAIN --> AC
    AC --> PM
    AC --> STG
    AC --> RTCS
    AC --> UI
    PM --> TH
    PM --> LB
    TH --> STG
    UART --> PM
    SPI --> STG
    I2C --> RTCS
    I2C --> UI
    GPIO --> AC
```

### Separación de responsabilidades

| Componente | Sabe | No sabe |
| :--- | :--- | :--- |
| `main.c` | Inicialización CubeMX/HAL y delegación a `AppCore` | Lógica de aplicación o protocolos |
| `AppCore` / `AppConfig` / `ConfigNvm` | Estado `RUN`/`PAUSE` (`HIL_AUTO_START = 0`), NVM Bank 2 y reconfiguración | Protocolos de sensor |
| `AlarmManager` | Alarmas generales (`SD`/`Queue`/`RTC`) y por puerto (`COMM`/`SENS`) | Transporte UART/DMA o renderizado UI |
| `OledUi` / `ConsoleCli` | Interfaz local (`SSD1315` + 4 botones, menú jerárquico `ALARMS`) y CLI `COM3` (`alarms`) | Detalles de UART/DMA |
| `PortManager` | Cómo transportar bytes y planificar comandos | Qué significan los datos |
| Driver de sensor | Qué enviar, cómo parsear y validar | Detalles de UART/DMA |
| `Storage` | Cómo montar y escribir en FAT | Origen o formato de los datos |
| `RTC Service` | Hora real y sincronización | Sensores |

---

## 2. Arranque

Secuencia en `main()`:

1. `HAL_Init()` y `SystemClock_Config()` — PLL desde HSE 8 MHz hasta **64 MHz**.
2. Inicialización CubeMX: GPIO, GPDMA1, ICACHE, UART4/5/7/9, USART6, SPI1, I2C1.
3. BSP: LEDs, botón USER (EXTI), consola USART3 a 115200.
4. `RTC_Service_Init(&hi2c1)` — detecta el DS3231 y valida la hora.
5. `Storage_Init()` — monta la microSD; si falla, enciende el LED rojo y deja `sdReady = false`.
6. `ThermoDriver_Init()`, `PartisolDriver_Init()`, `BAM1020Driver_Init()`, `APIDriver_Init()` y `DataSecurity_Init()`.
7. `PortManager_Init()`, `UsbTransport_Init()` (`USB_DRD_FS` Host CDC-ACM en `PA11`/`PA12`, `HSI48` + `CRS`, `UX_STANDALONE`), `EthTransport_Init()` (`HAL_ETH` RMII + `lan8742` PHY + `EthTransport_ConfigureNet()`), `PortManager_ConfigureTransport()` / `PortManager_ConfigureEthEndpoint()` y registro de los puertos activos de `portConfiguration[]` (`TOTAL_PORTS = 10`).
8. `BSP_COM_Init(COM1, 115200 8N1)` para `printf`.
9. Entrada al bucle principal.

---

## 3. Modelo de ejecución

### Bucle principal

```c
while (1)
{
    RTC_Service_Process();                 /* hora + resync horaria   */
    actualizarEstadoRUN/PAUSE();           /* botón y SD              */
    if (RUN && sdReady) PortManager_Process();   /* TX/RX + parsing   */
    ThermoDriver_StorageProcess(!RUN);     /* promedios + volcado CSV */
    comprobarAutoPause();
    desmontarSiProcede();
    actualizarLEDs();
}
```

No hay esperas activas ni `HAL_Delay()` en la ruta de operación.

### Interrupciones

| ISR | Acción |
| :--- | :--- |
| `HAL_UART_TxCpltCallback` | Marca fin de TX y libera la transacción |
| `HAL_UARTEx_RxEventCallback` | Detecta *UART IDLE*, captura longitud y marca el bloque listo |
| `HAL_UART_ErrorCallback` | Registra el error y pasa el puerto a `PORT_ERROR` |
| `HAL_GPIO_EXTI_Callback` | Debounce del botón USER y alternancia RUN/PAUSE |

Las ISR **no procesan datos**: solo señalizan. El parseo y las escrituras ocurren siempre en el
bucle principal, fuera de contexto de interrupción.

### Temporización

- La planificación de comandos usa `HAL_GetTick()` y el campo `periodMs` de cada comando.
- No se usan timers de hardware por comando: el `while(1)` es suficientemente rápido para
  periodos de 5 s.
- El *timeout* de respuesta también se evalúa en el bucle principal (`timeoutMs`).

---

## 4. Máquina de estados de adquisición

```mermaid
stateDiagram-v2
    [*] --> PAUSA: arranque (HIL_AUTO_START=0)
    [*] --> RUN: arranque (HIL_AUTO_START=1)

    PAUSA --> RUN: USER · SD OK
    PAUSA --> PAUSA: USER · SD ausente (remount falla)

    RUN --> PAUSA: USER
    RUN --> PAUSA: buffer lleno sin SD (auto-pause)

    RUN --> RUN: adquisición + registro
    PAUSA --> PAUSA: SD desmontada (safe to remove)
```

| Transición | Acciones |
| :--- | :--- |
| **RUN → PAUSA** | `PortManager_OnPause()`, `ThermoDriver_ForceFlush()` (cierra ventana), volcado de todos los buffers CSV y `[SD] Safe to remove` |
| **PAUSA → RUN** | `Storage_Remount()`, invalidación de cabeceras, `PortManager_OnResume()` (marca los comandos para ejecución inmediata con guardia anti-spam) |
| **Auto-pause** | Se dispara cuando un buffer de puerto alcanza 15 filas y la SD no está disponible |

La SD permanece montada mientras se adquiere y se desmonta limpiamente al pausar, cuando ya no
quedan filas pendientes.

---

## 5. Ruta de datos

```mermaid
sequenceDiagram
    participant PM as PortManager
    participant HW as UART + GPDMA
    participant DRV as ThermoDriver
    participant ST as Storage
    participant SD as microSD

    loop Cada 5 s por comando
        PM->>HW: TX por DMA
        HW-->>PM: RX IDLE (flag)
        PM->>DRV: ProcessResponse(port, data, len)
        DRV->>DRV: parse + validación + acumulación
    end

    Note over DRV: Cada 60 s cierra la ventana
    DRV->>DRV: promedio + valid_pct
    DRV->>DRV: encola fila en buffer del puerto

    alt buffer lleno (15 filas) o pausa
        DRV->>ST: AppendFile(P5_TH42C.csv, lote)
        ST->>SD: f_open + f_write + f_close
    end
```

1. `PortManager` envía el comando cuando vence su periodo.
2. El DMA recibe la respuesta; el evento IDLE cierra la trama.
3. El callback del driver recibe `(puerto, puntero, longitud)` en el bucle principal.
4. El driver parsea, valida rangos y acumula la muestra.
5. Cada 60 s se calcula el promedio y se encola una fila CSV.
6. Al llenar el lote (15 filas) o al pausar, `Storage` escribe el bloque completo.

---

## 6. Gestión de memoria

Todo es estático; no se usa `malloc`/`calloc`.

| Estructura | Tamaño aproximado | Notas |
| :--- | ---: | :--- |
| Pool RX de `PortManager` | 2 KB | Bloques A/B de todos los puertos |
| Runtime de comandos | 32 entradas | `CommandRuntime_t` por comando registrado |
| Acumuladores Thermo | 8 × 32 B | Uno por puerto |
| Conjuntos multigas | 8 × 20 B | Estado de NO/NOx del 42C |
| Buffers CSV Thermo | 8 × ~1.4 KB | 15 filas × 96 B por puerto |
| Pila de `printf`/FatFs | según enlazador | Ver `Debug/DATALOGGER.map` |

`THERMO_PORT_COUNT` es 8 para dejar margen sobre los 5 puertos lógicos actuales.

---

## 7. Almacenamiento y tolerancia a fallos

- **FatFs** sobre `SD_SPI` (SPI1 + GPDMA, bloques de 512 B).
- **Montaje único** al arrancar; remontaje al reanudar si fue necesario.
- **Cabecera por fichero**: se crea si el fichero no existe o está vacío.
- **Watchdog de presencia**: `CMD58` cada 5 s sin escribir, para detectar extracción en caliente.
- **Alarma de almacenamiento**: activa LED rojo y bloquea nuevas escrituras hasta recuperar.
- **Reintentos**: 3 intentos rápidos (1 s) y sondeo de recuperación cada 5 s.
- **Auto-pause**: si un buffer llega a 15 filas sin SD, se pausa para no perder datos en RAM.
- **Desmontaje seguro**: solo cuando la cola está vacía; se anuncia por consola.

---

## 8. Tiempo real

- `RTC_Service` mantiene una copia en RAM del DS3231 y la actualiza por `SysTick`.
- Resincronización con el DS3231 cada hora para corregir deriva.
- `RTC_Service_GetEpoch()` permite calcular ventanas exactas de 60 s.
- Los timestamps CSV usan `YYYY-MM-DD HH:MM:SS` y se generan sin tráfico I2C por muestra.

---

## 9. Interfaz de usuario

| Elemento | Comportamiento |
| :--- | :--- |
| **LED verde** | Adquisición activa (RUN) |
| **LED amarillo** | Pausa / sistema listo |
| **LED rojo** | SD ausente o alarma de almacenamiento |
| **Botón USER** | Alterna RUN/PAUSE con debounce de 200 ms |

---

## 10. Reglas de edición

- El código de CubeMX solo se modifica dentro de bloques `/* USER CODE BEGIN ... */` y
  `/* USER CODE END ... */`.
- No se usa asignación dinámica en drivers ni en servicios.
- Los callbacks de driver se ejecutan en el bucle principal, nunca en ISR.
- Cualquier buffer nuevo debe ser estático y con límites verificados.


---

## 6. Configuración por Defecto de Puertos (`Core/Src/AppConfig.c`)

| Puerto lógico | Estado default | Driver default | Periférico / Pines |
| :--- | :---: | :--- | :--- |
| `PORT_1` | `false` | `DRIVER_ID_NONE` | `UART4` (`PC10`/`PC11`) |
| `PORT_2` | `false` | `DRIVER_ID_NONE` | `UART5` (`PC12`/`PD2`) |
| `PORT_3` | `false` | `DRIVER_ID_NONE` | `USART6` (`PG14`/`PG9`) |
| `PORT_4` | `false` | `DRIVER_ID_NONE` | `UART7` (`PF7`/`PF6`) |
| `PORT_5` | `false` | `DRIVER_ID_NONE` | `UART9` (`PG1`/`PG0`) |
| `PORT_485` | `false` *(base RS-485)* | `NULL` | `LPUART1` (`PB6`/`PB7` + `PF12` `RS485_DE`, `GPDMA1_Ch7`) |
| `PORT_USB` | `false` *(base USB Host CDC)* | `NULL` | `USB_DRD_FS` (`PA11`/`PA12`, `HSI48` + `CRS`, `UX_STANDALONE`, `PortTransportOps_t`) — CSV `P9_<MODELO>.csv` |
| `PORT_ETH` | `false` *(base ETH TCP/UDP)* | `NULL` | `HAL_ETH` RMII + `lan8742` + `EthTransport` (`PORT_MODE_ETH_TCP`/`PORT_MODE_ETH_UDP`, `PortManager_ConfigureEthEndpoint`) — CSV `P10_<MODELO>.csv` |
