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
- `baudRate`: siempre **9600**.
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

| Función | Descripción |
| :--- | :--- |
| `ThermoDriver_Init(void)` | Limpia todos los acumuladores, conjuntos, buffers CSV, flags de cabecera y estado de retry. |
| `ThermoDriver_StorageProcess(bool flushAll)` | Servidor público: en RUN acumula y vacía lote al llenarse (15 filas); al pausar (`flushAll=true`) vacía todo lo pendiente. Llama a `Thermo_ExpireIncompleteSets`, `Thermo_FlushAverages`, y `Thermo_FlushBuffers`. |
| `ThermoDriver_ForceFlush(void)` | Fuerza cálculo y encolado de promedios parciales (útil al pausar o detener con el botón). |
| `ThermoDriver_InvalidateHeaders(void)` | Invalida `thermoHeaderReady[]` para que se re-genere la cabecera al remontar SD. |
| `ThermoDriver_HasStorageAlarm(void)` | Retorna `true` si hay alarma activa (SD ausente o error de escritura). |
| `ThermoDriver_IsQueueEmpty(void)` | Retorna `true` si **todos** los buffers de lote por puerto están vacíos. |
| `ThermoDriver_IsQueueFull(void)` | Retorna `true` si **algún** buffer de lote por puerto alcanzó `THERMO_CSV_BUFFER_ROWS` (15). |
| `ThermoDriver_ResetStorageRetry(void)` | Reinicia contadores de retry: `thermoStorageRetryCount = 0; thermoStorageRetryPending = false`. |
| `ThermoDriver_ForceFlush(void)` | Encola promedios parciales (útil al pausar). |

---

## 5. Funciones auxiliares de diagnóstico

| Contador | Significado |
| :--- | :--- |
| `outOfRangeCount` | Muestras fuera del rango físico validado. |
| `invalidResponseCount` | Respuestas que no pudieron ser parseadas. |
| `formatErrorCount` | Errores de formato (snprintf, snprintf line size). |
| `queueOverflowCount` | Intentos de escritura cuando el buffer ya está lleno. |
| `recordsWritten` | Total de filas escritas en la SD (acumulativo). |
| `storageErrorCount` | Errores de presencia/escritura en SD. |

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
    Note over TH: ThermoDriver
    Note over APP: main.c
    Note over RTC: RTC Service

    %% Run mode
    RUN --> ACCUMULATE: cada 5 s muestra válida
    ACCUMULATE --> AVG_60S: cada 60 s cierra ventana
    AVG_60S --> ENQUEUE: fila CSV en buffer por puerto
    ENQUEUE --> FLUSH: buffer lleno (15 filas) o pausa

    %% Pause mode
    PAUSE --> FLUSH: volcado inmediato
    FLUSH --> STORAGE: AppendFile(P<puerto>_TH<modelo>.csv)
    STORAGE --> SD: f_open + f_write + f_close

    %% Fallback / alarm
    alt SD ausente
    auto-pause: buffer lleno dispara pausa
    else
    normal: escritura continúa
    end

    %% Time sync
    RTC --> timestamps: YYYY-MM-DD HH:MM:SS
```

### Secuencia paso a paso

1. `ThermoDriver_StorageProcess(!RUN)` es llamado cada tick del `while(1)`.
2. Si `RUN`:
   - Cada vez que llega una muestra válida, `Thermo_AccumulateValidSet()` acumula.
   - Cada 60 s (`THERMO_AVERAGING_PERIOD_MS`), `Thermo_FlushAverages()` promedia y encola una fila.
   - Si el buffer del puerto alcanza `THERMO_CSV_BUFFER_ROWS` (=15, ~15 min), se dispara el volcado.
3. Si `PAUSE` (`flushAll = true`):
   - `Thermo_FlushAverages(..., true)` promedia con la fórmula de expectedPartial (cuenta huecos).
   - Se vacía **todos** los buffers pending al Storage en una sola apertura/escritura/cierre.
4. `Thermo_FlushPortBuffer()` por puerto:
   - Verifica presencia de SD (`Storage_IsCardPresent`).
   - Si está presente, llama a `Thermo_EnsureCsvHeader(port, model)` para crear cabecera si no existe.
   - Abre el fichero `P<puerto>_TH<modelo>.csv`, escribe `buffer->length` bytes y cierra.
   - Imprime `[THERMO] written <file> rows=<N> bytes=<M> total=<total>`.
   - Si falla la escritura, activa la alarma y reintenta cada 5 s.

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
