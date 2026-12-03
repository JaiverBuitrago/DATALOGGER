#ifndef PORT_MANAGER_H
#define PORT_MANAGER_H

#include "stm32h5xx_hal.h"
#include "SensorDriver.h"

#include <stdint.h>
#include <stdbool.h>

/* =========================================================
 * Configuración general
 * ========================================================= */

#define TOTAL_PORTS             5U

/* Memoria RX total:
 * Incluye los dos bloques A/B de todos los puertos.
 */
#define MAX_TOTAL_RX_MEMORY     2048U

/* Cantidad máxima de comandos registrados entre todos
 * los puertos.
 */
#define MAX_COMMANDS_TOTAL      32U


/* =========================================================
 * Puertos lógicos
 * ========================================================= */

typedef enum
{
    PORT_1 = 0,
    PORT_2,
    PORT_3,
    PORT_4,
    PORT_5

} PortIndex_t;


/* =========================================================
 * Funciones públicas
 * ========================================================= */

void PortManager_Init(void);

bool PortManager_RegisterPort(
    PortIndex_t index,
    const SensorDriver_t *driver
);

/*
 * Notifica al PortManager que la adquisición se reanudó tras una pausa.
 * Marca los comandos registrados para ejecución inmediata (con guardia anti-spam).
 */
void PortManager_OnResume(void);

void PortManager_OnPause(void);

void PortManager_Process(void);

#endif
