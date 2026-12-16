#ifndef BAM1020_DRIVER_H
#define BAM1020_DRIVER_H

#include "SensorDriver.h"
#include <stdbool.h>
#include <stdint.h>

/*
 * Driver del monitor de partículas Met One BAM-1020.
 *
 * Protocolo: modo terminal (Generación 2), comandos numéricos ASCII.
 * Secuencia de entrada: enviar 3 CR (0x0D) consecutivos -> el BAM responde '*'.
 * Consulta de datos: enviar '3' + CR -> reporte de datos nuevos (CSV) terminado en '*'.
 *
 * El driver NO usa malloc/calloc. Todos los buffers son estaticos.
 * El driver NO escribe en la SD: entrega filas a DataSecurity_EnqueueCsv().
 */

extern const SensorDriver_t BAM1020_Driver;

/* Inicializa estructuras internas. Llamar una vez tras Storage_Init(). */
void BAM1020Driver_Init(void);

/* Reinicia el estado del handshake de modo terminal (no bloqueante).
 * El handshake (3 CR -> *) se ejecuta por PortManager via bam1020_commands[0]. */
void BAM1020Driver_EnterTerminal(void);

/* Servicio periodico (una vez por while(1), fuera de ISR). */
void BAM1020Driver_Tick(void);

/* Cierra y encola promedios parciales pendientes (hook .ForceFlush). */
void BAM1020Driver_ForceFlush(void);

/* Diagnosticos del driver. */
typedef struct
{
    uint32_t noNewDataCount;
    uint32_t invalidResponseCount;
    uint32_t outOfRangeCount;
    uint32_t formatErrorCount;
    uint32_t recordsWritten;
    uint32_t queueErrorCount;
} BAM1020Driver_Diagnostics_t;

const BAM1020Driver_Diagnostics_t *BAM1020Driver_GetDiagnostics(void);

#endif /* BAM1020_DRIVER_H */
