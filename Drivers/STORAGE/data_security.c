#include "data_security.h"
#include "storage.h"
#include "stm32h5xx_hal.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

/* =========================================================
 * Configuración de la cola circular en RAM.
 * 160 filas × 184 bytes (filename+header+line) ≈ 29 KB de los 640 KB del H563.
 * A 1 fila/min (Thermo) cubre ~2,6 h antes de auto-pause.
 * ========================================================= */

#define DATA_SECURITY_QUEUE_CAPACITY      160U

/*
 * Número de filas a partir del cual se vuelca la cola en RUN.
 * Con un sensor a 1 fila/min equivale a ~15 min por lote.
 */
#define DATA_SECURITY_BATCH_THRESHOLD      15U

/*
 * Capacidad del buffer temporal de coalescing: acumula las filas de un
 * mismo fichero para escribir con una sola apertura/cierre de SD.
 */
#define DATA_SECURITY_BATCH_BUFFER_SIZE    1152U

/*
 * Backoff de escritura: 3 intentos rápidos (1 s) y después recuperación
 * lenta cada 5 s. Nunca se descartan filas por un fallo de SD.
 */
#define DATA_SECURITY_STORAGE_RETRY_MS      1000U
#define DATA_SECURITY_STORAGE_RECOVERY_MS   5000U
#define DATA_SECURITY_STORAGE_MAX_RETRIES      3U

/* Sondeo de presencia física de la tarjeta (CMD58). */
#define DATA_SECURITY_STORAGE_PRESENCE_MS   5000U

/* Caché de "fichero con cabecera ya verificada". */
#define DATA_SECURITY_HEADER_CACHE_SIZE       16U
#define DATA_SECURITY_FILENAME_SIZE           24U

/* -------------------------------------------------------
 * Estado de la cola circular.
 * head: índice de la fila más antigua (siguiente a consumir).
 * count: número actual de filas pendientes.
 * written_total: contador acumulado de filas confirmadas en SD.
 * ------------------------------------------------------- */

typedef struct
{
    DataSecurity_CsvRow_t rows[DATA_SECURITY_QUEUE_CAPACITY];
    uint16_t head;          /* fila más antigua pendiente */
    uint16_t count;         /* filas válidas actuales */
    uint32_t written_total; /* filas escritas en SD desde el arranque */
} DataSecurity_Queue_t;

static DataSecurity_Queue_t dataSecurityQueue;

/* -------------------------------------------------------
 * Referencias a drivers registrados (para ForceFlush deduplicado).
 * ------------------------------------------------------- */

#define MAX_DRIVER_REFS  10U /* >= TOTAL_PORTS (10) */

typedef struct
{
    const SensorDriver_t *driver;
} DataSecurity_DriverRef_t;

static DataSecurity_DriverRef_t driverRefs[MAX_DRIVER_REFS];
static uint8_t  driverRefCount = 0U;

/* -------------------------------------------------------
 * Caché de cabeceras ya verificadas/creadas.
 * Evita una lectura de FAT (Storage_FileSize) por cada fila.
 * Se invalida al detectar extracción o remontaje de la SD.
 * ------------------------------------------------------- */

static char headerCache[DATA_SECURITY_HEADER_CACHE_SIZE][DATA_SECURITY_FILENAME_SIZE];
static uint8_t headerCacheCount = 0U;

/* -------------------------------------------------------
 * Variables internas de estado y alarma.
 * ------------------------------------------------------- */

static bool     dataSecurityRunning = false;
static bool     sdWasPresentLastCheck = true;

static bool     storageAlarmActive = false;
static bool     storageRetryPending = false;
static uint32_t storageLastAttemptTick = 0U;
static uint32_t storageLastPresenceTick = 0U;
static uint8_t  storageRetryCount = 0U;
static bool         queueHigh = false;

/* =========================================================
 * Gestión de la caché de cabeceras
 * ========================================================= */

void DataSecurity_InvalidateHeaderCache(void)
{
    headerCacheCount = 0U;
}

static bool DataSecurity_IsHeaderCached(const char *filename)
{
    uint8_t i;

    for (i = 0U; i < headerCacheCount; i++)
    {
        if (strcmp(headerCache[i], filename) == 0)
        {
            return true;
        }
    }

    return false;
}

