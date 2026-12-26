#include "PortManager.h"
#include "AlarmManager.h"
#include "UsbTransport.h"
#include "EthTransport.h"
#include <stdio.h>
#include <string.h>

/* =========================================================
 * Configuración interna
 * ========================================================= */

#define PORT_NO_COMMAND                   0xFFFFU
#define PORT_MANAGER_RESUME_COOLDOWN_MS   2000U
#define PORT_MANAGER_RS485_TURNAROUND_MS  30U
#define STREAM_RX_IDLE_GAP_MS             20U


/* =========================================================
 * UART handles declarados en main.c
 * ========================================================= */

extern UART_HandleTypeDef huart4;
extern UART_HandleTypeDef huart5;
extern UART_HandleTypeDef huart6;
extern UART_HandleTypeDef huart7;
extern UART_HandleTypeDef huart9;
extern UART_HandleTypeDef hlpuart1;


/* =========================================================
 * Asociación entre puertos lógicos y UART físicas
 * ========================================================= */

static UART_HandleTypeDef * const portUarts[TOTAL_PORTS] =
{
    &huart4,
    &huart5,
    &huart6,
    &huart7,
    &huart9,
    &hlpuart1,
    &hlpuart1,
    &hlpuart1,
    NULL,
    NULL
};


/* =========================================================
 * Estados del puerto
 * ========================================================= */

typedef enum
{
    PORT_OFF,
    PORT_IDLE,
    PORT_TX,
    PORT_WAIT_RX,
    PORT_DATA_READY,
    PORT_TIMEOUT,
    PORT_ERROR

} PortState_t;


/* =========================================================
 * Información de ejecución de cada comando
 * ========================================================= */

typedef struct
{
    const SensorCommand_t *config;

    uint8_t *rxBufferA;
    uint8_t *rxBufferB;

    uint32_t lastExecution;

    bool pending;
    bool useBufferB;

} CommandRuntime_t;


/* =========================================================
 * Abstracción de transporte por puerto (UART / USB CDC)
 * ========================================================= */

typedef struct PortContainer PortContainer_t;

typedef struct
{
    bool (*Init)(PortContainer_t *port, const SensorDriver_t *driver, bool sharesUart);
    void (*StartTx)(PortContainer_t *port, const SensorCommand_t *config, const uint8_t *txData, uint16_t txLength);
    bool (*ArmRx)(PortContainer_t *port, const SensorCommand_t *config, bool flushBeforeArm);
    void (*Poll)(PortContainer_t *port, uint32_t currentTime);
    bool (*Abort)(PortContainer_t *port);

} PortTransportOps_t;


/* =========================================================
 * Información interna de cada puerto
 * ========================================================= */

struct PortContainer
{
    UART_HandleTypeDef *huart;

    const SensorDriver_t *driver;

    CommandRuntime_t *commands;

    uint16_t commandCount;

    volatile uint16_t currentCommand;


    /* Bloques RX */

    uint8_t *rxBufferA;
    uint8_t *rxBufferB;

    uint32_t rxBlockSize;

    uint8_t *activeRxBuffer;


    /* Ranura Ping-Pong lista para procesamiento */

    uint8_t *readyRxBuffer;

    uint16_t readyLength;

    void (*readyCallback)(
        uint8_t port,
        const uint8_t *data,
        uint16_t length
    );

    bool processPending;


    /* Información de recepción y transmisión */

    volatile uint16_t receivedLength;

    uint16_t scanOffset;

    volatile bool txActive;
    volatile bool txComplete;

    volatile bool rxComplete;
    volatile bool rxError;
    volatile bool rxDmaActive;
    volatile bool rxBufferFull;

    volatile uint32_t uartErrorCode;


    /* Temporización */

    volatile uint32_t responseStartTick;
    uint32_t lastStreamRxByteTick;


    /* Máquina de estados */

    volatile PortState_t state;


    /* Transporte físico (RS232 / RS485 Half-Duplex / RX-only / USB CDC / ETH) */

    PortTransportMode_t transportMode;

    const PortTransportOps_t *transportOps;

    GPIO_TypeDef *dePort;

    uint16_t dePin;

    PortEthEndpoint_t ethEndpoint;

    bool ethEndpointConfigured;

};


/* =========================================================
 * Arbitraje de bus físico por UART (RS-485 multi-drop)
 * ========================================================= */

typedef struct
{
    UART_HandleTypeDef *huart;
    volatile bool       busBusy;
    volatile bool       isShared;
    bool                hasActivity;
    volatile uint8_t    activeLogicalPort;
    uint32_t            lastBusActivityTick;
    uint32_t            turnaroundMs;
} PhysicalBusState_t;


/* =========================================================
 * Pools de memoria estática
 * ========================================================= */

/* Pool RX global: bloques A y B */

static uint8_t rxMemory[MAX_TOTAL_RX_MEMORY] __attribute__((aligned(4)));

/* Pool de estructuras runtime */

static CommandRuntime_t commandMemory[MAX_COMMANDS_TOTAL];


/* =========================================================
 * Contenedores de puertos
 * ========================================================= */

static PortContainer_t ports[TOTAL_PORTS];

static PhysicalBusState_t physicalBuses[TOTAL_PORTS];


/* =========================================================
 * Contadores de memoria y control de reanudación
 * ========================================================= */

static uint32_t rxMemoryUsed = 0U;

static uint32_t commandMemoryUsed = 0U;

static uint32_t lastResumeTick = 0U;

static bool hasResumedOnce = false;


/* =========================================================
 * Slot compartido one-shot para comandos custom remotos
 * ========================================================= */

#define PORT_CUSTOM_COMMAND      (0xFFFEU)
#define PORT_CUSTOM_TIMEOUT_DEF  (500U)
#define PORT_CUSTOM_TIMEOUT_MAX  (10000U)

typedef struct
{
    bool             pending;
    bool             inFlight;
    bool             hasResult;
    uint8_t          portIdx;
    uint8_t          status;
    uint16_t         txLen;
    uint16_t         rspLen;
    uint8_t          txBuf[PORT_CUSTOM_CMD_MAX_LEN];
    uint8_t          rspBuf[PORT_CUSTOM_RSP_MAX_LEN] __attribute__((aligned(4)));
    SensorCommand_t  cmdCfg;
    CommandRuntime_t runtime;
} PortCustomCmdSlot_t;

static PortCustomCmdSlot_t s_customCmd;

typedef struct
{
    bool             valid;
    PortCommParams_t params;
} PortCommOverride_t;

static PortCommOverride_t s_portCommOverride[TOTAL_PORTS];

static uint32_t PortManager_EncodeHalWordLength(uint8_t dataBits, uint8_t parity)
{
    if (parity != 0U)
    {
        return (dataBits == 7U) ? UART_WORDLENGTH_8B : UART_WORDLENGTH_9B;
    }

    return (dataBits == 7U) ? UART_WORDLENGTH_7B : UART_WORDLENGTH_8B;
}

static uint8_t PortManager_DecodeDataBits(uint32_t wordLength, uint32_t halParity)
{
    if (halParity != UART_PARITY_NONE)
    {
        if (wordLength == UART_WORDLENGTH_8B)
        {
            return 7U;
        }
        return 8U;
    }

    return (wordLength == UART_WORDLENGTH_7B) ? 7U : 8U;
}

static uint8_t PortManager_DecodeParity(uint32_t halParity)
{
    if (halParity == UART_PARITY_EVEN)
    {
        return 1U;
    }
    if (halParity == UART_PARITY_ODD)
    {
        return 2U;
    }
    return 0U;
}

static uint8_t PortManager_DecodeStopBits(uint32_t halStopBits)
{
    return (halStopBits == UART_STOPBITS_2) ? 2U : 1U;
}

static void PortManager_ApplyUsbCommParams(const PortCommParams_t *params)
{
    uint32_t stopBits = (params->stopBits == 2U) ? 2U : 0U;
    uint32_t parity   = (params->parity == 1U) ? 2U
                      : ((params->parity == 2U) ? 1U : 0U);

    UsbTransport_ConfigureLine(params->baud, (uint32_t)params->dataBits, stopBits, parity);
}

static CommandRuntime_t *PortManager_GetCurrentRuntime(
    PortContainer_t *port
)
{
    if (port == NULL)
    {
        return NULL;
    }

    if (port->currentCommand == PORT_CUSTOM_COMMAND)
    {
        return &s_customCmd.runtime;
    }

    if (port->currentCommand < port->commandCount)
    {
        return &port->commands[port->currentCommand];
    }

    return NULL;
}


/* =========================================================
 * Prototipos internos
 * ========================================================= */

static void PortManager_UpdatePending(
    PortContainer_t *port,
    uint32_t currentTime
);

static void PortManager_SelectCommand(
    PortContainer_t *port,
    uint32_t currentTime
);

static void PortManager_StartCommand(
    PortContainer_t *port
);

static void PortManager_ProcessPort(
    PortContainer_t *port,
    uint32_t currentTime
);

static void PortManager_ScanTerminator(
    PortContainer_t *port,
    const SensorCommand_t *config
);

static bool PortManager_AbortTransaction(
    PortContainer_t *port
);

static void PortManager_ReleaseCommand(
    PortContainer_t *port
);

static PortContainer_t *PortManager_FindPortByUart(
    UART_HandleTypeDef *huart
);

static void PortManager_SetRs485De(
    const PortContainer_t *port,
    bool assertTx
);

static HAL_StatusTypeDef PortManager_ArmRxDma(
    PortContainer_t *port,
    const SensorCommand_t *config,
    bool flushBeforeArm
);

static bool UartTransport_Init(
    PortContainer_t *port,
    const SensorDriver_t *driver,
    bool sharesUart
);

static void UartTransport_StartTx(
    PortContainer_t *port,
    const SensorCommand_t *config,
    const uint8_t *txData,
    uint16_t txLength
);

static bool UartTransport_ArmRx(
    PortContainer_t *port,
    const SensorCommand_t *config,
    bool flushBeforeArm
);

static void UartTransport_Poll(
    PortContainer_t *port,
    uint32_t currentTime
);

static bool UartTransport_Abort(
    PortContainer_t *port
);

static bool UsbPort_Init(
    PortContainer_t *port,
    const SensorDriver_t *driver,
    bool sharesUart
);

static void UsbPort_StartTx(
    PortContainer_t *port,
    const SensorCommand_t *config,
    const uint8_t *txData,
    uint16_t txLength
);

