#ifndef PORT_MANAGER_H
#define PORT_MANAGER_H

#include "stm32h5xx_hal.h"
#include "SensorDriver.h"

#include <stdint.h>
#include <stdbool.h>

/* =========================================================
 * Configuración general
 * ========================================================= */

#define TOTAL_PORTS             9U

/* Memoria RX total:
 * Incluye los dos bloques A/B de todos los puertos.
 */
#define MAX_TOTAL_RX_MEMORY     6144U

/* Cantidad máxima de comandos registrados entre todos
 * los puertos.
 */
#define MAX_COMMANDS_TOTAL      40U

#define PORT_NONE               0xFFU


/* =========================================================
 * Puertos lógicos
 * ========================================================= */

typedef enum
{
    PORT_1 = 0,
    PORT_2,
    PORT_3,
    PORT_4,
    PORT_5,
    PORT_485,
    PORT_485_2,
    PORT_485_3,
    PORT_USB

} PortIndex_t;

typedef enum
{
    PORT_MODE_RS232 = 0,
    PORT_MODE_RS485_GPIO_DE,
    PORT_MODE_RS485_RX_ONLY,
    PORT_MODE_USB_CDC

} PortTransportMode_t;


/* =========================================================
 * Funciones públicas
 * ========================================================= */

void PortManager_Init(void);

void PortManager_ConfigureTransport(
    PortIndex_t port,
    PortTransportMode_t mode,
    GPIO_TypeDef *dePort,
    uint16_t dePin
);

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