static void DataSecurity_CacheHeader(const char *filename)
{
    if ((headerCacheCount >= DATA_SECURITY_HEADER_CACHE_SIZE) ||
        (filename == NULL))
    {
        return;
    }

    if (DataSecurity_IsHeaderCached(filename))
    {
        return;
    }

    strncpy(headerCache[headerCacheCount], filename,
            DATA_SECURITY_FILENAME_SIZE - 1U);
    headerCache[headerCacheCount][DATA_SECURITY_FILENAME_SIZE - 1U] = '\0';
    headerCacheCount++;
}

/*
 * Garantiza que el fichero existe y tiene cabecera.
 * Solo consulta la FAT la primera vez por montaje y fichero.
 */
static bool DataSecurity_EnsureHeader(const DataSecurity_CsvRow_t *row)
{
    DWORD fileSize = 0U;
    Storage_Status_t status;

    if (DataSecurity_IsHeaderCached(row->filename))
    {
        return true;
    }

    status = Storage_FileSize(row->filename, &fileSize);

    if ((status == STORAGE_NOT_FOUND) || ((status == STORAGE_OK) && (fileSize == 0U)))
    {
        /* Fichero nuevo (o vacío): crear con cabecera. */
        status = Storage_WriteFile(row->filename, row->header,
                                   (UINT)strlen(row->header));

        if (status != STORAGE_OK)
        {
            return false;
        }
    }
    else if (status != STORAGE_OK)
    {
        return false;
    }

    DataSecurity_CacheHeader(row->filename);

    return true;
}

/* =========================================================
 * Inicialización: resetea la cola y el estado global.
 * Debe llamarse UNA VEZ al arranque (main.c), después de
 * Storage_Init() y antes de PortManager_Init().
 * ========================================================= */

void DataSecurity_Init(void)
{
    memset(&dataSecurityQueue, 0, sizeof(dataSecurityQueue));
    memset(driverRefs, 0, sizeof(driverRefs));
    memset(headerCache, 0, sizeof(headerCache));

    driverRefCount = 0U;
    headerCacheCount = 0U;

    dataSecurityRunning = false;
    sdWasPresentLastCheck = true;

    storageAlarmActive = false;
    storageRetryPending = false;
    storageLastAttemptTick = 0U;
    storageLastPresenceTick = 0U;
    storageRetryCount = 0U;
    queueHigh = false;

    printf("[SECURITY] Init: CSV queue capacity=%u rows, batch=%u\r\n",
           (unsigned int)DATA_SECURITY_QUEUE_CAPACITY,
           (unsigned int)DATA_SECURITY_BATCH_THRESHOLD);
}

/* =========================================================
 * Alarma de almacenamiento: no se pierde ninguna fila.
 * Invalida la caché y trata de recuperar el montaje.
 * ========================================================= */

static void DataSecurity_RaiseStorageAlarm(const char *reason,
                                           const char *filename,
                                           int detail)
{
    storageAlarmActive = true;
    storageRetryPending = true;
    storageLastAttemptTick = HAL_GetTick();

    if (storageRetryCount < 255U)
    {
        storageRetryCount++;
    }

    /* Tras cualquier fallo el montaje puede haber cambiado. */
    DataSecurity_InvalidateHeaderCache();

    (void)Storage_Remount();

    printf("[SECURITY] %s filename=%s detail=%d (retry=%u pending=%u)\r\n",
           reason,
           (filename != NULL) ? filename : "?",
           detail,
           (unsigned int)storageRetryCount,
           (unsigned int)dataSecurityQueue.count);
}

/* =========================================================
 * Process: ejecútalo UNA VEZ por iteración del while(1) de main.
 *
 *  - RUN  (flushAll == false): solo vuelca por lotes cuando hay
 *    DATA_SECURITY_BATCH_THRESHOLD filas, o si hay alarma activa
 *    (para drenar en cuanto vuelva la tarjeta).
 *  - PAUSE (flushAll == true): vuelca toda la cola de inmediato.
 *  - Un fallo de escritura NUNCA descarta filas: se reintenta con
 *    backoff (1 s × 3, luego cada 5 s).
 * ========================================================= */

