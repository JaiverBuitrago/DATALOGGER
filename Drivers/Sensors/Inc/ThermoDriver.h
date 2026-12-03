#ifndef THERMO_DRIVER_H
#define THERMO_DRIVER_H

#include "SensorDriver.h"
#include <stdbool.h>
#include <stdint.h>

/*
 * Descriptores independientes para cada modelo Thermo.
 *
 * INITCMD y ENDCMD no se manejan como campos separados:
 * cada comando TX ya contiene todos sus bytes en txData.
 */

extern const SensorDriver_t Thermo43C_Driver;
extern const SensorDriver_t Thermo42C_Driver;
extern const SensorDriver_t Thermo48C_Driver;
extern const SensorDriver_t Thermo48I_Driver;
extern const SensorDriver_t Thermo49C_Driver;
extern const SensorDriver_t Thermo49I_Driver;

/*
 * Inicializa las estructuras internas del driver.
 * Debe llamarse después de Storage_Init() y antes de
 * comenzar a procesar respuestas.
 */
void ThermoDriver_Init(void);

/*
 * Fuerza el cálculo y encolado de los promedios parciales acumulados
 * en RAM (útil al pausar o detener la adquisición con el botón de usuario).
 */
void ThermoDriver_ForceFlush(void);

/*
 * Invalida el estado en RAM de las cabeceras CSV creadas.
 * Debe llamarse al remontar o cambiar la tarjeta SD en caliente.
 */
void ThermoDriver_InvalidateHeaders(void);

/*
 * Indica si todos los buffers de lote por puerto están vacíos
 * (no queda ningún registro pendiente de escribir en SD).
 */
bool ThermoDriver_IsQueueEmpty(void);

/*
 * Indica si hubo un fallo de presencia o escritura en SD pendiente de resolver.
 */
bool ThermoDriver_HasStorageAlarm(void);

/*
 * Indica si el buffer de lote de algún puerto alcanzó su capacidad máxima
 * (THERMO_CSV_BUFFER_ROWS filas). Con la SD ausente dispara el auto-pause.
 */
bool ThermoDriver_IsQueueFull(void);


void ThermoDriver_ResetStorageRetry(void);

/*
 * Procesa el cierre de ventanas de promediado y el volcado de los buffers CSV.
 *
 * Cada puerto tiene su propio fichero (P<puerto>_<modelo>.csv) y su propio
 * buffer de lote. En RUN las filas se acumulan en RAM y solo se escribe a la
 * SD al llenarse el buffer del puerto (THERMO_CSV_BUFFER_ROWS, ~15 min).
 * Con flushAll = true (pausa) se vuelca de inmediato todo lo pendiente.
 *
 * Debe llamarse desde el while(1), fuera de callbacks e ISR.
 */
void ThermoDriver_StorageProcess(bool flushAll);

/* Contadores de diagnóstico del driver. */
typedef struct
{
    uint32_t invalidResponseCount;
    uint32_t outOfRangeCount;
    uint32_t queueOverflowCount;
    uint32_t formatErrorCount;
    uint32_t storageErrorCount;
    uint32_t recordsWritten;
} ThermoDriver_Diagnostics_t;

const ThermoDriver_Diagnostics_t *ThermoDriver_GetDiagnostics(void);

#endif /* THERMO_DRIVER_H */