static bool UsbPort_ArmRx(
    PortContainer_t *port,
    const SensorCommand_t *config,
    bool flushBeforeArm
);

static void UsbPort_Poll(
    PortContainer_t *port,
    uint32_t currentTime
);

static bool UsbPort_Abort(
    PortContainer_t *port
);

static bool EthPort_Init(
    PortContainer_t *port,
    const SensorDriver_t *driver,
    bool sharesUart
);

static void EthPort_StartTx(
    PortContainer_t *port,
    const SensorCommand_t *config,
    const uint8_t *txData,
    uint16_t txLength
);

static bool EthPort_ArmRx(
    PortContainer_t *port,
    const SensorCommand_t *config,
    bool flushBeforeArm
);

static void EthPort_Poll(
    PortContainer_t *port,
    uint32_t currentTime
);

static bool EthPort_Abort(
    PortContainer_t *port
);

static const PortTransportOps_t s_uartTransportOps =
{
    .Init    = UartTransport_Init,
    .StartTx = UartTransport_StartTx,
    .ArmRx   = UartTransport_ArmRx,
    .Poll    = UartTransport_Poll,
    .Abort   = UartTransport_Abort
};

static const PortTransportOps_t s_usbTransportOps =
{
    .Init    = UsbPort_Init,
    .StartTx = UsbPort_StartTx,
    .ArmRx   = UsbPort_ArmRx,
    .Poll    = UsbPort_Poll,
    .Abort   = UsbPort_Abort
};

static const PortTransportOps_t s_ethTransportOps =
{
    .Init    = EthPort_Init,
    .StartTx = EthPort_StartTx,
    .ArmRx   = EthPort_ArmRx,
    .Poll    = EthPort_Poll,
    .Abort   = EthPort_Abort
};


/* =========================================================
 * Helpers de modo de transporte
 * ========================================================= */

static bool PortManager_IsUartMode(PortTransportMode_t mode)
{
    return (mode == PORT_MODE_RS232) ||
           (mode == PORT_MODE_RS485_GPIO_DE) ||
           (mode == PORT_MODE_RS485_RX_ONLY);
}

static bool PortManager_IsEthMode(PortTransportMode_t mode)
{
    return (mode == PORT_MODE_ETH_TCP) ||
           (mode == PORT_MODE_ETH_UDP);
}

static bool PortManager_IsStreamMode(PortTransportMode_t mode)
{
    return (mode == PORT_MODE_USB_CDC) ||
           PortManager_IsEthMode(mode);
}


/* =========================================================
 * Helpers de bus físico
 * ========================================================= */

static PhysicalBusState_t *PortManager_FindPhysicalBus(
    UART_HandleTypeDef *huart
)
{
    if (huart == NULL)
    {
        return NULL;
    }

    for (uint8_t i = 0U; i < TOTAL_PORTS; i++)
    {
        if (physicalBuses[i].huart == huart)
        {
            return &physicalBuses[i];
        }
    }

    return NULL;
}

static PhysicalBusState_t *PortManager_GetOrCreatePhysicalBus(
    UART_HandleTypeDef *huart
)
{
    PhysicalBusState_t *bus = PortManager_FindPhysicalBus(huart);

    if ((bus != NULL) || (huart == NULL))
    {
        return bus;
    }

    for (uint8_t i = 0U; i < TOTAL_PORTS; i++)
    {
        if (physicalBuses[i].huart == NULL)
        {
            physicalBuses[i].huart               = huart;
            physicalBuses[i].busBusy             = false;
            physicalBuses[i].isShared            = false;
            physicalBuses[i].hasActivity         = false;
            physicalBuses[i].activeLogicalPort   = PORT_NONE;
            physicalBuses[i].lastBusActivityTick = 0U;
            physicalBuses[i].turnaroundMs        = PORT_MANAGER_RS485_TURNAROUND_MS;
            return &physicalBuses[i];
        }
    }

    return NULL;
}


/* =========================================================
 * Inicialización
 * ========================================================= */

void PortManager_Init(void)
{
    memset(rxMemory, 0, sizeof(rxMemory));

    memset(commandMemory, 0, sizeof(commandMemory));

    memset(ports, 0, sizeof(ports));

    memset(physicalBuses, 0, sizeof(physicalBuses));

    rxMemoryUsed = 0U;

    commandMemoryUsed = 0U;

    lastResumeTick = 0U;

    hasResumedOnce = false;

    memset(&s_customCmd, 0, sizeof(s_customCmd));

    for (uint8_t i = 0U; i < TOTAL_PORTS; i++)
    {
        ports[i].state = PORT_OFF;

        ports[i].currentCommand = PORT_NO_COMMAND;

        physicalBuses[i].activeLogicalPort = PORT_NONE;
        physicalBuses[i].turnaroundMs      = PORT_MANAGER_RS485_TURNAROUND_MS;
    }
}

void PortManager_ConfigureTransport(
    PortIndex_t port,
    PortTransportMode_t mode,
    GPIO_TypeDef *dePort,
    uint16_t dePin
)
{
    if ((uint32_t)port >= TOTAL_PORTS)
    {
        return;
    }

    if (PortManager_IsStreamMode(mode))
    {
        ports[port].transportMode = mode;
        ports[port].dePort        = NULL;
        ports[port].dePin         = 0U;
        return;
    }

    ports[port].transportMode = mode;
    ports[port].dePort        = dePort;
    ports[port].dePin         = dePin;

    {
        PhysicalBusState_t *bus = PortManager_FindPhysicalBus(ports[port].huart);

        if ((bus == NULL) || (!bus->busBusy) || (bus->activeLogicalPort == (uint8_t)port))
        {
            PortManager_SetRs485De(&ports[port], false);
        }
    }
}

void PortManager_ConfigureEthEndpoint(
    PortIndex_t port,
    const PortEthEndpoint_t *endpoint
)
{
    if (((uint32_t)port >= TOTAL_PORTS) || (endpoint == NULL))
    {
        return;
    }

    ports[port].ethEndpoint           = *endpoint;
    ports[port].ethEndpointConfigured = true;

    if (PortManager_IsEthMode(ports[port].transportMode) &&
        (ports[port].state != PORT_OFF))
    {
        EthEndpointConfig_t epCfg;

        epCfg.proto = (ports[port].transportMode == PORT_MODE_ETH_UDP)
            ? ETH_PROTO_UDP
            : ETH_PROTO_TCP;
        memcpy(epCfg.remoteIp, endpoint->remoteIp, sizeof(epCfg.remoteIp));
        epCfg.remotePort = endpoint->remotePort;
        epCfg.localPort  = endpoint->localPort;

        EthTransport_SetEndpoint(&epCfg);
    }
}

static void PortManager_SetRs485De(
    const PortContainer_t *port,
    bool assertTx
)
{
    if ((port == NULL) || (port->dePort == NULL))
    {
        return;
    }

    if (port->transportMode == PORT_MODE_RS485_GPIO_DE)
    {
        HAL_GPIO_WritePin(
            port->dePort,
            port->dePin,
            assertTx ? GPIO_PIN_SET : GPIO_PIN_RESET
        );
    }
    else if (port->transportMode == PORT_MODE_RS485_RX_ONLY)
    {
        HAL_GPIO_WritePin(
            port->dePort,
            port->dePin,
            GPIO_PIN_RESET
        );
    }
}

static HAL_StatusTypeDef PortManager_ArmRxDma(
    PortContainer_t *port,
    const SensorCommand_t *config,
    bool flushBeforeArm
)
{
    uint16_t rxLength;

    if ((port == NULL) || (port->huart == NULL) ||
        (config == NULL) || (port->activeRxBuffer == NULL))
    {
        return HAL_ERROR;
    }

    rxLength = (config->rxMode == SENSOR_RX_FIXED_LENGTH)
        ? config->responseLength
        : config->maxResponseSize;

    if (flushBeforeArm)
    {
        __HAL_UART_FLUSH_DRREGISTER(port->huart);
        __HAL_UART_CLEAR_FLAG(
            port->huart,
            UART_CLEAR_OREF |
            UART_CLEAR_FEF  |
            UART_CLEAR_NEF  |
            UART_CLEAR_PEF  |
            UART_CLEAR_IDLEF
        );
    }

    if (config->rxMode == SENSOR_RX_FIXED_LENGTH)
    {
        return HAL_UART_Receive_DMA(
            port->huart,
            port->activeRxBuffer,
            rxLength
        );
    }

    return HAL_UARTEx_ReceiveToIdle_DMA(
        port->huart,
        port->activeRxBuffer,
        rxLength
    );
}


/* =========================================================
 * Implementación de transporte UART (RS232 / RS485)
 * ========================================================= */

static bool UartTransport_Init(
    PortContainer_t *port,
    const SensorDriver_t *driver,
    bool sharesUart
)
{
    UART_HandleTypeDef *huart;
    PhysicalBusState_t *bus;

    if ((port == NULL) || (port->huart == NULL) || (driver == NULL))
    {
        return false;
    }

    huart = port->huart;

    if (!sharesUart)
    {
        uint8_t portIdx = (uint8_t)(port - &ports[0]);

        if ((portIdx < TOTAL_PORTS) && s_portCommOverride[portIdx].valid)
        {
            const PortCommParams_t *ov = &s_portCommOverride[portIdx].params;
            huart->Init.BaudRate   = ov->baud;
            huart->Init.WordLength = PortManager_EncodeHalWordLength(ov->dataBits, ov->parity);
            huart->Init.StopBits   = (ov->stopBits == 2U) ? UART_STOPBITS_2 : UART_STOPBITS_1;
            huart->Init.Parity     = (ov->parity == 1U) ? UART_PARITY_EVEN
                                   : ((ov->parity == 2U) ? UART_PARITY_ODD : UART_PARITY_NONE);
        }
        else
        {
            huart->Init.BaudRate   = driver->baudRate;
            huart->Init.WordLength = driver->wordLength;
            huart->Init.StopBits   = driver->stopBits;
            huart->Init.Parity     = driver->parity;
        }

        if (HAL_UART_Init(huart) != HAL_OK)
        {
            return false;
        }

        if (HAL_UARTEx_DisableFifoMode(huart) != HAL_OK)
        {
            return false;
        }
    }

    bus = PortManager_GetOrCreatePhysicalBus(huart);

    if (bus == NULL)
    {
        return false;
    }

    if (sharesUart)
    {
        bus->isShared = true;
    }

    return true;
}