void DataSecurity_Process(bool flushAll)
{
    uint32_t now;
    uint32_t waitMs;

    uint16_t drainedRows = 0U;
    uint16_t drainedBytes = 0U;
    uint16_t drainedFiles = 0U;
    uint16_t maxRowsPerCall;

    DataSecurity_CsvRow_t *row;

    /*
     * Coalescing por fichero: en cada pasada se escribe un único
     * f_open/f_write/f_close con todas las filas pendientes del mismo
     * fichero que quepan en batchBuf, en orden cronológico.
     *
     * consumed[] marca los slots ya confirmados en SD, de modo que la
     * compactación final pueda preservar el invariante contiguo
     * [head .. head + count - 1] aunque las filas de un fichero estén
     * intercaladas con las de otros.
     *
     * batchSlots[] recuerda qué slots entraron en el lote para marcarlos
     * solo si Storage_AppendFile() confirma la escritura.
     *
     * batchBuf/batchSlots son static porque Process() solo se ejecuta
     * desde el bucle principal (no es reentrante): así el marco de pila
     * baja de ~1,7 KB a ~0,3 KB y deja margen para f_open (1,3 KB) y
     * las ISR dentro de los 4 KB de pila del enlazador.
     */
    bool consumed[DATA_SECURITY_QUEUE_CAPACITY] = {false};
    static uint16_t batchSlots[DATA_SECURITY_QUEUE_CAPACITY];
    static char batchBuf[DATA_SECURITY_BATCH_BUFFER_SIZE];

    dataSecurityRunning = !flushAll;
    now = HAL_GetTick();
    maxRowsPerCall = flushAll ? DATA_SECURITY_QUEUE_CAPACITY
                              : DATA_SECURITY_BATCH_THRESHOLD;

    /* -----------------------------------------------------
     * 0. Cola vacía: solo vigilamos la recuperación de la SD
     *    para poder retirar la alarma sin esperar al próximo dato.
     * ----------------------------------------------------- */
    if (dataSecurityQueue.count == 0U)
    {
        if (storageAlarmActive &&
            ((uint32_t)(now - storageLastPresenceTick) >=
             DATA_SECURITY_STORAGE_PRESENCE_MS))
        {
            storageLastPresenceTick = now;

            if (Storage_IsCardPresent())
            {
                storageAlarmActive = false;
                storageRetryPending = false;
                storageRetryCount = 0U;
                sdWasPresentLastCheck = true;
                DataSecurity_InvalidateHeaderCache();
                printf("[SECURITY] SD ready again (queue empty)\r\n");
            }
        }

        return;
    }

    /* -----------------------------------------------------
     * 1. Watchdog de extracción en caliente (CMD58 cada 5 s).
     * ----------------------------------------------------- */
    if ((uint32_t)(now - storageLastPresenceTick) >=
        DATA_SECURITY_STORAGE_PRESENCE_MS)
    {
        storageLastPresenceTick = now;

        if (!Storage_IsCardPresent())
        {
            if (sdWasPresentLastCheck)
            {
                storageLastAttemptTick = now;
                printf("[SECURITY] SD removed (pending=%u rows in RAM)\r\n",
                       (unsigned int)dataSecurityQueue.count);
            }

            sdWasPresentLastCheck = false;
            storageAlarmActive = true;
            storageRetryPending = true;
            DataSecurity_InvalidateHeaderCache();
            return;
        }

        if (!sdWasPresentLastCheck)
        {
            /* Tarjeta reinsertada: el montaje puede ser distinto. */
            sdWasPresentLastCheck = true;
            DataSecurity_InvalidateHeaderCache();
            storageRetryPending = false;
            storageRetryCount = 0U;
            printf("[SECURITY] SD reinserted (pending=%u rows)\r\n",
                   (unsigned int)dataSecurityQueue.count);
        }
    }

    /* -----------------------------------------------------
     * 2. ¿Toca drenar?
     *    RUN: solo al alcanzar el umbral de lote (o si hay alarma).
     *    PAUSE: siempre que haya filas.
     * ----------------------------------------------------- */
    if (!flushAll && !storageAlarmActive &&
        (dataSecurityQueue.count < DATA_SECURITY_BATCH_THRESHOLD))
    {
        return;
    }

    /* -----------------------------------------------------
     * 3. Backoff de reintentos cuando hay alarma activa.
     * ----------------------------------------------------- */
    if (storageAlarmActive && storageRetryPending)
    {
        waitMs = (storageRetryCount >= DATA_SECURITY_STORAGE_MAX_RETRIES)
                     ? DATA_SECURITY_STORAGE_RECOVERY_MS
                     : DATA_SECURITY_STORAGE_RETRY_MS;

        if ((uint32_t)(now - storageLastAttemptTick) < waitMs)
        {
            return;
        }
    }

    /* -----------------------------------------------------
     * 4. Escritura con coalescing por fichero.
     *
     *    a) Se toma el primer slot no consumido de la ventana como
     *       fichero objetivo y se garantiza su cabecera.
     *    b) Se acumulan en batchBuf, en orden FIFO, todas las filas
     *       no consumidas de ese mismo fichero (hasta maxRowsPerCall).
     *    c) Un único Storage_AppendFile() por fichero y pasada.
     *    d) Solo si la escritura es OK se marcan los slots; si falla
     *       se activa la alarma y se sale SIN descartar ninguna fila.
     *
     *    Al terminar, se compacta el anillo para eliminar los huecos
     *    dejados por los slots consumidos (también los intercalados).
     * ----------------------------------------------------- */
    while (drainedRows < maxRowsPerCall)
    {
        uint16_t targetIdx = 0U;
        uint16_t targetRow = 0U;   /* offset dentro de la ventana */
        bool targetFound = false;
        uint16_t batchRows = 0U;
        uint16_t batchLen = 0U;
        uint16_t i;

        /* a) Primer slot no consumido de la ventana (orden FIFO). */
        for (i = 0U; i < dataSecurityQueue.count; i++)
        {
            uint16_t idx =
                (uint16_t)((dataSecurityQueue.head + i) %
                           DATA_SECURITY_QUEUE_CAPACITY);

            if (!consumed[idx])
            {
                targetIdx = idx;
                targetRow = i;
                targetFound = true;
                break;
            }
        }

        if (!targetFound)
        {
            break; /* toda la ventana está consumida */
        }

        row = &dataSecurityQueue.rows[targetIdx];

        if (!DataSecurity_EnsureHeader(row))
        {
            /* La fila permanece en la cola: no se marca nada. */
            DataSecurity_RaiseStorageAlarm("header err",
                                           row->filename,
                                           (int)STORAGE_WRITE_ERROR);
            break;
        }

        /* b) Acumular las filas de ese fichero que quepan en batchBuf. */
        for (i = targetRow; i < dataSecurityQueue.count; i++)
        {
            uint16_t idx =
                (uint16_t)((dataSecurityQueue.head + i) %
                           DATA_SECURITY_QUEUE_CAPACITY);
            DataSecurity_CsvRow_t *candidate = &dataSecurityQueue.rows[idx];
            uint16_t lineLength;

            if (consumed[idx])
            {
                continue;
            }

            if ((uint32_t)drainedRows + (uint32_t)batchRows >=
                (uint32_t)maxRowsPerCall)
            {
                break;
            }

            if (strcmp(candidate->filename, row->filename) != 0)
            {
                continue;
            }

            lineLength = (uint16_t)strlen(candidate->line);

            if (((uint32_t)batchLen + (uint32_t)lineLength) >
                DATA_SECURITY_BATCH_BUFFER_SIZE)
            {
                /*
                 * No cabe en este lote. Se corta aquí (break) y NO se
                 * salta a filas posteriores: de lo contrario una fila
                 * posterior del mismo fichero se escribiría antes que
                 * ésta y el CSV quedaría desordenado en el tiempo.
                 * La fila y las siguientes irán en la próxima pasada.
                 */
                break;
            }

            memcpy(&batchBuf[batchLen], candidate->line, (size_t)lineLength);
            batchLen = (uint16_t)(batchLen + lineLength);
            batchSlots[batchRows] = idx;
            batchRows++;
        }

        if (batchRows == 0U)
        {
            /* Sin progreso posible (no debería ocurrir): evitar bucle infinito. */
            break;
        }

        /* c) Una sola apertura/escritura/cierre para todo el lote. */
        Storage_Status_t appendStatus =
            Storage_AppendFile(row->filename, batchBuf, (UINT)batchLen);
        if (appendStatus != STORAGE_OK)
        {
            DataSecurity_RaiseStorageAlarm("write err",
                                           row->filename,
                                           (int)appendStatus);
            break; /* no se marca ningún slot: las filas siguen pendientes */
        }

        /* d) Confirmado en SD: ahora sí se liberan del anillo. */
        for (i = 0U; i < batchRows; i++)
        {
            consumed[batchSlots[i]] = true;
        }

        drainedRows = (uint16_t)(drainedRows + batchRows);
        drainedBytes = (uint16_t)(drainedBytes + batchLen);
        drainedFiles++;
        dataSecurityQueue.written_total += batchRows;

        /* Si se recuperó la SD, se limpia la alarma. */
        storageAlarmActive = false;
        storageRetryPending = false;
        storageRetryCount = 0U;
    }

    /* -----------------------------------------------------
     * 5. Compactación del anillo: se eliminan los slots consumidos
     *    (al frente o intercalados) conservando el orden FIFO de los
     *    pendientes y el invariante [head .. head + count - 1].
     * ----------------------------------------------------- */
    if (drainedRows > 0U)
    {
        uint16_t writeOffset = 0U;
        uint16_t i;

        for (i = 0U; i < dataSecurityQueue.count; i++)
        {
            uint16_t idx =
                (uint16_t)((dataSecurityQueue.head + i) %
                           DATA_SECURITY_QUEUE_CAPACITY);
            uint16_t dst;

            if (consumed[idx])
            {
                continue;
            }

            dst = (uint16_t)((dataSecurityQueue.head + writeOffset) %
                             DATA_SECURITY_QUEUE_CAPACITY);

            if (dst != idx)
            {
                dataSecurityQueue.rows[dst] = dataSecurityQueue.rows[idx];
            }

            writeOffset++;
        }

        dataSecurityQueue.count = writeOffset;

        printf("[SECURITY] drained rows=%u files=%u bytes=%u pending=%u total=%lu\r\n",
               (unsigned int)drainedRows,
               (unsigned int)drainedFiles,
               (unsigned int)drainedBytes,
               (unsigned int)dataSecurityQueue.count,
               (unsigned long)dataSecurityQueue.written_total);
    }
}

