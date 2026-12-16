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
 * Configura el ID de nodo Thermo (0..127) para un puerto lógico.
 * En tramas TX se envía (deviceId + 128). Si no se llama, cada modelo
 * usa su ID por defecto (42C=42, 43C=43, 48C=48, 48I=49, 49C=49, 49I=50).
 */
void ThermoDriver_SetPortDeviceId(uint8_t port, uint8_t deviceId);

/*
 * Fuerza el cálculo y encolado de los promedios parciales acumulados
 * en RAM (útil al pausar o detener la adquisición con el botón de usuario).
 * Se invoca desde DataSecurity a través del hook .ForceFlush.
 */
void ThermoDriver_ForceFlush(void);

/*
 * Servicio periódico ligero: ejecutar UNA VEZ por loop del while(1).
 *
 * Solo cierra ventanas de promediado de 60 s y descarta conjuntos multigas
 * incompletos. Las filas resultantes se entregan a DataSecurity_EnqueueCsv(),
 * que es quien gestiona la cola RAM, la SD, los reintentos y las cabeceras.
 *
 * Debe llamarse desde el while(1), fuera de callbacks e ISR.
 */
void ThermoDriver_Tick(void);

/* Contadores de diagnóstico del driver. */
typedef struct
{
    uint32_t invalidResponseCount;
    uint32_t outOfRangeCount;
    uint32_t queueOverflowCount;   /* Reservado (lo gestiona DataSecurity) */
    uint32_t formatErrorCount;
    uint32_t storageErrorCount;    /* Reservado (lo gestiona DataSecurity) */
    uint32_t recordsWritten;       /* Reservado (lo cuenta DataSecurity) */
} ThermoDriver_Diagnostics_t;

const ThermoDriver_Diagnostics_t *ThermoDriver_GetDiagnostics(void);

#endif /* THERMO_DRIVER_H */