static bool UartTransport_ArmRx(
    PortContainer_t *port,
    const SensorCommand_t *config,
    bool flushBeforeArm
)
{
    if (PortManager_ArmRxDma(port, config, flushBeforeArm) != HAL_OK)
    {
        if ((port != NULL) && (port->huart != NULL))
        {
            port->uartErrorCode = HAL_UART_GetError(port->huart);
        }
        return false;
    }

    return true;
}

static void UartTransport_StartTx(
    PortContainer_t *port,
    const SensorCommand_t *config,
    const uint8_t *txData,
    uint16_t txLength
)
{
    HAL_StatusTypeDef status;

    /* RS485 Half-Duplex (GPIO DE): transmitir primero con DE=1,
     * y en HAL_UART_TxCpltCallback bajar DE=0, limpiar RDR/flags
     * y armar RX DMA. */

    if ((port->transportMode == PORT_MODE_RS485_GPIO_DE) &&
        (!config->continuous_rx) &&
        (txLength > 0U))
    {
        port->txActive = true;

        PortManager_SetRs485De(port, true);

        status = HAL_UART_Transmit_IT(
            port->huart,
            (uint8_t *)txData,
            txLength
        );

        if (status != HAL_OK)
        {
            PortManager_SetRs485De(port, false);
            port->txActive      = false;
            port->uartErrorCode = HAL_UART_GetError(port->huart);
            port->rxError       = true;
            port->state         = PORT_ERROR;
            return;
        }

        port->responseStartTick = HAL_GetTick();
        port->state             = PORT_WAIT_RX;
        return;
    }

    /* RS232 / RS485 RX-only / streaming: asegurar DE=0 y
     * armar recepción DMA antes de transmitir (si aplica). */

    PortManager_SetRs485De(port, false);

    if (!UartTransport_ArmRx(port, config, !config->continuous_rx))
    {
        port->rxError = true;
        port->state   = PORT_ERROR;
        return;
    }

    port->rxDmaActive = true;

    /* Para modo continuo (streaming) o RS485 RX-only: no enviar
     * comando de solicitud (p. ej. partisol_dummy_tx), solo
     * mantener RX DMA activo con DE=0. */

    if (config->continuous_rx ||
        (port->transportMode == PORT_MODE_RS485_RX_ONLY))
    {
        port->txActive          = false;
        port->txComplete        = true;
        port->responseStartTick = HAL_GetTick();
        port->state             = PORT_WAIT_RX;
        return;
    }

    /* Iniciar transmisión no bloqueante por interrupción */

    port->txActive = true;

    status = HAL_UART_Transmit_IT(
        port->huart,
        (uint8_t *)txData,
        txLength
    );

    if (status != HAL_OK)
    {
        port->txActive      = false;
        port->uartErrorCode = HAL_UART_GetError(port->huart);
        port->rxError       = true;
        port->state         = PORT_ERROR;
        return;
    }

    port->responseStartTick = HAL_GetTick();
    port->state             = PORT_WAIT_RX;
}

static void UartTransport_Poll(
    PortContainer_t *port,
    uint32_t currentTime
)
{
    (void)port;
    (void)currentTime;
}

static bool UartTransport_Abort(
    PortContainer_t *port
)
{
    HAL_StatusTypeDef status;
    bool ok = true;

    if ((port == NULL) || (port->huart == NULL))
    {
        return false;
    }

    if (port->txActive)
    {
        status = HAL_UART_AbortTransmit(port->huart);

        if (status == HAL_OK)
        {
            port->txActive = false;
        }
        else
        {
            port->uartErrorCode = HAL_UART_GetError(port->huart);
            ok = false;
        }
    }

    if (port->rxDmaActive)
    {
        status = HAL_UART_AbortReceive(port->huart);

        if (status == HAL_OK)
        {
            port->rxDmaActive = false;
        }
        else
        {
            port->uartErrorCode = HAL_UART_GetError(port->huart);
            ok = false;
        }
    }

    return ok;
}


/* =========================================================
 * Implementación de transporte USB CDC-ACM
 * ========================================================= */

static bool UsbPort_Init(
    PortContainer_t *port,
    const SensorDriver_t *driver,
    bool sharesUart
)
{
    uint32_t wordLength = 8U;
    uint32_t stopBits   = 0U;
    uint32_t parity     = 0U;

    (void)port;
    (void)sharesUart;

    if (driver == NULL)
    {
        return false;
    }

    if (port != NULL)
    {
        uint8_t portIdx = (uint8_t)(port - &ports[0]);
        if ((portIdx < TOTAL_PORTS) && s_portCommOverride[portIdx].valid)
        {
            PortManager_ApplyUsbCommParams(&s_portCommOverride[portIdx].params);
            return true;
        }
    }

    if (driver->wordLength == UART_WORDLENGTH_7B)
    {
        wordLength = 7U;
    }
    else
    {
        wordLength = 8U;
    }

    if (driver->stopBits == UART_STOPBITS_2)
    {
        stopBits = 2U;
    }
    else if (driver->stopBits == UART_STOPBITS_1_5)
    {
        stopBits = 1U;
    }
    else
    {
        stopBits = 0U;
    }

    if (driver->parity == UART_PARITY_ODD)
    {
        parity = 1U;
    }
    else if (driver->parity == UART_PARITY_EVEN)
    {
        parity = 2U;
    }
    else
    {
        parity = 0U;
    }

    UsbTransport_ConfigureLine(driver->baudRate, wordLength, stopBits, parity);

    return true;
}

/* =========================================================
 * Helpers compartidos de transporte stream (USB CDC / ETH)
 * ========================================================= */

static bool StreamPort_ArmRx(
    PortContainer_t *port,
    const SensorCommand_t *config,
    bool flushBeforeArm
)
{
    uint32_t now;

    (void)config;
    (void)flushBeforeArm;

    if (port == NULL)
    {
        return false;
    }

    now = HAL_GetTick();

    port->receivedLength       = 0U;
    port->scanOffset           = 0U;
    port->rxComplete           = false;
    port->rxError              = false;
    port->rxBufferFull         = false;
    port->rxDmaActive          = true;
    port->responseStartTick    = now;
    port->lastStreamRxByteTick = now;

    return true;
}

static void StreamPort_PollRx(
    PortContainer_t *port,
    uint32_t currentTime,
    uint16_t (*popRxFn)(uint8_t *dst, uint16_t maxLength)
)
{
    uint16_t commandIndex;
    const SensorCommand_t *config;
    uint16_t targetLimit;

    if ((port == NULL) || (popRxFn == NULL))
    {
        return;
    }

    if ((port->state != PORT_WAIT_RX) || port->txActive)
    {
        return;
    }

    commandIndex = port->currentCommand;

    if (commandIndex == PORT_CUSTOM_COMMAND)
    {
        config = &s_customCmd.cmdCfg;
    }
    else if (commandIndex < port->commandCount)
    {
        config = port->commands[commandIndex].config;
    }
    else
    {
        return;
    }

    if ((config == NULL) || (port->activeRxBuffer == NULL))
    {
        return;
    }

    targetLimit = (config->rxMode == SENSOR_RX_FIXED_LENGTH)
        ? config->responseLength
        : config->maxResponseSize;

    if (port->receivedLength < targetLimit)
    {
        uint16_t space = (uint16_t)(targetLimit - port->receivedLength);
        uint16_t popped = popRxFn(
            &port->activeRxBuffer[port->receivedLength],
            space
        );

        if (popped > 0U)
        {
            port->receivedLength       = (uint16_t)(port->receivedLength + popped);
            port->lastStreamRxByteTick = currentTime;
        }
    }

    if (config->rxMode == SENSOR_RX_FIXED_LENGTH)
    {
        if (port->receivedLength >= config->responseLength)
        {
            port->receivedLength = config->responseLength;
            port->rxDmaActive    = false;
            port->rxComplete     = true;
        }
    }
    else if (config->rxMode == SENSOR_RX_TERMINATOR)
    {
        if (port->receivedLength >= config->maxResponseSize)
        {
            port->rxBufferFull = true;
        }
    }
    else if (config->rxMode == SENSOR_RX_IDLE)
    {
        if ((port->receivedLength > 0U) &&
            ((port->receivedLength >= config->maxResponseSize) ||
             ((uint32_t)(currentTime - port->lastStreamRxByteTick) >= STREAM_RX_IDLE_GAP_MS)))
        {
            port->rxDmaActive = false;
            port->rxComplete  = true;
        }
    }
}

static bool UsbPort_ArmRx(
    PortContainer_t *port,
    const SensorCommand_t *config,
    bool flushBeforeArm
)
{
    return StreamPort_ArmRx(port, config, flushBeforeArm);
}

static void UsbPort_StartTx(
    PortContainer_t *port,
    const SensorCommand_t *config,
    const uint8_t *txData,
    uint16_t txLength
)
{
    if (!UsbTransport_IsConnected())
    {
        port->rxError = true;
        port->state   = PORT_ERROR;
        return;
    }

    if (!config->continuous_rx)
    {
        UsbTransport_FlushRx();
    }

    (void)UsbPort_ArmRx(port, config, !config->continuous_rx);

    if (config->continuous_rx)
    {
        port->txActive   = false;
        port->txComplete = true;
        port->state      = PORT_WAIT_RX;
        return;
    }

    if (!UsbTransport_WriteAsync(txData, txLength))
    {
        port->txActive    = false;
        port->rxDmaActive = false;
        port->rxError     = true;
        port->state       = PORT_ERROR;
        return;
    }

    port->txActive = true;
    port->state    = PORT_WAIT_RX;
}

static void UsbPort_Poll(
    PortContainer_t *port,
    uint32_t currentTime
)
{
    UsbTransport_Process();

    if (port == NULL)
    {
        return;
    }

    if (UsbTransport_ConsumeLinkError())
    {
        if (port->state != PORT_OFF)
        {
            port->txActive = false;
            port->rxError  = true;
            port->state    = PORT_ERROR;
        }
        return;
    }

    if (port->txActive)
    {
        bool txErr = false;

        if (UsbTransport_PollTxDone(&txErr))
        {
            port->txActive = false;

            if (txErr)
            {
                port->rxError = true;
                port->state   = PORT_ERROR;
                return;
            }

            port->txComplete           = true;
            port->responseStartTick    = currentTime;
            port->lastStreamRxByteTick = currentTime;
        }
    }

    StreamPort_PollRx(port, currentTime, UsbTransport_PopRx);
}