/* =========================================================
 * EnqueueCsv: llamado por los drivers para añadir una fila.
 *
 * Si la cola está llena, activa la alarma y descarta la fila
 * entrante (main/AppCore detectará la cola llena y pasará a PAUSE).
 * ------------------------------------------------------- */

bool DataSecurity_EnqueueCsv(const char *filename, const char *header,
                             const char *line)
{
    uint16_t insertIdx;
    DataSecurity_CsvRow_t *row;

    if ((filename == NULL) || (header == NULL) || (line == NULL))
    {
        return false;
    }

    /* Detectar llena y forzar pausa */
    if (dataSecurityQueue.count >= DATA_SECURITY_QUEUE_CAPACITY)
    {
        storageAlarmActive = true;

        printf("[SECURITY] Queue full (%u rows) -> forcing PAUSE\r\n",
               (unsigned int)DATA_SECURITY_QUEUE_CAPACITY);

        return false; /* se descarta la fila entrante; el resto se conserva */
    }

    /* Insertar al final del buffer circular */
    insertIdx = (uint16_t)((dataSecurityQueue.head + dataSecurityQueue.count) %
                           DATA_SECURITY_QUEUE_CAPACITY);

    row = &dataSecurityQueue.rows[insertIdx];

    strncpy(row->filename, filename, sizeof(row->filename) - 1U);
    row->filename[sizeof(row->filename) - 1U] = '\0';

    strncpy(row->header, header, DATA_SECURITY_CSV_HEADER_SIZE - 1U);
    row->header[DATA_SECURITY_CSV_HEADER_SIZE - 1U] = '\0';

    strncpy(row->line, line, sizeof(row->line) - 1U);
    row->line[sizeof(row->line) - 1U] = '\0';

    dataSecurityQueue.count++;

    printf("[SECURITY] queued file=%s pending=%u\r\n",
           row->filename,
           (unsigned int)dataSecurityQueue.count);

    return true;
}

