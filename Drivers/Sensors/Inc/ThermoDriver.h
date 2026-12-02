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
 * Indica si la cola de registros pendientes por escribir en SD está vacía.
 */
bool ThermoDriver_IsQueueEmpty(void);

/*
 * Indica si hubo un fallo de presencia o escritura en SD pendiente de resolver.
 */
bool ThermoDriver_HasStorageAlarm(void);

/*
 * Indica si la cola de registros pendientes en RAM alcanzó su capacidad máxima.
 */
bool ThermoDriver_IsQueueFull(void);


void ThermoDriver_ResetStorageRetry(void);

/*
 * Procesa el cierre de ventanas de promediado y como máximo
 * un registro CSV por llamada.
 * Debe llamarse desde el while(1), fuera de callbacks e ISR.
 */
void ThermoDriver_StorageProcess(void);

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