static bool UsbPort_Abort(
    PortContainer_t *port
)
{
    UsbTransport_Abort();

    if (port != NULL)
    {
        port->txActive    = false;
        port->rxDmaActive = false;
    }

    return true;
}


/* =========================================================
 * Implementación de transporte Ethernet (TCP / UDP)
 * ========================================================= */

static bool EthPort_Init(
    PortContainer_t *port,
    const SensorDriver_t *driver,
    bool sharesUart
)
{
    (void)sharesUart;

    if ((port == NULL) || (driver == NULL))
    {
        return false;
    }

    if (port->ethEndpointConfigured)
    {
        EthEndpointConfig_t epCfg;

        epCfg.proto = (port->transportMode == PORT_MODE_ETH_UDP)
            ? ETH_PROTO_UDP
            : ETH_PROTO_TCP;
        memcpy(epCfg.remoteIp, port->ethEndpoint.remoteIp, sizeof(epCfg.remoteIp));
        epCfg.remotePort = port->ethEndpoint.remotePort;
        epCfg.localPort  = port->ethEndpoint.localPort;

        EthTransport_SetEndpoint(&epCfg);
    }

    return true;
}

static bool EthPort_ArmRx(
    PortContainer_t *port,
    const SensorCommand_t *config,
    bool flushBeforeArm
)
{
    return StreamPort_ArmRx(port, config, flushBeforeArm);
}

static void EthPort_StartTx(
    PortContainer_t *port,
    const SensorCommand_t *config,
    const uint8_t *txData,
    uint16_t txLength
)
{
    if (!EthTransport_IsConnected())
    {
        port->rxError = true;
        port->state   = PORT_ERROR;
        return;
    }

    if (!config->continuous_rx)
    {
        EthTransport_FlushRx();
    }

    (void)EthPort_ArmRx(port, config, !config->continuous_rx);

    if (config->continuous_rx)
    {
        port->txActive   = false;
        port->txComplete = true;
        port->state      = PORT_WAIT_RX;
        return;
    }

    if (!EthTransport_WriteAsync(txData, txLength))
    {
        port->txActive    = false;
        port->rxDmaActive = false;
        port->rxError     = true;
        port->state       = PORT_ERROR;
        return;
    }

    port->txActive = true;
    port->state    = PORT_WAIT_RX;
}

static void EthPort_Poll(
    PortContainer_t *port,
    uint32_t currentTime
)
{
    EthTransport_Process();

    if (port == NULL)
    {
        return;
    }

    if (EthTransport_ConsumeLinkError())
    {
        if (port->state != PORT_OFF)
        {
            port->txActive = false;
            port->rxError  = true;
            port->state    = PORT_ERROR;
        }
        return;
    }

    if (port->txActive)
    {
        bool txErr = false;

        if (EthTransport_PollTxDone(&txErr))
        {
            port->txActive = false;

            if (txErr)
            {
                port->rxError = true;
                port->state   = PORT_ERROR;
                return;
            }

            port->txComplete           = true;
            port->responseStartTick    = currentTime;
            port->lastStreamRxByteTick = currentTime;
        }
    }

    StreamPort_PollRx(port, currentTime, EthTransport_PopRx);
}

static bool EthPort_Abort(
    PortContainer_t *port
)
{
    EthTransport_Abort();

    if (port != NULL)
    {
        port->txActive    = false;
        port->rxDmaActive = false;
    }

    return true;
}


/* =========================================================
 * Registro de puertos
 * ========================================================= */

bool PortManager_RegisterPort(
    PortIndex_t index,
    const SensorDriver_t *driver
)
{
    UART_HandleTypeDef *huart;

    uint32_t requiredRxBlock = 0U;

    uint32_t requiredRxMemory = 0U;

    uint32_t rxOffset = 0U;

    uint32_t registrationTime;

    uint8_t *rxBaseA;
    uint8_t *rxBaseB;

    CommandRuntime_t *commandBase;


    /* Validar índice */

    if ((uint32_t)index >= TOTAL_PORTS)
    {
        return false;
    }


    /* Obtener UART */

    huart = portUarts[index];

    bool isUart = PortManager_IsUartMode(ports[index].transportMode);


    /* Validar argumentos y configuración de transporte del driver */

    if ((isUart && (huart == NULL)) ||
        (driver == NULL) ||
        (driver->commands == NULL) ||
        (driver->commandCount == 0U) ||
        (isUart && (driver->baudRate == 0U)))
    {
        return false;
    }


    /* Verificar registro previo */

    if (ports[index].state != PORT_OFF)
    {
        return false;
    }


    /* Verificar si el nuevo driver usa recepción continua */

    bool newUsesContinuousRx = false;

    for (uint16_t i = 0U; i < driver->commandCount; i++)
    {
        if (driver->commands[i].continuous_rx != 0U)
        {
            newUsesContinuousRx = true;
            break;
        }
    }


    /* Evitar duplicar UART en RS-232 / streaming; permitir compartir
     * únicamente en RS-485 GPIO DE con mismo baudrate/framing y sin
     * recepción continua (excluyendo Partisol y BAM1020). */

    bool sharesUart = false;

    if (isUart)
    {
        for (uint8_t i = 0U; i < TOTAL_PORTS; i++)
        {
            if ((i != (uint8_t)index) &&
                (ports[i].state != PORT_OFF) &&
                (ports[i].huart == huart))
            {
                bool existingContinuousRx = false;

                if (ports[i].driver != NULL)
                {
                    for (uint16_t c = 0U; c < ports[i].driver->commandCount; c++)
                    {
                        if (ports[i].driver->commands[c].continuous_rx != 0U)
                        {
                            existingContinuousRx = true;
                            break;
                        }
                    }
                }

                if ((ports[index].transportMode != PORT_MODE_RS485_GPIO_DE) ||
                    (ports[i].transportMode != PORT_MODE_RS485_GPIO_DE) ||
                    (ports[i].driver == NULL) ||
                    (ports[i].driver->baudRate != driver->baudRate) ||
                    (ports[i].driver->wordLength != driver->wordLength) ||
                    (ports[i].driver->stopBits != driver->stopBits) ||
                    (ports[i].driver->parity != driver->parity) ||
                    newUsesContinuousRx ||
                    existingContinuousRx ||
                    (driver->family == NULL) ||
                    (ports[i].driver->family == NULL) ||
                    (strcmp(driver->family, "Partisol") == 0) ||
                    (strcmp(driver->family, "BAM1020") == 0) ||
                    (strcmp(ports[i].driver->family, "Partisol") == 0) ||
                    (strcmp(ports[i].driver->family, "BAM1020") == 0))
                {
                    return false;
                }

                sharesUart = true;
            }
        }
    }


    /* =====================================================
     * Analizar requerimientos del driver
     * ===================================================== */

    for (uint16_t i = 0U; i < driver->commandCount; i++)
    {
        const SensorCommand_t *command = &driver->commands[i];


        /* Validar configuración básica */

        if ((command->txData == NULL) ||
            (command->txLength == 0U) ||
            (command->maxResponseSize == 0U))
        {
            return false;
        }


        /* Validar modalidad de recepción */

        if (command->rxMode > SENSOR_RX_TERMINATOR)
        {
            return false;
        }


        /* El tiempo configurable de inactividad
         * todavía no está habilitado.
         */

        if (command->idleTimeoutMs != 0U)
        {
            return false;
        }


        /* Validar longitud fija */

        if (command->rxMode == SENSOR_RX_FIXED_LENGTH)
        {
            if ((command->responseLength == 0U) ||
                (command->responseLength >
                 command->maxResponseSize))
            {
                return false;
            }
        }


        /* Verificar desbordamiento */

        if (requiredRxBlock >
            (UINT32_MAX - (uint32_t)command->maxResponseSize))
        {
            return false;
        }


        /* Sumar capacidad RX */

        requiredRxBlock += command->maxResponseSize;
    }


    /* =====================================================
     * Calcular memoria RX
     * ===================================================== */

    if (requiredRxBlock > (UINT32_MAX / 2U))
    {
        return false;
    }

    requiredRxMemory = requiredRxBlock * 2U;


    /* =====================================================
     * Verificar disponibilidad RX
     * ===================================================== */

    if (rxMemoryUsed > MAX_TOTAL_RX_MEMORY)
    {
        return false;
    }

    if (requiredRxMemory >
        ((uint32_t)MAX_TOTAL_RX_MEMORY - rxMemoryUsed))
    {
        return false;
    }


    /* =====================================================
     * Verificar disponibilidad runtime
     * ===================================================== */

    if (commandMemoryUsed > MAX_COMMANDS_TOTAL)
    {
        return false;
    }

    if (driver->commandCount >
        ((uint32_t)MAX_COMMANDS_TOTAL - commandMemoryUsed))
    {
        return false;
    }


    /* =====================================================
     * Inicializar transporte físico (UART, USB CDC o ETH)
     * ===================================================== */

    ports[index].huart = huart;

    if (ports[index].transportMode == PORT_MODE_USB_CDC)
    {
        ports[index].transportOps = &s_usbTransportOps;
    }
    else if (PortManager_IsEthMode(ports[index].transportMode))
    {
        ports[index].transportOps = &s_ethTransportOps;
    }
    else
    {
        ports[index].transportOps = &s_uartTransportOps;
    }

    if (!ports[index].transportOps->Init(&ports[index], driver, sharesUart))
    {
        ports[index].huart        = NULL;
        ports[index].transportOps = NULL;
        return false;
    }


    /* =====================================================
     * Asignar bloques RX
     * ===================================================== */

    rxBaseA = &rxMemory[rxMemoryUsed];

    rxBaseB = &rxMemory[rxMemoryUsed + requiredRxBlock];

    ports[index].rxBufferA = rxBaseA;

    ports[index].rxBufferB = rxBaseB;

    ports[index].rxBlockSize = requiredRxBlock;


    /* =====================================================
     * Asignar estructuras runtime
     * ===================================================== */

    commandBase = &commandMemory[commandMemoryUsed];

    ports[index].commands = commandBase;

    ports[index].commandCount = driver->commandCount;


    /* =====================================================
     * Inicializar comandos
     * ===================================================== */

    registrationTime = HAL_GetTick();

    for (uint16_t i = 0U; i < driver->commandCount; i++)
    {
        CommandRuntime_t *runtime = &commandBase[i];

        const SensorCommand_t *command = &driver->commands[i];


        runtime->config = command;

        runtime->rxBufferA = rxBaseA + rxOffset;

        runtime->rxBufferB = rxBaseB + rxOffset;

        runtime->lastExecution = registrationTime;

        runtime->pending = false;

        runtime->useBufferB = false;

        rxOffset += command->maxResponseSize;
    }


    /* =====================================================
     * Asociar configuración
     * ===================================================== */

    ports[index].huart = huart;

    ports[index].driver = driver;

    ports[index].receivedLength = 0U;

    ports[index].scanOffset = 0U;

    ports[index].txActive = false;

    ports[index].txComplete = false;

    ports[index].rxComplete = false;

    ports[index].rxError = false;

    ports[index].rxDmaActive = false;

    ports[index].rxBufferFull = false;

    ports[index].uartErrorCode = HAL_UART_ERROR_NONE;

    ports[index].activeRxBuffer = NULL;

    ports[index].readyRxBuffer = NULL;

    ports[index].readyLength = 0U;

    ports[index].readyCallback = NULL;

    ports[index].processPending = false;

    ports[index].responseStartTick = 0U;

    ports[index].lastStreamRxByteTick = 0U;

    ports[index].currentCommand = PORT_NO_COMMAND;

    ports[index].state = PORT_IDLE;


    /* =====================================================
     * Actualizar contadores
     * ===================================================== */

    rxMemoryUsed += requiredRxMemory;

    commandMemoryUsed += driver->commandCount;


    return true;
}