/* =========================================================
 * ForceFlushAllDrivers: llama a ForceFlush() de cada driver
 * registrado (Thermo, API, etc.) sin duplicados.
 * ========================================================= */

void DataSecurity_ForceFlushAllDrivers(void)
{
    static bool s_inForceFlush = false;
    uint8_t i;
    uint8_t j;

    if (s_inForceFlush)
    {
        return;
    }

    s_inForceFlush = true;

    for (i = 0U; i < driverRefCount; i++)
    {
        if (driverRefs[i].driver == NULL)
        {
            continue;
        }

        /* Deduplicar por puntero: un driver compartido por varios puertos
         * solo debe cerrar sus promedios una vez. */
        bool alreadyDone = false;

        for (j = 0U; j < i; j++)
        {
            if (driverRefs[j].driver == driverRefs[i].driver)
            {
                alreadyDone = true;
                break;
            }
        }

        if (alreadyDone)
        {
            continue;
        }

        if (driverRefs[i].driver->ForceFlush != NULL)
        {
            driverRefs[i].driver->ForceFlush();
        }
    }

    printf("[SECURITY] ForceFlushAllDrivers called for %u drivers\r\n",
           (unsigned int)driverRefCount);

    s_inForceFlush = false;
}

/* =========================================================
 * RegisterDriverRef: agrega un puntero de driver a la tabla
 * interna de DataSecurity. Llámalo desde main.c por cada
 * puerto activo, después de PortManager_RegisterPort().
 * ------------------------------------------------------- */

