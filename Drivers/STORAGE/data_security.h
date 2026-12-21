#ifndef DATA_SECURITY_H
#define DATA_SECURITY_H

#include "storage.h"
#include "SensorDriver.h"
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

/* =========================================================
 * Tamaño de la cabecera CSV.
 * La cabecera del Thermo 42C es: "timestamp,NO,NO2,NOX,unit,valid_pct\r\n"
 * son 37 caracteres + 1 null = 38 bytes. Se reserva 48 para holgura.
 * ========================================================= */

#define DATA_SECURITY_CSV_HEADER_SIZE   128U
#define DATA_SECURITY_CSV_LINE_SIZE     160U

/* =========================================================
 * Registro único de una fila CSV en la cola circular.
 * Almacena filename, header y la línea de datos en memoria interna
 * del propio registro (sin punteros dinámicos ni malloc).
 * ========================================================= */

typedef struct
{
    char filename[24];      /* "P1_T42C.csv" o "P5_API400A.csv" */
    char header[DATA_SECURITY_CSV_HEADER_SIZE]; /* cab. ej. "timestamp,NO,..." */
    char line[DATA_SECURITY_CSV_LINE_SIZE];     /* fila CSV completa formateada */
} DataSecurity_CsvRow_t;

/* =========================================================
 * Estado resumido de la capa DataSecurity.
 * Usado por main.c para LEDs y telemetría.
 * ========================================================= */

typedef struct
{
    bool running;          /* estado RUN / PAUSE global */
    bool sd_ready;         /* ¿Tarjeta SD presente según el último sondeo? */
    bool sd_safe_to_remove;/* ¿Es seguro retirar la SD ahora? */
    bool storage_alarm;    /* ¿Falló escritura/presencia SD y hay datos pendientes? */
    uint8_t active_port_count; /* puertos con driver registrados */
} DataSecurity_Status_t;

/* =========================================================
 * Prototypes públicos
 * ========================================================= */

/* Reset de la cola, alarma y caché de cabeceras.
 * Debe llamarse UNA VEZ al arranque, después de Storage_Init(). */
void DataSecurity_Init(void);

/* Ejecutar UNA VEZ por loop, fuera de callbacks e ISR.
 *
 * flushAll == false (RUN): acumula en la cola circular y escribe en la SD
 *   por lotes cuando hay DATA_SECURITY_BATCH_THRESHOLD filas o más, o
 *   inmediatamente si había alarma y la SD volvió.
 * flushAll == true (PAUSE): vacía toda la cola (count > 0) de inmediato.
 *
 * Ante cualquier fallo de escritura NO descarta filas: activa la alarma y
 * aplica backoff (1 s hasta 3 intentos, luego cada 5 s) reintentando con
 * Storage_Remount(). */
void DataSecurity_Process(bool flushAll);

/* Getter del estado - usa en main para LEDs, logs, etc. */
DataSecurity_Status_t DataSecurity_GetStatus(void);

/* -------------------------------------------------------
 * Enqueue: el driver le pasa una línea ya formateada.
 * Devuelve true si la fila se encoló correctamente; false si
 * algún puntero es NULL o la cola está llena (tras activar la
 * alarma y llamar a ForceFlushAllDrivers()).
 * ------------------------------------------------------- */
bool DataSecurity_EnqueueCsv(
    const char *filename,
    const char *header,
    const char *line
);

/* -------------------------------------------------------
 * Hook estándar que cada driver debe exponer:
 * void (*ForceFlush)(void);
 * DataSecurity lo llama al pasar de RUN a PAUSE para vaciar
 * promedios parciales sin saber internos del driver.
 * ------------------------------------------------------- */
void DataSecurity_ForceFlushAllDrivers(void);

/* -------------------------------------------------------
 * Registro de drivers para ForceFlushAllDrivers().
 * Llamar una vez por cada puerto activo (main.c / PortManager).
 * ------------------------------------------------------- */
void DataSecurity_RegisterDriverRef(const SensorDriver_t *drv);
void DataSecurity_ClearDriverRefs(void);

/* -------------------------------------------------------
 * Consultas de estado usadas por main.c.
 * ------------------------------------------------------- */
bool DataSecurity_IsQueueEmpty(void);
bool DataSecurity_IsQueueFull(void);
bool DataSecurity_IsQueueHigh(void); /* >=75% (set), <=50% (clear) con histeresis */
bool DataSecurity_HasStorageAlarm(void);

/* -------------------------------------------------------
 * Invalida la caché de "fichero con cabecera ya verificada".
 * Debe llamarse tras un remontaje explícito de la SD
 * (main.c en PAUSE -> RUN o tras Storage_DeInit()).
 * ------------------------------------------------------- */
void DataSecurity_InvalidateHeaderCache(void);

#endif /* DATA_SECURITY_H */