/* =========================================================
 * Reanudación inmediata tras pausa (con guardia anti-spam)
 * ========================================================= */

static bool PortManager_IsCommandEnabled(
    const PortContainer_t *port,
    uint16_t commandIndex
)
{
    if ((port == NULL) || (port->driver == NULL))
    {
        return false;
    }

    if (port->driver->IsCommandEnabled != NULL)
    {
        for (uint8_t i = 0U; i < TOTAL_PORTS; i++)
        {
            if (port == &ports[i])
            {
                return port->driver->IsCommandEnabled(i, commandIndex);
            }
        }
        return false;
    }

    return true;
}

void PortManager_OnResume(void)
{
    uint32_t now = HAL_GetTick();

    if (hasResumedOnce &&
        ((uint32_t)(now - lastResumeTick) < PORT_MANAGER_RESUME_COOLDOWN_MS))
    {
        return;
    }

    lastResumeTick = now;
    hasResumedOnce = true;

    for (uint8_t i = 0U; i < TOTAL_PORTS; i++)
    {
        PortContainer_t *port = &ports[i];

        if ((port->state == PORT_OFF) ||
            (port->commands == NULL))
        {
            continue;
        }

        for (uint16_t c = 0U; c < port->commandCount; c++)
        {
            port->commands[c].pending = PortManager_IsCommandEnabled(port, c);
        }
    }
}


/* =========================================================
 * Pausa limpia: aborta transacciones UART DMA/IT activas
 * ========================================================= */

void PortManager_OnPause(void)
{
    for (uint8_t i = 0U; i < TOTAL_PORTS; i++)
    {
        PortContainer_t *port = &ports[i];

        if (port->state == PORT_OFF)
        {
            PhysicalBusState_t *bus = PortManager_FindPhysicalBus(port->huart);

            if ((bus == NULL) || (!bus->busBusy) || (bus->activeLogicalPort == i))
            {
                PortManager_SetRs485De(port, false);
            }
            continue;
        }

        PortManager_SetRs485De(port, false);

        if ((port->state != PORT_IDLE) ||
            port->txActive ||
            port->rxDmaActive)
        {
            (void)PortManager_AbortTransaction(port);
            PortManager_ReleaseCommand(port);
        }

        port->processPending = false;
        port->readyRxBuffer  = NULL;
        port->readyLength    = 0U;
        port->readyCallback  = NULL;
    }

    if (s_customCmd.pending)
    {
        s_customCmd.pending   = false;
        s_customCmd.hasResult = true;
        s_customCmd.status    = PORT_CUSTOM_ST_ERROR;
        s_customCmd.rspLen    = 0U;
    }
}

void PortManager_ResetAll(void)
{
    for (uint8_t i = 0U; i < TOTAL_PORTS; i++)
    {
        PortContainer_t *port = &ports[i];

        PortManager_SetRs485De(port, false);

        if (port->state != PORT_OFF)
        {
            (void)PortManager_AbortTransaction(port);
            PortManager_ReleaseCommand(port);
        }

        port->processPending = false;
        port->readyRxBuffer  = NULL;
        port->readyLength    = 0U;
        port->readyCallback  = NULL;
    }

    PortManager_Init();
    AlarmManager_ClearAll();
}

uint8_t PortManager_GetActivePortCount(void)
{
    uint8_t count = 0U;

    for (uint8_t i = 0U; i < TOTAL_PORTS; i++)
    {
        if ((ports[i].state != PORT_OFF) && (ports[i].driver != NULL))
        {
            count++;
        }
    }

    return count;
}

bool PortManager_GetPortSnapshot(
    PortIndex_t port,
    PortStatusSnapshot_t *out
)
{
    if (((uint32_t)port >= TOTAL_PORTS) || (out == NULL))
    {
        return false;
    }

    const PortContainer_t *container = &ports[port];

    out->active        = (container->state != PORT_OFF) && (container->driver != NULL);
    out->driver        = container->driver;
    out->transportMode = container->transportMode;
    out->state         = (uint8_t)container->state;
    out->isError       = (container->state == PORT_ERROR) ||
                         (container->state == PORT_TIMEOUT);

    return true;
}


/* =========================================================
 * Buscar puerto mediante UART
 * ========================================================= */

static PortContainer_t *PortManager_FindPortByUart(
    UART_HandleTypeDef *huart
)
{
    PhysicalBusState_t *bus;

    if (huart == NULL)
    {
        return NULL;
    }

    bus = PortManager_FindPhysicalBus(huart);

    if ((bus != NULL) &&
        (bus->busBusy) &&
        (bus->activeLogicalPort < TOTAL_PORTS) &&
        (ports[bus->activeLogicalPort].state != PORT_OFF) &&
        (ports[bus->activeLogicalPort].huart == huart))
    {
        return &ports[bus->activeLogicalPort];
    }

    if ((bus != NULL) && (bus->isShared) && (!bus->busBusy))
    {
        return NULL;
    }

    for (uint8_t i = 0U; i < TOTAL_PORTS; i++)
    {
        if ((ports[i].state != PORT_OFF) &&
            (ports[i].huart == huart))
        {
            return &ports[i];
        }
    }

    return NULL;
}


/* =========================================================
 * Actualización de comandos pendientes
 * ========================================================= */

static void PortManager_UpdatePending(
    PortContainer_t *port,
    uint32_t currentTime
)
{
    for (uint16_t i = 0U; i < port->commandCount; i++)
    {
        CommandRuntime_t *command = &port->commands[i];

        if (!PortManager_IsCommandEnabled(port, i))
        {
            command->pending = false;
            continue;
        }

        if ((command->pending) || (command->config == NULL))
        {
            continue;
        }


        /* Comandos con recepción continua (streaming) siempre están
         * pendientes para mantener el DMA de recepción activo. */

        if (command->config->continuous_rx)
        {
            command->pending = true;

            continue;
        }


        if ((uint32_t)(currentTime - command->lastExecution)
            >= command->config->periodMs)
        {
            command->pending = true;
        }
    }
}


/* =========================================================
 * Selección de comando
 * ========================================================= */

static void PortManager_SelectCommand(
    PortContainer_t *port,
    uint32_t currentTime
)
{
    PhysicalBusState_t *bus;
    uint8_t portIndex;

    if (port->state != PORT_IDLE)
    {
        return;
    }

    bus = PortManager_FindPhysicalBus(port->huart);
    portIndex = (uint8_t)(port - &ports[0]);

    if (bus != NULL)
    {
        if (bus->busBusy)
        {
            return;
        }

        if ((bus->isShared || (port->transportMode == PORT_MODE_RS485_GPIO_DE)) &&
            bus->hasActivity &&
            ((uint32_t)(currentTime - bus->lastBusActivityTick) < bus->turnaroundMs))
        {
            return;
        }
    }

    if (s_customCmd.pending && (s_customCmd.portIdx == portIndex))
    {
        if (bus != NULL)
        {
            bus->busBusy           = true;
            bus->activeLogicalPort = portIndex;
        }

        s_customCmd.pending = false;
        s_customCmd.inFlight = true;
        port->currentCommand = PORT_CUSTOM_COMMAND;
        port->state = PORT_TX;

        return;
    }

    for (uint16_t i = 0U; i < port->commandCount; i++)
    {
        if (port->commands[i].pending)
        {
            if (!PortManager_IsCommandEnabled(port, i))
            {
                port->commands[i].pending = false;
                continue;
            }

            if (bus != NULL)
            {
                bus->busBusy           = true;
                bus->activeLogicalPort = portIndex;
            }

            port->currentCommand = i;

            port->state = PORT_TX;

            return;
        }
    }
}


/* =========================================================
 * Inicio de transacción (RX por DMA + TX por interrupción)
 * ========================================================= */

static void PortManager_StartCommand(
    PortContainer_t *port
)
{
    CommandRuntime_t *runtime;

    const SensorCommand_t *config;


    /* Validar comando */

    runtime = PortManager_GetCurrentRuntime(port);

    if (runtime == NULL)
    {
        port->state = PORT_ERROR;

        return;
    }

    config = runtime->config;


    if ((config == NULL) ||
        (runtime->rxBufferA == NULL) ||
        (runtime->rxBufferB == NULL) ||
        (port->transportOps == NULL) ||
        (port->transportOps->StartTx == NULL))
    {
        port->state = PORT_ERROR;

        return;
    }


    /* Para modo continuo (streaming): si la recepción ya está activa, no hacer
     * nada (ya fue rearmada en el callback de recepción o en DATA_READY). */

    if (config->continuous_rx && port->rxDmaActive)
    {
        PortManager_SetRs485De(port, false);

        port->state = PORT_WAIT_RX;

        return;
    }


    /* =====================================================
     * Preparar recepción Ping-Pong y transmisión
     * ===================================================== */

    port->activeRxBuffer = runtime->useBufferB
        ? runtime->rxBufferB
        : runtime->rxBufferA;

    port->receivedLength = 0U;

    port->scanOffset = 0U;

    port->txActive = false;

    port->txComplete = false;

    port->rxComplete = false;

    port->rxError = false;

    port->rxDmaActive = false;

    port->rxBufferFull = false;

    port->uartErrorCode = HAL_UART_ERROR_NONE;


    const uint8_t *txData = config->txData;
    uint16_t txLength = config->txLength;

    if ((port->currentCommand != PORT_CUSTOM_COMMAND) &&
        (port->driver != NULL) &&
        (port->driver->GetTxData != NULL))
    {
        uint16_t customLength = 0U;
        const uint8_t *customData = port->driver->GetTxData(
            (uint8_t)(port - &ports[0]),
            config,
            &customLength
        );

        if ((customData != NULL) && (customLength > 0U))
        {
            txData   = customData;
            txLength = customLength;
        }
    }

    port->transportOps->StartTx(port, config, txData, txLength);
}


