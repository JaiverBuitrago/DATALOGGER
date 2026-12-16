#ifndef API_DRIVER_H
#define API_DRIVER_H

#include "SensorDriver.h"
#include <stdbool.h>
#include <stdint.h>

/*
 * Descriptores para los analizadores Teledyne API.
 *
 * Cada descriptor fija el modelo, el ID de equipo y el nombre del test
 * que se consulta con "T <id> <gas>". Como cada puerto UART es un enlace
 * punto a punto, dos equipos del mismo modelo pueden repetir el mismo ID
 * en puertos distintos sin conflicto.
 *
 * En esta primera version solo se adquiere la concentracion del gas.
 * Alarmas (W LIST), estado (V MODE) y configuracion quedan para una
 * fase posterior.
 */

extern const SensorDriver_t API400A_Driver;   /* O3  */
extern const SensorDriver_t API400E_Driver;   /* O3  */
extern const SensorDriver_t API100A_Driver;   /* SO2 */
extern const SensorDriver_t API201A_Driver;   /* NH3 */
extern const SensorDriver_t API300EU_Driver;  /* CO  */
extern const SensorDriver_t API300E_Driver;   /* CO  */
extern const SensorDriver_t API200E_Driver;   /* NO2 */
extern const SensorDriver_t API200EU_Driver;  /* NO2 */
extern const SensorDriver_t API101A_Driver;   /* H2S */

/*
 * Inicializa las estructuras internas del driver.
 * Debe llamarse despues de Storage_Init() y antes de
 * comenzar a procesar respuestas.
 */
void APIDriver_Init(void);

/*
 * Configura el ID de equipo Teledyne API para un puerto logico.
 * Formatea la trama TX como "T <id> <gas>\r" y valida el mismo <id> en RX.
 * Si no se llama, usa el ID por defecto del modelo (info->deviceId).
 */
void APIDriver_SetPortDeviceId(uint8_t port, uint16_t deviceId);

/*
 * Fuerza el calculo y encolado de los promedios parciales acumulados
 * en RAM (util al pausar o detener la adquisicion con el boton de usuario).
 * Se invoca desde DataSecurity a traves del hook .ForceFlush.
 */
void APIDriver_ForceFlush(void);

/*
 * Servicio periodico ligero: ejecutar UNA VEZ por loop del while(1).
 *
 * Solo cierra ventanas de promediado de 60 s y descarta conjuntos multigas
 * incompletos. Las filas resultantes se entregan a DataSecurity_EnqueueCsv(),
 * que es quien gestiona la cola RAM, la SD, los reintentos y las cabeceras.
 *
 * Debe llamarse desde el while(1), fuera de callbacks e ISR.
 */
void APIDriver_Tick(void);

/* Contadores de diagnostico del driver. */
typedef struct
{
    uint32_t responseCount;       /* Respuestas T reconocidas (incluye XXXX) */
    uint32_t parseErrorCount;     /* Tramas mal formadas o de otro equipo */
    uint32_t invalidValueCount;   /* Valor numerico invalido (no XXXX) */
    uint32_t warmupCount;         /* Respuestas XXXX (analizador iniciando/calentando) */
    uint32_t outOfRangeCount;     /* Valor numerico fuera del rango fisico */
    uint32_t queueOverflowCount;  /* Reservado (lo gestiona DataSecurity) */
    uint32_t formatErrorCount;    /* Error al formatear la fila CSV */
    uint32_t storageErrorCount;   /* Reservado (lo gestiona DataSecurity) */
    uint32_t recordsWritten;      /* Reservado (lo cuenta DataSecurity) */
} APIDriver_Diagnostics_t;

const APIDriver_Diagnostics_t *APIDriver_GetDiagnostics(void);

#endif /* API_DRIVER_H */
