# Drivers

Documentación técnica de los drivers de sensores y del motor de adquisición Thermo.

---

## 1. Filosofía general

- **Cero asignación dinámica:** ni `malloc` ni `calloc` en los drivers.
- **Todas las estructuras son estáticas y acotadas.**
- **No hay RTOS:** todos los callbacks se ejecutan en el `while(1)` principal, fuera de ISR.
- **CubeMX intocable:** los cambios viven dentro de `/* USER CODE BEGIN ... */` y `/* USER CODE END ... */`.

> **"Diseñar para el caso real conocido → medir → agregar complejidad solo si se justifica por evidencia."**

---

## 2. Familia Thermo

### 2.1 Modelos soportados

| Modelo | Byte init | Comando(s) TX | CSV: columnas | Canal Físico |
| :--- | :---: | :--- | :--- | :--- |
| **Thermo 43C** | `0xAB` | `0xAB, 's', 'o', '2', 0x0D` | `timestamp,SO2,unit,valid_pct` | Canal 0 |
| **Thermo 42C** | `0xAA` | `0xAA, 'n', 'o', 0x0D`<br>`0xAA, 'n', 'o', 'x', 0x0D` | `timestamp,NO,NO2,NOX,unit,valid_pct` | Canal 1 |
| **Thermo 48C** | `0xB0` | `0xB0, 'c', 'o', 0x0D` | `timestamp,CO,unit,valid_pct` | Canal 2 |
| **Thermo 48I** | `0xB1` | `0xB1, 'c', 'o', 0x0D` | `timestamp,CO,unit,valid_pct` | Canal 3 |
| **Thermo 49C** | `0xB1` | `0xB1, 'o', '3', 0x0D` | `timestamp,O3,unit,valid_pct` | Canal 4 |
| **Thermo 49I** | `0xB2` | `0xB2, 'o', '3', 0x0D` | `timestamp,O3,unit,valid_pct` | Canal 5 |

> **Dos unidades del mismo modelo** en puertos distintos tienen acumuladores, conjuntos y ficheros CSV **independientes**.
> `NO₂` se calcula internamente como `NOx - NO` (solo Thermo 42C).

### 2.2 Configuración serial (todos los modelos)

| Parámetro | Valor |
| :--- | :--- |
| Baudrate | **9600** bps |
| Bits de datos | 8 |
| Paridad | Ninguna |
| Bits de parada | 1 |
| Formato TX | `[ID_BYTE] + comando ASCII + 0x0D (\r)` |
| Formato RX | `<gas> <valor> <unidad>\r\n[sum <checksum>\r\n]` |

### 2.3 Comando implementado por modelo

| Modelo | Comando(s) | Variable(es) CSV |
| :--- | :--- | :--- |
| **43C** | `so2` | `SO₂` |
| **42C** | `no`, `no2`, `nox` | `NO`, `NO₂` (`NOx - NO`), `NOX` |
| **48C** | `co` *(pendiente)* | `CO` |
| **48I** | `co` *(pendiente)* | `CO` |
| **49C** | `o3` *(pendiente)* | `O₃` |
| **49I** | `o3` *(pendiente)* | `O₃` |

> **Nota:** El comando enviado depende del gas medido por el analizador. Aunque el protocolo es común
> para la serie Thermo C, el comando de consulta cambia según la variable disponible en cada modelo.

---

## 3. Estructura interna

### 3.1 `SensorDriver_t`

```c
typedef struct {
    const char *family;
    const char *model;

    /* Configuración serial requerida por el sensor */
    uint32_t baudRate;
    uint32_t wordLength;
    uint32_t stopBits;
    uint32_t parity;

    const SensorCommand_t *commands;
    uint16_t commandCount;
} SensorDriver_t;
```