void DataSecurity_RegisterDriverRef(const SensorDriver_t *drv)
{
    uint8_t i;

    if (drv == NULL)
    {
        return;
    }

    /* Ignorar duplicados exactos. */
    for (i = 0U; i < driverRefCount; i++)
    {
        if (driverRefs[i].driver == drv)
        {
            return;
        }
    }

    if (driverRefCount < MAX_DRIVER_REFS)
    {
        driverRefs[driverRefCount].driver = drv;
        driverRefCount++;
        printf("[SECURITY] Registered driver ref: %s %s (total=%u)\r\n",
               drv->family,
               drv->model,
               (unsigned int)driverRefCount);
    }
    else
    {
        printf("[SECURITY] WARNING: max driver refs (%u) reached\r\n",
               (unsigned int)MAX_DRIVER_REFS);
    }
}

void DataSecurity_ClearDriverRefs(void)
{
    memset(driverRefs, 0, sizeof(driverRefs));
    driverRefCount = 0U;
}

/* =========================================================
 * Getters de estado. main.c los usa para LEDs y flujo RUN/PAUSE.
 * ------------------------------------------------------- */

bool DataSecurity_IsQueueEmpty(void)
{
    return (dataSecurityQueue.count == 0U);
}

bool DataSecurity_IsQueueHigh(void)
{

    const uint16_t setLvl = (uint16_t)((DATA_SECURITY_QUEUE_CAPACITY * 3U) / 4U);
    const uint16_t clrLvl = (uint16_t)(DATA_SECURITY_QUEUE_CAPACITY / 2U);

    if (dataSecurityQueue.count >= setLvl)
    {
        queueHigh = true;
    }
    else if (dataSecurityQueue.count <= clrLvl)
    {
        queueHigh = false;
    }
    return queueHigh;
}

bool DataSecurity_IsQueueFull(void)
{
    return (dataSecurityQueue.count >= DATA_SECURITY_QUEUE_CAPACITY);
}

bool DataSecurity_HasStorageAlarm(void)
{
    return storageAlarmActive;
}

DataSecurity_Status_t DataSecurity_GetStatus(void)
{
    DataSecurity_Status_t stat;

    stat.running = dataSecurityRunning;
    stat.sd_ready = sdWasPresentLastCheck;
    stat.sd_safe_to_remove =
        (!dataSecurityRunning &&
         (dataSecurityQueue.count == 0U)); /* seguro en pausa y con la cola vacía */
    stat.storage_alarm = storageAlarmActive;
    stat.active_port_count = driverRefCount;

    return stat;
}

/* =========================================================
 * End of file
 * ========================================================= */