/* =========================================================
 * Buscar terminador en los datos recibidos
 * ========================================================= */

static void PortManager_ScanTerminator(
    PortContainer_t *port,
    const SensorCommand_t *config
)
{
    uint16_t available;


    /* Tomar instantánea de los bytes disponibles */

    available = port->receivedLength;


    while (port->scanOffset < available)
    {
        uint16_t position = port->scanOffset;

        uint8_t receivedByte = port->activeRxBuffer[position];


        port->scanOffset++;


        /* Buscar carácter de finalización */

        if (receivedByte == config->terminator)
        {
            /* Incluir el terminador en la longitud */

            port->receivedLength = port->scanOffset;

            port->rxComplete = true;

            return;
        }
    }


    /* Si se llenó el buffer sin encontrar terminador,
     * la respuesta excedió la capacidad disponible.
     */

    if (port->rxBufferFull && !port->rxComplete)
    {
        port->rxError = true;
    }
}


/* =========================================================
 * Abortar recepción DMA y transmisión IT activas
 * ========================================================= */

static bool PortManager_AbortTransaction(
    PortContainer_t *port
)
{
    PortManager_SetRs485De(port, false);

    if ((port->transportOps != NULL) && (port->transportOps->Abort != NULL))
    {
        return port->transportOps->Abort(port);
    }

    return true;
}


/* =========================================================
 * Liberar comando actual
 * ========================================================= */

static void PortManager_ReleaseCommand(
    PortContainer_t *port
)
{
    uint16_t commandIndex = port->currentCommand;
    CommandRuntime_t *command = NULL;
    PhysicalBusState_t *bus;
    uint8_t portIndex = (uint8_t)(port - &ports[0]);


    if ((commandIndex == PORT_CUSTOM_COMMAND) &&
        s_customCmd.inFlight &&
        (s_customCmd.portIdx == portIndex))
    {
        s_customCmd.inFlight  = false;
        s_customCmd.hasResult = true;
        s_customCmd.status    = PORT_CUSTOM_ST_ERROR;
        s_customCmd.rspLen    = 0U;
    }
    else if (commandIndex < port->commandCount)
    {
        command = &port->commands[commandIndex];

        /* Para modo continuo (streaming): mantener pendiente si tiene config
         * válida para permitir el rearme en el siguiente ciclo desde IDLE. */

        if ((command->config != NULL) && command->config->continuous_rx)
        {
            command->pending = true;
        }
        else
        {
            command->pending = false;
        }

        command->lastExecution = HAL_GetTick();
    }

    bus = PortManager_FindPhysicalBus(port->huart);

    if ((bus != NULL) && (bus->activeLogicalPort == portIndex))
    {
        bus->busBusy             = false;
        bus->activeLogicalPort   = PORT_NONE;
        bus->lastBusActivityTick = HAL_GetTick();
        bus->hasActivity         = true;
    }


    port->currentCommand = PORT_NO_COMMAND;

    port->receivedLength = 0U;

    port->scanOffset = 0U;

    port->txActive = false;

    port->txComplete = false;

    port->rxComplete = false;

    port->rxError = false;

    port->rxDmaActive = false;

    port->rxBufferFull = false;

    port->uartErrorCode = HAL_UART_ERROR_NONE;

    port->activeRxBuffer = NULL;

    port->state = PORT_IDLE;
}


/* =========================================================
 * Manejo unificado de fallo de comando (timeout / error)
 * ========================================================= */

static void PortManager_HandleCommandFailure(
    PortContainer_t *port
)
{
    const SensorCommand_t *cmdConfig = NULL;
    uint8_t portIndex = (uint8_t)(port - &ports[0]);

    if (!PortManager_AbortTransaction(port))
    {
        return;
    }

    if (port->currentCommand == PORT_CUSTOM_COMMAND)
    {
        s_customCmd.rspLen = 0U;
        s_customCmd.status = (port->state == PORT_TIMEOUT)
            ? PORT_CUSTOM_ST_TIMEOUT
            : PORT_CUSTOM_ST_ERROR;
        s_customCmd.hasResult = true;
        s_customCmd.inFlight = false;
        PortManager_ReleaseCommand(port);
        return;
    }

    if ((port->currentCommand < port->commandCount) &&
        (port->commands[port->currentCommand].config != NULL))
    {
        cmdConfig = port->commands[port->currentCommand].config;
    }

    if ((cmdConfig == NULL) || (cmdConfig->ignoreCommAlarm == 0U))
    {
        AlarmManager_ReportCommError(portIndex, (uint8_t)port->state);
    }

    if ((port->driver != NULL) && (port->driver->OnCommandError != NULL))
    {
        port->driver->OnCommandError(
            portIndex,
            port->currentCommand,
            (uint8_t)port->state
        );
    }

    PortManager_ReleaseCommand(port);
}


/* =========================================================
 * Máquina de estados individual
 * ========================================================= */

static void PortManager_ProcessPort(
    PortContainer_t *port,
    uint32_t currentTime
)
{
    uint16_t commandIndex;

    CommandRuntime_t *runtime;

    const SensorCommand_t *config;


    switch (port->state)
    {
        /* -------------------------------------------------
         * Puerto libre
         * ------------------------------------------------- */

        case PORT_IDLE:

            PortManager_SelectCommand(port, currentTime);

            break;


        /* -------------------------------------------------
         * Transmisión e inicio DMA
         * ------------------------------------------------- */

        case PORT_TX:

            PortManager_StartCommand(port);

            break;


        /* -------------------------------------------------
         * Esperar recepción
         * ------------------------------------------------- */

        case PORT_WAIT_RX:

            runtime = PortManager_GetCurrentRuntime(port);

            if (runtime == NULL)
            {
                port->state = PORT_ERROR;

                break;
            }

            config = runtime->config;


            /* Comprobar errores */

            if (port->rxError)
            {
                port->state = PORT_ERROR;

                break;
            }


            /* ---------------------------------------------
             * Modalidad terminador
             * --------------------------------------------- */

            if (config->rxMode == SENSOR_RX_TERMINATOR)
            {
                PortManager_ScanTerminator(port, config);


                if (port->rxError)
                {
                    port->state = PORT_ERROR;

                    break;
                }
            }


            /* ---------------------------------------------
             * Recepción completa
             * --------------------------------------------- */

            if (port->rxComplete)
            {
                port->state = PORT_DATA_READY;

                break;
            }


            /* ---------------------------------------------
             * Timeout general
             * --------------------------------------------- */

            if ((config->timeoutMs > 0U) &&
                ((uint32_t)(currentTime - port->responseStartTick)
                 >= config->timeoutMs))
            {
                port->state = PORT_TIMEOUT;
            }

            break;


        /* -------------------------------------------------
         * Respuesta disponible (handoff Ping-Pong)
         * ------------------------------------------------- */

        case PORT_DATA_READY:

            commandIndex = port->currentCommand;

            if ((commandIndex < port->commandCount) &&
                (port->commands[commandIndex].config != NULL) &&
                (port->commands[commandIndex].config->continuous_rx))
            {
                runtime = &port->commands[commandIndex];
                config  = runtime->config;

                /* En modo continuo solo abortar TX si siguiera activa;
                 * no abortar RX DMA porque ya fue rearmado en el callback. */

                if (port->txActive)
                {
                    if (PortManager_IsStreamMode(port->transportMode))
                    {
                        if (!PortManager_AbortTransaction(port))
                        {
                            break;
                        }
                    }
                    else if (port->huart != NULL)
                    {
                        if (HAL_UART_AbortTransmit_IT(port->huart) == HAL_OK)
                        {
                            port->txActive = false;
                        }
                        else
                        {
                            port->uartErrorCode = HAL_UART_GetError(port->huart);
                            break;
                        }
                    }
                }

                /* Esperar si el buffer anterior aún no fue consumido */

                if (port->processPending)
                {
                    break;
                }

                if (PortManager_IsStreamMode(port->transportMode))
                {
                    if ((config->ProcessResponse != NULL) &&
                        (port->receivedLength > 0U))
                    {
                        port->readyRxBuffer  = port->activeRxBuffer;
                        port->readyLength    = port->receivedLength;
                        port->readyCallback  = config->ProcessResponse;
                        port->processPending = true;
                    }

                    runtime->useBufferB  = !runtime->useBufferB;
                    port->activeRxBuffer = runtime->useBufferB
                        ? runtime->rxBufferB
                        : runtime->rxBufferA;

                    if ((port->transportOps != NULL) && (port->transportOps->ArmRx != NULL))
                    {
                        (void)port->transportOps->ArmRx(port, config, false);
                    }

                    port->txComplete        = false;
                    port->uartErrorCode     = HAL_UART_ERROR_NONE;
                    port->state             = PORT_WAIT_RX;
                    runtime->pending        = false;
                    runtime->lastExecution  = port->responseStartTick;
                    break;
                }

                {
                    uint32_t primask = __get_PRIMASK();
                    __disable_irq();

                    if ((config->ProcessResponse != NULL) &&
                        (port->receivedLength > 0U))
                    {
                        /* En modo continuo, RxEventCallback ya alternó
                         * activeRxBuffer al siguiente buffer para el DMA. */
                        port->readyRxBuffer = (port->activeRxBuffer == runtime->rxBufferA)
                            ? runtime->rxBufferB
                            : runtime->rxBufferA;

                        port->readyLength    = port->receivedLength;
                        port->readyCallback  = config->ProcessResponse;
                        port->processPending = true;
                    }

                    /* Mantener currentCommand y rxDmaActive en PORT_WAIT_RX */

                    port->receivedLength = 0U;
                    port->scanOffset     = 0U;
                    port->txComplete     = false;
                    port->rxComplete     = false;
                    port->rxError        = false;
                    port->rxBufferFull   = false;
                    port->uartErrorCode  = HAL_UART_ERROR_NONE;
                    port->rxDmaActive    = true;
                    port->state          = PORT_WAIT_RX;
                    runtime->pending     = false;

                    __set_PRIMASK(primask);
                }

                port->responseStartTick = HAL_GetTick();
                runtime->lastExecution  = port->responseStartTick;

                break;
            }


            /* Asegurar que DMA y TX hayan finalizado */

            if (!PortManager_AbortTransaction(port))
            {
                break;
            }


            /* Esperar si el buffer anterior aún no fue consumido */

            if (port->processPending)
            {
                break;
            }


            if (commandIndex == PORT_CUSTOM_COMMAND)
            {
                uint16_t rxLen = port->receivedLength;

                if (rxLen > PORT_CUSTOM_RSP_MAX_LEN)
                {
                    rxLen = PORT_CUSTOM_RSP_MAX_LEN;
                }

                s_customCmd.rspLen = rxLen;
                s_customCmd.status = PORT_CUSTOM_ST_OK;
                s_customCmd.hasResult = true;
                s_customCmd.inFlight = false;

                PortManager_ReleaseCommand(port);

                break;
            }

            if (commandIndex < port->commandCount)
            {
                runtime = &port->commands[commandIndex];

                config = runtime->config;


                if ((config != NULL) &&
                    (config->ProcessResponse != NULL) &&
                    (port->receivedLength > 0U))
                {
                    port->readyRxBuffer  = port->activeRxBuffer;
                    port->readyLength    = port->receivedLength;
                    port->readyCallback  = config->ProcessResponse;
                    port->processPending = true;
                }


                /* Alternar buffer A <-> B para la próxima ejecución */

                runtime->useBufferB = !runtime->useBufferB;
            }


            /* Liberar UART inmediatamente antes de ejecutar el parser */

            PortManager_ReleaseCommand(port);

            break;


        /* -------------------------------------------------
         * Timeout
         * ------------------------------------------------- */

        case PORT_TIMEOUT:
        case PORT_ERROR:

            PortManager_HandleCommandFailure(port);

            break;


        default:

            break;
    }
}