- `family` / `model`: cadenas de identificación (ej. `"Thermo"`, `"42C"`).
- `baudRate`: configurable por driver (ej. Thermo **9600**, API **19200**, BAM-1020 **19200**).
- `wordLength`: 8.
- `stopBits`: 1.
- `parity`: 0 (NINGUNA).
- `commands`: puntero a tabla de comandos estática (en flash).
- `commandCount`: 1 a 3.

### 3.2 `SensorCommand_t`

```c
typedef struct {
    /* Transmisión: se conserva el puntero original */
    const uint8_t *txData;
    uint16_t txLength;

    /* Planificación */
    uint32_t periodMs;

    /* Tiempo máximo de espera de respuesta.
     * 0 deshabilita este timeout.
     */
    uint32_t timeoutMs;

    /* Recepción */
    uint16_t maxResponseSize;

    /* Procesamiento de respuesta.
     * port = índice 0-based del puerto UART que recibió la respuesta.
     */
    void (*ProcessResponse)(uint8_t port, const uint8_t *data, uint16_t length);

    /* Configuración de finalización */
    SensorRxMode_t rxMode;  /* IDLE / FIXED_LENGTH / TERMINATOR */

    /* Longitud exacta para SENSOR_RX_FIXED_LENGTH */
    uint16_t responseLength;

    /* Carácter para SENSOR_RX_TERMINATOR */
    uint8_t terminator;

    /* Reservado para futura configuración de inactividad.
     * Actualmente debe permanecer en 0.
     * 0 = detección UART IDLE por hardware.
     */
    uint16_t idleTimeoutMs;
} SensorCommand_t;
```

- `ProcessResponse` ahora incluye el índice de puerto como primer argumento (lo hace el
  `PortManager` al propagar el callback).
- `rxMode`: tres modalidades, siendo `SENSOR_RX_TERMINATOR` la usada por Thermo (detección IDLE).

### 3.3 `ThermoModelInfo_t` (interno a ThermoDriver)

```c
typedef struct {
    const char *tag;          /* Nombre corto para el CSV: TH42C -> P5_TH42C.csv */
    const char *csvHeader;    /* Cabecera del fichero, ej. "timestamp,SO2,unit,valid_pct\r\n" */
    uint8_t     gasCount;     /* Número de canales del modelo */
    uint8_t     completeMask; /* Máscara de bits para conjunto multigas completo */
} ThermoModelInfo_t;
```

- `tag`: usa la convención `P<puerto>_TH<modelo>.csv` (ej. `TH42C`, `TH43C`).
- `csvHeader`: línea inicial del CSV correspondiente al modelo.

### 3.4 `ThermoAccumulator_t`

```c
typedef struct {
    double   sum[3];           /* Suma acumulada por canal en double */
    uint32_t validSampleCount; /* Contador de muestras/conjuntos válidos */
    uint32_t windowStartTick;  /* Inicio de la ventana de promediado */
} ThermoAccumulator_t;
```

### 3.5 `ThermoMeasurementSet_t`

```c
typedef struct {
    uint8_t validMask;   /* Máscara de bits: cada bit = gas válido */
    uint32_t firstMeasurementTick; /* Marca de tiempo de la primera muestra */
    float values[3];     /* Valores individuales en ppb (o unidades del sensor) */
} ThermoMeasurementSet_t;
```

---

## 4. Funciones públicas del ThermoDriver

El driver **no escribe en la SD**: solo parsea, valida, promedia y entrega filas ya
formateadas a `DataSecurity_EnqueueCsv()`. Toda la cola RAM, el lote, las cabeceras, los
reintentos y la alarma viven en `Drivers/STORAGE/data_security.c`.

