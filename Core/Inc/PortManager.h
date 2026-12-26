#ifndef PORT_MANAGER_H
#define PORT_MANAGER_H

#include "stm32h5xx_hal.h"
#include "SensorDriver.h"

#include <stdint.h>
#include <stdbool.h>

/* =========================================================
 * Configuración general
 * ========================================================= */

#define TOTAL_PORTS             10U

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
    PORT_USB,
    PORT_ETH

} PortIndex_t;

typedef enum
{
    PORT_MODE_RS232 = 0,
    PORT_MODE_RS485_GPIO_DE,
    PORT_MODE_RS485_RX_ONLY,
    PORT_MODE_USB_CDC,
    PORT_MODE_ETH_TCP,
    PORT_MODE_ETH_UDP

} PortTransportMode_t;

typedef struct
{
    uint8_t  remoteIp[4];
    uint16_t remotePort;
    uint16_t localPort;

} PortEthEndpoint_t;

typedef struct
{
    bool                  active;
    const SensorDriver_t *driver;
    PortTransportMode_t   transportMode;
    uint8_t               state;
    bool                  isError;

} PortStatusSnapshot_t;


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

void PortManager_ConfigureEthEndpoint(
    PortIndex_t port,
    const PortEthEndpoint_t *endpoint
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

void PortManager_ResetAll(void);

uint8_t PortManager_GetActivePortCount(void);

bool PortManager_GetPortSnapshot(
    PortIndex_t port,
    PortStatusSnapshot_t *out
);

void PortManager_Process(void);

void PortManager_ProcessCustomCmd(void);

typedef struct
{
    uint32_t baud;
    uint8_t  dataBits;   /* 7 or 8 */
    uint8_t  parity;     /* 0='N', 1='E', 2='O' */
    uint8_t  stopBits;   /* 1 or 2 */
} PortCommParams_t;

bool PortManager_GetPortComm(uint8_t portIdx, PortCommParams_t *out);

bool PortManager_SetPortComm(uint8_t portIdx, const PortCommParams_t *params);

#define PORT_CUSTOM_CMD_MAX_LEN  (64U)
#define PORT_CUSTOM_RSP_MAX_LEN  (128U)

#define PORT_CUSTOM_ST_NONE      (0U)
#define PORT_CUSTOM_ST_PENDING   (1U)
#define PORT_CUSTOM_ST_OK        (2U)
#define PORT_CUSTOM_ST_TIMEOUT   (3U)
#define PORT_CUSTOM_ST_ERROR     (4U)

bool PortManager_EnqueueCustomCmd(
    uint8_t portIdx,
    const uint8_t *cmd,
    uint16_t cmdLen,
    uint32_t timeoutMs
);

bool PortManager_IsCustomCmdBusy(uint8_t portIdx);

bool PortManager_GetLastCustomRsp(
    uint8_t portIdx,
    uint8_t *outBuf,
    uint16_t outCap,
    uint16_t *outLen,
    uint8_t *outStatus
);

#endif