/* =========================================================
 * Callback: transmisión UART por interrupción completada
 * ========================================================= */

void HAL_UART_TxCpltCallback(UART_HandleTypeDef *huart)
{
    PortContainer_t *port;


    port = PortManager_FindPortByUart(huart);

    if (port == NULL)
    {
        return;
    }

    PortManager_SetRs485De(port, false);


    port->txActive = false;

    port->txComplete = true;

    if ((port->transportMode == PORT_MODE_RS485_GPIO_DE) &&
        (port->state == PORT_WAIT_RX) &&
        (!port->rxDmaActive))
    {
        CommandRuntime_t *runtime = PortManager_GetCurrentRuntime(port);

        if ((runtime != NULL) && (runtime->config != NULL))
        {
            const SensorCommand_t *config = runtime->config;
            HAL_StatusTypeDef status = PortManager_ArmRxDma(port, config, true);

            if (status == HAL_OK)
            {
                port->rxDmaActive = true;
                port->responseStartTick = HAL_GetTick();
            }
            else
            {
                port->uartErrorCode = HAL_UART_GetError(port->huart);
                port->rxError = true;
            }
        }
    }
}


/* =========================================================
 * Callback: recepción DMA de longitud fija
 * ========================================================= */

void HAL_UART_RxCpltCallback(UART_HandleTypeDef *huart)
{
    PortContainer_t *port;


    port = PortManager_FindPortByUart(huart);

    if (port == NULL)
    {
        return;
    }

    PortManager_SetRs485De(port, false);


    if ((port->state != PORT_TX) &&
        (port->state != PORT_WAIT_RX))
    {
        return;
    }


    CommandRuntime_t *runtime = PortManager_GetCurrentRuntime(port);

    if ((runtime == NULL) || (runtime->config == NULL))
    {
        return;
    }

    if (runtime->config->rxMode != SENSOR_RX_FIXED_LENGTH)
    {
        return;
    }


    port->receivedLength = runtime->config->responseLength;

    port->rxDmaActive = false;

    port->rxComplete = true;
}


/* =========================================================
 * Callback: recepción UART Receive-to-IDLE DMA
 * ========================================================= */

void HAL_UARTEx_RxEventCallback(
    UART_HandleTypeDef *huart,
    uint16_t Size
)
{
    PortContainer_t *port;

    CommandRuntime_t *runtime;

    const SensorCommand_t *config;

    HAL_UART_RxEventTypeTypeDef eventType;

    HAL_StatusTypeDef status;

    uint32_t remainingMemory;

    uint32_t newLength;


    /* Identificar puerto */

    port = PortManager_FindPortByUart(huart);

    if (port == NULL)
    {
        return;
    }

    PortManager_SetRs485De(port, false);


    if ((port->state != PORT_TX) &&
        (port->state != PORT_WAIT_RX))
    {
        return;
    }


    /* Identificar comando */

    runtime = PortManager_GetCurrentRuntime(port);

    if ((runtime == NULL) || (runtime->config == NULL))
    {
        return;
    }

    config = runtime->config;


    /* Obtener tipo de evento HAL */

    eventType = HAL_UARTEx_GetRxEventType(huart);


    /* Ignorar mitad de transferencia.
     * DMA continúa recibiendo normalmente.
     */

    if (eventType == HAL_UART_RXEVENT_HT)
    {
        return;
    }


    /* Solo procesar IDLE y transferencia completa */

    if ((eventType != HAL_UART_RXEVENT_IDLE) &&
        (eventType != HAL_UART_RXEVENT_TC))
    {
        return;
    }


    /* En DMA normal, IDLE y TC finalizan la operación */

    port->rxDmaActive = false;


    /* =====================================================
     * Modalidad UART IDLE
     * ===================================================== */

    if (config->rxMode == SENSOR_RX_IDLE)
    {
        if ((Size == 0U) ||
            (Size > config->maxResponseSize))
        {
            port->rxError = true;

            return;
        }


        {
            uint8_t *nextRxBuffer = NULL;
            uint32_t primask = __get_PRIMASK();
            __disable_irq();

            if (config->continuous_rx)
            {
                /* Evitar sobrescribir una trama aún no consumida en main-loop */
                if (!port->rxComplete)
                {
                    port->receivedLength = Size;
                    port->rxComplete     = true;

                    runtime->useBufferB  = !runtime->useBufferB;
                    port->activeRxBuffer = runtime->useBufferB
                        ? runtime->rxBufferB
                        : runtime->rxBufferA;
                }

                nextRxBuffer = port->activeRxBuffer;
            }
            else
            {
                port->receivedLength = Size;
                port->rxComplete     = true;
            }

            __set_PRIMASK(primask);

            /* Para modo continuo (streaming): rearmar RX DMA inmediatamente
             * para seguir recibiendo la siguiente línea sin depender de un
             * nuevo comando de solicitud. */

            if (config->continuous_rx)
            {
                status = HAL_UARTEx_ReceiveToIdle_DMA(
                    huart,
                    nextRxBuffer,
                    config->maxResponseSize
                );

                if (status == HAL_OK)
                {
                    port->rxDmaActive = true;
                }
                else
                {
                    port->uartErrorCode = HAL_UART_GetError(huart);

                    port->rxError = true;
                }
            }
        }

        return;
    }


    /* =====================================================
     * Modalidad terminador
     * ===================================================== */

    if (config->rxMode == SENSOR_RX_TERMINATOR)
    {
        /* Verificar capacidad restante */

        if (port->receivedLength > config->maxResponseSize)
        {
            port->rxError = true;

            return;
        }


        remainingMemory =
            (uint32_t)config->maxResponseSize -
            port->receivedLength;


        if ((uint32_t)Size > remainingMemory)
        {
            port->rxError = true;

            return;
        }


        /* Acumular bytes recibidos */

        newLength = (uint32_t)port->receivedLength + Size;

        port->receivedLength = (uint16_t)newLength;


        /* Transferencia completa: no hay espacio
         * adicional para continuar recibiendo.
         */

        if (eventType == HAL_UART_RXEVENT_TC)
        {
            port->rxBufferFull = true;

            return;
        }


        /* =================================================
         * Rearmar DMA en el espacio restante
         * ================================================= */

        remainingMemory =
            (uint32_t)config->maxResponseSize -
            port->receivedLength;


        if (remainingMemory == 0U)
        {
            port->rxBufferFull = true;

            return;
        }


        status = HAL_UARTEx_ReceiveToIdle_DMA(
            huart,
            &port->activeRxBuffer[port->receivedLength],
            (uint16_t)remainingMemory
        );


        if (status == HAL_OK)
        {
            port->rxDmaActive = true;
        }
        else
        {
            port->uartErrorCode = HAL_UART_GetError(huart);

            port->rxError = true;
        }

        return;
    }


    /* Modalidad no reconocida */

    port->rxError = true;
}


/* =========================================================
 * Callback: error UART
 * ========================================================= */

void HAL_UART_ErrorCallback(UART_HandleTypeDef *huart)
{
    PortContainer_t *port;


    port = PortManager_FindPortByUart(huart);

    if (port == NULL)
    {
        return;
    }

    PortManager_SetRs485De(port, false);


    if ((port->state != PORT_TX) &&
        (port->state != PORT_WAIT_RX))
    {
        return;
    }


    port->uartErrorCode = HAL_UART_GetError(huart);

    port->txActive = false;

    port->rxDmaActive = false;

    port->rxError = true;
}


/* =========================================================
 * Procesamiento principal
 * ========================================================= */