| Función | Descripción |
| :--- | :--- |
| `ThermoDriver_Init(void)` | Limpia acumuladores, conjuntos multigas, ventanas de promediado y diagnósticos. Se llama una vez al arranque, tras `Storage_Init()`. |
| `ThermoDriver_Tick(void)` | Servicio periódico ligero (una vez por `while(1)`, fuera de ISR): caduca conjuntos multigas incompletos y cierra las ventanas de 60 s vencidas. Las filas resultantes se encolan con `DataSecurity_EnqueueCsv()`. |
| `ThermoDriver_ForceFlush(void)` | Cierra y encola los promedios **parciales** acumulados (ventana aún no cumplida). Se invoca desde `DataSecurity_ForceFlushAllDrivers()` a través del hook `.ForceFlush` del descriptor. |
| `ThermoDriver_GetDiagnostics(void)` | Devuelve los contadores de diagnóstico del driver. |

### 4.1 API común de drivers (`APIDriver` incluido)

`APIDriver` expone exactamente el mismo patrón: `APIDriver_Init()`, `APIDriver_Tick()`,
`APIDriver_ForceFlush()` y `APIDriver_GetDiagnostics()`, con 9 descriptores
(`API400A`, `API400E`, `API100A`, `API101A`, `API200E`, `API200EU`, `API201A`, `API300E`, `API300EU`).

Cada descriptor `SensorDriver_t` declara `.Tick` y `.ForceFlush`, lo que permite que `main.c`
orqueste todos los puertos sin conocer internos de cada familia.

### 4.2 Servicios de `DataSecurity` usados por `main.c`

| Función | Descripción |
| :--- | :--- |
| `DataSecurity_Init(void)` | Reset de cola, alarma y caché de cabeceras (una vez al arranque). |
| `DataSecurity_RegisterDriverRef(const SensorDriver_t *drv)` | Registra el descriptor de cada puerto activo para el flush global. |
| `DataSecurity_Process(bool flushAll)` | Drena la cola: `flushAll=false` en RUN (lote de 15 filas), `true` en PAUSE (todo). Una apertura/escritura/cierre por fichero. |
| `DataSecurity_EnqueueCsv(filename, header, line)` | Punto único de entrada de filas. Si la cola (160 filas) está llena, activa la alarma y fuerza el auto-pause. |
| `DataSecurity_ForceFlushAllDrivers(void)` | Llama al `.ForceFlush` de todos los drivers registrados (cierre de promedios parciales). |
| `DataSecurity_GetStatus(void)` | Estado agregado: `running`, `sd_ready`, `sd_safe_to_remove`, `storage_alarm`, `active_port_count`. |
| `DataSecurity_IsQueueEmpty/IsQueueFull/HasStorageAlarm(void)` | Consultas para LEDs, auto-pause y desmontaje seguro. |
| `DataSecurity_InvalidateHeaderCache(void)` | Invalida la caché de "cabecera ya verificada"; obligatorio tras remontar la SD. |

---

## 5. Funciones auxiliares de diagnóstico

| Contador | Significado |
| :--- | :--- |
| `outOfRangeCount` | Muestras fuera del rango físico validado. |
| `invalidResponseCount` | Respuestas que no pudieron ser parseadas. |
| `formatErrorCount` | Errores de formato (snprintf, snprintf line size). |
| `queueOverflowCount` | **Reservado**: la capacidad de cola la gestiona `DataSecurity`. |
| `recordsWritten` | **Reservado**: el total acumulado de filas escritas lo lleva `DataSecurity`. |
| `storageErrorCount` | **Reservado**: errores de presencia/escritura en SD los gestiona `DataSecurity`. |

---

## 6. Rangos físicos y validación

Cada modelo tiene rangos de valor válido (en `ppb`) con tolerancia de ruido de cero:

| Modelo | Canal | Rango |
| :--- | :--- | :--- |
| **43C** | SO₂ | `-10.0 … 10000.0` |
| **42C** | NO  | `-10.0 … 10000.0` |
| | NO₂ | `-10.0 … 10000.0` (calculado) |
| | NOX | `-10.0 … 10000.0` |
| **48C / 48I** | CO | `-500.0 … 100000.0` (ppb ↔ -0.5 … 100.0 ppm) |
| **49C / 49I** | O₃ | `-5.0 … 1000.0` |

