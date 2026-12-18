#ifndef PARTISOL_DRIVER_H
#define PARTISOL_DRIVER_H

#include "SensorDriver.h"
#include <stdbool.h>
#include <stdint.h>

/*
 * Driver para Partisol 2025 (muestreo de particulas).
 *
 * El dispositivo opera en modo streaming (RealTime por RS232): no responde a
 * comandos de solicitud, sino que envia lineas CSV constantemente cada vez
 * que se cumple el intervalo configurado en el equipo
 * (Setup -> System -> I/O -> RS232 -> Protocol = RealTime).
 *
 * Formato de linea entrante:
 *   Hora, Fecha, #,Value,#,Value,#,Value...
 *
 * Este driver ignora Hora, Fecha y los codigos PRC (#), y guarda solo los
 * valores numericos en el orden en que llegan, sustituyendo la hora/fecha
 * del dispositivo por el timestamp local del sistema.
 */

#define PARTISOL_MAX_CHANNELS     12U
#define PARTISOL_MAX_LINE_SIZE    256U
#define PARTISOL_COMMAND_PERIOD_MS 3600000U   /* 1 h: casi nunca TX dummy */
#define PARTISOL_COMMAND_TIMEOUT_MS 15000U

extern const SensorDriver_t Partisol2025_Driver;

/* Diagnostico del driver Partisol. */
typedef struct
{
    uint32_t lineCount;       /* Lineas completas recibidas y parseadas */
    uint32_t parseErrorCount; /* Lineas mal formadas o con pocos campos */
    uint32_t queueErrorCount; /* Error al encolar en DataSecurity */
    uint32_t formatErrorCount;/* Error al formatear la fila CSV */
} PartisolDriver_Diagnostics_t;

void PartisolDriver_Init(void);
void PartisolDriver_ForceFlush(void);
void PartisolDriver_Tick(void);

const PartisolDriver_Diagnostics_t *PartisolDriver_GetDiagnostics(void);
const PartisolDriver_Diagnostics_t *PartisolDriver_GetPortDiagnostics(uint8_t port);

#endif /* PARTISOL_DRIVER_H */