void PortManager_Process(void)
{
    uint32_t currentTime = HAL_GetTick();


    for (uint8_t i = 0U; i < TOTAL_PORTS; i++)
    {
        PortContainer_t *port = &ports[i];


        if (port->state == PORT_OFF)
        {
            PhysicalBusState_t *bus = PortManager_FindPhysicalBus(port->huart);

            if ((bus == NULL) || (!bus->busBusy) || (bus->activeLogicalPort == i))
            {
                PortManager_SetRs485De(port, false);
            }
            continue;
        }

        if (!port->txActive)
        {
            PhysicalBusState_t *bus = PortManager_FindPhysicalBus(port->huart);

            if ((bus == NULL) || (!bus->busBusy) || (bus->activeLogicalPort == i))
            {
                PortManager_SetRs485De(port, false);
            }
        }


        /* Actualizar planificación */

        PortManager_UpdatePending(port, currentTime);


        /* Sondeo de transporte (p. ej. USB CDC) */

        if ((port->transportOps != NULL) && (port->transportOps->Poll != NULL))
        {
            port->transportOps->Poll(port, currentTime);
        }


        /* Ejecutar máquina de estados */

        PortManager_ProcessPort(port, currentTime);


        /* Consumir el buffer Ping-Pong listo mientras la UART ya está libre */

        if (port->processPending)
        {
            uint8_t *bufferToProcess = port->readyRxBuffer;
            uint16_t lengthToProcess = port->readyLength;
            void (*callback)(uint8_t, const uint8_t *, uint16_t) =
                port->readyCallback;

            port->processPending = false;
            port->readyRxBuffer  = NULL;
            port->readyLength    = 0U;
            port->readyCallback  = NULL;

            if ((callback != NULL) && (bufferToProcess != NULL))
            {
                callback(i, bufferToProcess, lengthToProcess);
            }
        }
    }
}

/* =========================================================
 * API pública: comandos custom remotos one-shot
 * ========================================================= */

bool PortManager_EnqueueCustomCmd(
    uint8_t portIdx,
    const uint8_t *cmd,
    uint16_t cmdLen,
    uint32_t timeoutMs
)
{
    uint32_t effectiveTimeout;

    if ((portIdx >= TOTAL_PORTS) ||
        (cmd == NULL) ||
        (cmdLen == 0U) ||
        (cmdLen > PORT_CUSTOM_CMD_MAX_LEN))
    {
        return false;
    }

    if ((ports[portIdx].state == PORT_OFF) || (ports[portIdx].driver == NULL))
    {
        return false;
    }

    if (s_customCmd.pending || s_customCmd.inFlight)
    {
        return false;
    }

    effectiveTimeout = (timeoutMs == 0U) ? PORT_CUSTOM_TIMEOUT_DEF : timeoutMs;
    if (effectiveTimeout > PORT_CUSTOM_TIMEOUT_MAX)
    {
        effectiveTimeout = PORT_CUSTOM_TIMEOUT_MAX;
    }

    memcpy(s_customCmd.txBuf, cmd, cmdLen);
    s_customCmd.txLen = cmdLen;
    s_customCmd.rspLen = 0U;
    s_customCmd.portIdx = portIdx;
    s_customCmd.status = PORT_CUSTOM_ST_PENDING;
    s_customCmd.hasResult = false;
    s_customCmd.inFlight = false;

    memset(&s_customCmd.cmdCfg, 0, sizeof(s_customCmd.cmdCfg));
    s_customCmd.cmdCfg.txData          = s_customCmd.txBuf;
    s_customCmd.cmdCfg.txLength        = cmdLen;
    s_customCmd.cmdCfg.periodMs        = 0U;
    s_customCmd.cmdCfg.timeoutMs       = effectiveTimeout;
    s_customCmd.cmdCfg.maxResponseSize = PORT_CUSTOM_RSP_MAX_LEN;
    s_customCmd.cmdCfg.ProcessResponse = NULL;
    s_customCmd.cmdCfg.rxMode          = SENSOR_RX_IDLE;
    s_customCmd.cmdCfg.ignoreCommAlarm = 1U;
    s_customCmd.cmdCfg.continuous_rx   = false;

    memset(&s_customCmd.runtime, 0, sizeof(s_customCmd.runtime));
    s_customCmd.runtime.config    = &s_customCmd.cmdCfg;
    s_customCmd.runtime.rxBufferA = s_customCmd.rspBuf;
    s_customCmd.runtime.rxBufferB = s_customCmd.rspBuf;

    s_customCmd.pending = true;
    return true;
}

bool PortManager_IsCustomCmdBusy(uint8_t portIdx)
{
    if (portIdx >= TOTAL_PORTS)
    {
        return false;
    }

    return (s_customCmd.pending || s_customCmd.inFlight) &&
           (s_customCmd.portIdx == portIdx);
}

bool PortManager_GetLastCustomRsp(
    uint8_t portIdx,
    uint8_t *outBuf,
    uint16_t outCap,
    uint16_t *outLen,
    uint8_t *outStatus
)
{
    if ((portIdx >= TOTAL_PORTS) || (outLen == NULL) || (outStatus == NULL))
    {
        return false;
    }

    *outLen = 0U;
    *outStatus = PORT_CUSTOM_ST_NONE;

    if (s_customCmd.portIdx != portIdx)
    {
        return false;
    }

    *outStatus = s_customCmd.status;

    if (s_customCmd.pending || s_customCmd.inFlight)
    {
        return true;
    }

    if (!s_customCmd.hasResult)
    {
        return false;
    }

    uint16_t copyLen = s_customCmd.rspLen;
    if ((outBuf != NULL) && (copyLen > outCap))
    {
        copyLen = outCap;
    }

    if ((outBuf != NULL) && (copyLen > 0U))
    {
        memcpy(outBuf, s_customCmd.rspBuf, copyLen);
    }

    *outLen = copyLen;
    return true;
}

void PortManager_ProcessCustomCmd(void)
{
    PortContainer_t *port;
    uint32_t currentTime;

    if (!s_customCmd.pending && !s_customCmd.inFlight)
    {
        return;
    }

    if (s_customCmd.portIdx >= TOTAL_PORTS)
    {
        s_customCmd.pending   = false;
        s_customCmd.inFlight  = false;
        s_customCmd.hasResult = true;
        s_customCmd.status    = PORT_CUSTOM_ST_ERROR;
        s_customCmd.rspLen    = 0U;
        return;
    }

    port = &ports[s_customCmd.portIdx];
    if (port->state == PORT_OFF)
    {
        s_customCmd.pending   = false;
        s_customCmd.inFlight  = false;
        s_customCmd.hasResult = true;
        s_customCmd.status    = PORT_CUSTOM_ST_ERROR;
        s_customCmd.rspLen    = 0U;
        return;
    }

    currentTime = HAL_GetTick();

    if ((port->transportOps != NULL) && (port->transportOps->Poll != NULL))
    {
        port->transportOps->Poll(port, currentTime);
    }

    PortManager_ProcessPort(port, currentTime);
}

bool PortManager_GetPortComm(uint8_t portIdx, PortCommParams_t *out)
{
    if ((portIdx >= TOTAL_PORTS) || (out == NULL))
    {
        return false;
    }

    if (s_portCommOverride[portIdx].valid)
    {
        *out = s_portCommOverride[portIdx].params;
        return true;
    }

    if (ports[portIdx].driver != NULL)
    {
        const SensorDriver_t *drv = ports[portIdx].driver;
        out->baud     = (drv->baudRate != 0U) ? drv->baudRate : 9600U;
        out->dataBits = PortManager_DecodeDataBits(drv->wordLength, drv->parity);
        out->parity   = PortManager_DecodeParity(drv->parity);
        out->stopBits = PortManager_DecodeStopBits(drv->stopBits);
        return true;
    }

    if (portUarts[portIdx] != NULL)
    {
        const UART_HandleTypeDef *huart = portUarts[portIdx];
        out->baud     = (huart->Init.BaudRate != 0U) ? huart->Init.BaudRate : 9600U;
        out->dataBits = PortManager_DecodeDataBits(huart->Init.WordLength, huart->Init.Parity);
        out->parity   = PortManager_DecodeParity(huart->Init.Parity);
        out->stopBits = PortManager_DecodeStopBits(huart->Init.StopBits);
        return true;
    }

    out->baud     = 9600U;
    out->dataBits = 8U;
    out->parity   = 0U;
    out->stopBits = 1U;
    return true;
}

bool PortManager_SetPortComm(uint8_t portIdx, const PortCommParams_t *params)
{
    if ((portIdx >= TOTAL_PORTS) || (params == NULL))
    {
        return false;
    }

    if ((params->baud < 1200U) || (params->baud > 921600U) ||
        ((params->dataBits != 7U) && (params->dataBits != 8U)) ||
        (params->parity > 2U) ||
        ((params->stopBits != 1U) && (params->stopBits != 2U)))
    {
        return false;
    }

    if ((ports[portIdx].transportMode == PORT_MODE_USB_CDC) || (portIdx == (uint8_t)PORT_USB))
    {
        PortManager_ApplyUsbCommParams(params);
    }
    else
    {
        UART_HandleTypeDef *huart = (ports[portIdx].huart != NULL)
            ? ports[portIdx].huart
            : portUarts[portIdx];

        if (huart != NULL)
        {
            for (uint8_t i = 0U; i < TOTAL_PORTS; i++)
            {
                PortContainer_t *p = &ports[i];
                if ((p->huart == huart) && (p->state != PORT_OFF))
                {
                    PortManager_SetRs485De(p, false);
                    if ((p->state != PORT_IDLE) || p->txActive || p->rxDmaActive)
                    {
                        if (!PortManager_AbortTransaction(p))
                        {
                            return false;
                        }
                        PortManager_ReleaseCommand(p);
                    }
                }
            }

            if ((huart->gState != HAL_UART_STATE_READY) ||
                (huart->RxState != HAL_UART_STATE_READY))
            {
                if (HAL_UART_Abort(huart) != HAL_OK)
                {
                    return false;
                }
            }

            huart->Init.BaudRate   = params->baud;
            huart->Init.WordLength = PortManager_EncodeHalWordLength(params->dataBits, params->parity);
            huart->Init.StopBits   = (params->stopBits == 2U) ? UART_STOPBITS_2 : UART_STOPBITS_1;
            huart->Init.Parity     = (params->parity == 1U) ? UART_PARITY_EVEN
                                   : ((params->parity == 2U) ? UART_PARITY_ODD : UART_PARITY_NONE);

            if (HAL_UART_Init(huart) != HAL_OK)
            {
                return false;
            }

            if (HAL_UARTEx_DisableFifoMode(huart) != HAL_OK)
            {
                return false;
            }
        }
    }

    s_portCommOverride[portIdx].valid  = true;
    s_portCommOverride[portIdx].params = *params;
    return true;
}