> Si el valor está fuera de rango, `Thermo_IsSampleValid()` retorna `false` y la muestra se descarta.
> `valid_pct` refleja la fracción de muestras válidas de la ventana de 60 s.

---

## 6. Formato de datos

### 6.1 Cabecera CSV

Cada fichero empieza con una línea de cabecera:

```text
timestamp,SO2,unit,valid_pct\r\n
```
o
```text
timestamp,NO,NO2,NOX,unit,valid_pct\r\n
```
o análogo para CO y O₃.

### 6.2 Línea de muestra

```text
2026-12-03 15:53:41,4.386,2.307,4.937,ppb,1.000
```

| Columna | Descripción |
| :--- | :--- |
| `timestamp` | Cierre de ventana de 60 s (`YYYY-MM-DD HH:MM:SS`). |
| gas(es) | Promedio en `ppb` (o unidad correspondiente). |
| `unit` | Unidad (`ppb`). |
| `valid_pct` | Fracción `[0.000, 1.000]` de muestras válidas de la ventana. |

> `valid_pct < 1.000` refleja muestras descartadas por ruido o errores de comunicación; **no** es un error del sistema.

---

## 7. Flujo de operación (ThermoDriver)

```mermaid
flowchart TB
    Note over TH: ThermoDriver / APIDriver
    Note over APP: main.c
    Note over DS: DataSecurity
    Note over RTC: RTC Service

    %% Run mode
    RUN --> ACCUMULATE: cada 5 s muestra válida
    ACCUMULATE --> AVG_60S: cada 60 s cierra ventana (Tick)
    AVG_60S --> ENQUEUE: DataSecurity_EnqueueCsv(P<puerto>_<modelo>.csv)
    ENQUEUE --> FLUSH: cola global >= 15 filas o pausa

    %% Pause mode
    PAUSE --> FORCE: ForceFlushAllDrivers (promedios parciales)
    FORCE --> FLUSH: Process(flushAll=true)
    FLUSH --> STORAGE: Storage_AppendFile por fichero (coalescing)
    STORAGE --> SD: f_open + f_write + f_close

    %% Fallback / alarm
    alt SD ausente
    auto-pause: cola global llena (160 filas) dispara pausa
    else
    normal: escritura continúa
    end

    %% Time sync
    RTC --> timestamps: YYYY-MM-DD HH:MM:SS
```

### Secuencia paso a paso

1. `ThermoDriver_Tick()` / `APIDriver_Tick()` se llaman cada vuelta del `while(1)`.
2. Si `RUN`:
   - Cada vez que llega una muestra válida, `Thermo_AccumulateValidSet()` acumula.
   - Cada 60 s (`THERMO_AVERAGING_PERIOD_MS`), se promedia la ventana y se encola una fila con
     `DataSecurity_EnqueueCsv("P5_TH42C.csv", header, line)` → log `[SECURITY] queued ... pending=N`.
3. `DataSecurity_Process(false)` (RUN) solo drena cuando la cola global alcanza
   `DATA_SECURITY_BATCH_THRESHOLD` (15 filas).
4. Si `PAUSE`: `main` llama a `DataSecurity_ForceFlushAllDrivers()` (promedios parciales con la
   fórmula de expectedPartial, que cuenta huecos) y después `DataSecurity_Process(true)`.
5. El drenaje de `DataSecurity`:
   - Sondea presencia de SD (CMD58 cada 5 s) y re-monta si la tarjeta volvió.
   - Recorre la cola **en orden** agrupando filas del mismo fichero en un buffer de 1152 B; al
     primer elemento que no cabe se detiene ese fichero para no reordenar filas.
   - Verifica/crea la cabecera (con caché) y escribe con una sola llamada a `Storage_AppendFile`.
   - Imprime `[SECURITY] drained rows=N files=M bytes=B pending=0 total=T`.
   - Ante fallo de cabecera/escritura **no descarta la fila**: marca la alarma, hace `break` y
     reintenta con backoff (1 s × 3, luego cada 5 s) más `Storage_Remount()`.

---

## 8. Comportamiento en pausa y reanudación

### 8.1 Al pausar (botón USER)

- `ThermoDriver_StorageProcess(true)` vacía todo lo pendiente.
- `PortManager_OnPause()` aborta UART activas y guarda promedios parciales.
- `[STATE] RUN -> PAUSE` se imprime por consola.
- Cuando el buffer está vacío, `[SD] Safe to remove (unmounted)` anuncia que la tarjeta es segura.

### 8.2 Al reanudar (botón USER)

- `ThermoDriver_StorageProcess(false)` reanuda con buffers vacíos.
- `Storage_Remount()` remonta la SD.
- `ThermoDriver_InvalidateHeaders()` descarta las cabeceras guardadas.
- `PortManager_OnResume()` marca los comandos para ejecución inmediata con guardia anti-spam.
- `[STATE] PAUSE -> RUN (remount OK)` se imprime por consola.

> **Validación real:** en pruebas, después del remontaje el primer `valid_pct` puede ser < 1.000 porque la ventana queda partida por la pausa; esto es esperado y refleja cobertura real, no un error.

---

## 9. Decisiones cerradas

| Tema | Decisión |
| :--- | :--- |
| Estado `ProcessResponse` | Ahora recibe `uint8_t port` como primer argumento. |
| Buffer de lote | 15 filas × 96 B por puerto (`THERMO_CSV_BUFFER_ROWS = 15`). |
| Nombres de fichero | `P<puerto>_TH<modelo>.csv` (ej. `P5_TH42C.csv`). |
| Validación rango | Rangos físicos por modelo con tolerancia cero. |
| `valid_pct` | Refleja cobertura real; < 1.000 tras pausa es esperado. |
| Reset de retry | 3 intentos rápidos (1 s) + sondeo cada 5 s. |
| Auto-pause | Si buffer lleno sin SD, se pausa para no perder datos en RAM. |
| Cabezeras | Revalidadas al remontar (`ThermoDriver_InvalidateHeaders`). |


---

## 6. Drivers Adicionales y Direccionamiento Multi-Drop

### BAM-1020 (`BAM1020Driver`)
- **Baudrate:** `19200 8N1`.
- **Protocolo:** Terminal Mode no bloqueante vía `PortManager`:
  - `cmd 0`: handshake `0x0D, 0x0D, 0x0D` → terminador `'*'` (`BAM1020_IsCommandEnabled` lo habilita solo cuando `!terminalReady`).
  - `cmd 1`: consulta `'3', 0x0D` → reporte CSV STANDARD/7500 (15 campos) terminado en `'*'`; tras 3 errores consecutivos reinicia `terminalReady = false` para re-handshake automático.
- **CSV:** `P<n>_BAM1020.csv` (`timestamp,Conc,Flow,AT,BP,Status`), validando el retorno `bool` de `DataSecurity_EnqueueCsv`. Solo apto punto a punto (sin ID de esclavo).

### Partisol 2025 (`Partisol2025_Driver`)
- **Baudrate:** `9600 8N1`, modo streaming (`continuous_rx = 1U`, `SENSOR_RX_IDLE`).
- **CSV:** `P<n>_PARTISOL.csv` (12 canales PRC). En RS-485 solo es compatible punto a punto en modo `PORT_MODE_RS485_RX_ONLY` (`DE=0, /RE=0`).

### IDs Configurables para Bus Multi-Drop (`ThermoDriver` / `APIDriver`)
- **`ThermoDriver_SetPortDeviceId(port, id)`:** personaliza el byte de dirección `(id + 128U)` por puerto lógico mediante `GetTxData`.
- **`APIDriver_SetPortDeviceId(port, id)`:** personaliza `"T <id> <gas>\r"` y valida el ID recibido en `Api_ParseConcentration()` por puerto lógico.
