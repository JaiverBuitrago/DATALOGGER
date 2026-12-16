#include "PortManager.h"
#include <stdio.h>
#include <string.h>

/* =========================================================
 * Configuración interna
 * ========================================================= */

#define PORT_NO_COMMAND                   0xFFFFU
#define PORT_MANAGER_RESUME_COOLDOWN_MS   2000U


/* =========================================================
 * UART handles declarados en main.c
 * ========================================================= */

extern UART_HandleTypeDef huart4;
extern UART_HandleTypeDef huart5;
extern UART_HandleTypeDef huart6;
extern UART_HandleTypeDef huart7;
extern UART_HandleTypeDef huart9;


/* =========================================================
 * Asociación entre puertos lógicos y UART físicas
 * ========================================================= */

static UART_HandleTypeDef * const portUarts[TOTAL_PORTS] =
{
    &huart4,
    &huart5,
    &huart6,
    &huart7,
    &huart9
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
 * Información interna de cada puerto
 * ========================================================= */

typedef struct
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

    uint32_t responseStartTick;


    /* Máquina de estados */

    volatile PortState_t state;

} PortContainer_t;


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


/* =========================================================
 * Contadores de memoria y control de reanudación
 * ========================================================= */

static uint32_t rxMemoryUsed = 0U;

static uint32_t commandMemoryUsed = 0U;

static uint32_t lastResumeTick = 0U;

static bool hasResumedOnce = false;


/* =========================================================
 * Prototipos internos
 * ========================================================= */

static void PortManager_UpdatePending(
    PortContainer_t *port,
    uint32_t currentTime
);

static void PortManager_SelectCommand(
    PortContainer_t *port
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


/* =========================================================
 * Inicialización
 * ========================================================= */

void PortManager_Init(void)
{
    memset(rxMemory, 0, sizeof(rxMemory));

    memset(commandMemory, 0, sizeof(commandMemory));

    memset(ports, 0, sizeof(ports));

    rxMemoryUsed = 0U;

    commandMemoryUsed = 0U;

    lastResumeTick = 0U;

    hasResumedOnce = false;

    for (uint8_t i = 0U; i < TOTAL_PORTS; i++)
    {
        ports[i].state = PORT_OFF;

        ports[i].currentCommand = PORT_NO_COMMAND;
    }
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


    /* Validar argumentos y configuración UART del driver */

    if ((huart == NULL) ||
        (driver == NULL) ||
        (driver->commands == NULL) ||
        (driver->commandCount == 0U) ||
        (driver->baudRate == 0U))
    {
        return false;
    }


    /* Verificar registro previo */

    if (ports[index].state != PORT_OFF)
    {
        return false;
    }


    /* Evitar duplicar UART */

    for (uint8_t i = 0U; i < TOTAL_PORTS; i++)
    {
        if ((i != (uint8_t)index) &&
            (ports[i].huart == huart))
        {
            return false;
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
     * Reconfigurar periférico UART según el driver
     * ===================================================== */

    huart->Init.BaudRate   = driver->baudRate;
    huart->Init.WordLength = driver->wordLength;
    huart->Init.StopBits   = driver->stopBits;
    huart->Init.Parity     = driver->parity;

    if (HAL_UART_Init(huart) != HAL_OK)
    {
        return false;
    }

    if (HAL_UARTEx_DisableFifoMode(huart) != HAL_OK)
    {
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
            continue;
        }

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
}


/* =========================================================
 * Buscar puerto mediante UART
 * ========================================================= */

static PortContainer_t *PortManager_FindPortByUart(
    UART_HandleTypeDef *huart
)
{
    if (huart == NULL)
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
    PortContainer_t *port
)
{
    if (port->state != PORT_IDLE)
    {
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
    HAL_StatusTypeDef status;

    CommandRuntime_t *runtime;

    const SensorCommand_t *config;

    uint16_t commandIndex;

    uint16_t rxLength;


    commandIndex = port->currentCommand;


    /* Validar comando */

    if (commandIndex >= port->commandCount)
    {
        port->state = PORT_ERROR;

        return;
    }


    runtime = &port->commands[commandIndex];

    config = runtime->config;


    if ((config == NULL) ||
        (runtime->rxBufferA == NULL) ||
        (runtime->rxBufferB == NULL))
    {
        port->state = PORT_ERROR;

        return;
    }


    /* Para modo continuo (streaming): si el DMA ya está activo, no hacer
     * nada (ya fue rearmeado en el callback de recepción). El puerto
     * permanece recibiendo constantemente. */

    if (config->continuous_rx && port->rxDmaActive)
    {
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


    /* =====================================================
     * Determinar longitud DMA
     * ===================================================== */

    if (config->rxMode == SENSOR_RX_FIXED_LENGTH)
    {
        rxLength = config->responseLength;
    }
    else
    {
        rxLength = config->maxResponseSize;
    }


    /* =====================================================
     * Limpiar RDR y flags residuales antes de armar DMA
     * ===================================================== */

    if (!config->continuous_rx)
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

    /* =====================================================
     * Iniciar recepción DMA antes de transmitir
     * ===================================================== */

    if (config->rxMode == SENSOR_RX_FIXED_LENGTH)
    {
        status = HAL_UART_Receive_DMA(
            port->huart,
            port->activeRxBuffer,
            rxLength
        );
    }
    else
    {
        status = HAL_UARTEx_ReceiveToIdle_DMA(
            port->huart,
            port->activeRxBuffer,
            rxLength
        );
    }


    if (status != HAL_OK)
    {
        port->uartErrorCode = HAL_UART_GetError(port->huart);

        port->rxError = true;

        port->state = PORT_ERROR;

        return;
    }


    port->rxDmaActive = true;


    /* =====================================================
     * Para modo continuo (streaming): no enviar comando de solicitud,
     * solo mantener RX DMA activo. El puerto permanece recibiendo
     * constantemente sin depender de un comando TX.
     * ===================================================== */

    if (config->continuous_rx)
    {
        port->txActive = false;
        port->txComplete = true;

        port->responseStartTick = HAL_GetTick();

        port->state = PORT_WAIT_RX;

        return;
    }


    /* =====================================================
     * Iniciar transmisión no bloqueante por interrupción
     * ===================================================== */

    port->txActive = true;

    status = HAL_UART_Transmit_IT(
        port->huart,
        (uint8_t *)config->txData,
        config->txLength
    );


    if (status != HAL_OK)
    {
        port->txActive = false;

        port->uartErrorCode = HAL_UART_GetError(port->huart);

        port->rxError = true;

        port->state = PORT_ERROR;

        return;
    }


    port->responseStartTick = HAL_GetTick();

    port->state = PORT_WAIT_RX;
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
    HAL_StatusTypeDef status;


    if (port->txActive)
    {
        status = HAL_UART_AbortTransmit_IT(port->huart);

        if (status == HAL_OK)
        {
            port->txActive = false;
        }
        else
        {
            port->uartErrorCode = HAL_UART_GetError(port->huart);
            return false;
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
            return false;
        }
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


    if (commandIndex < port->commandCount)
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

            PortManager_SelectCommand(port);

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

            commandIndex = port->currentCommand;

            if (commandIndex >= port->commandCount)
            {
                port->state = PORT_ERROR;

                break;
            }


            runtime = &port->commands[commandIndex];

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

                /* Esperar si el buffer anterior aún no fue consumido */

                if (port->processPending)
                {
                    break;
                }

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

            if (!PortManager_AbortTransaction(port))
            {
                break;
            }

            if ((port->driver != NULL) && (port->driver->OnCommandError != NULL))
            {
                port->driver->OnCommandError(
                    (uint8_t)(port - &ports[0]),
                    port->currentCommand,
                    (uint8_t)port->state
                );
            }

            PortManager_ReleaseCommand(port);

            break;


        /* -------------------------------------------------
         * Error de comunicación
         * ------------------------------------------------- */

        case PORT_ERROR:

            if (!PortManager_AbortTransaction(port))
            {
                break;
            }

            if ((port->driver != NULL) && (port->driver->OnCommandError != NULL))
            {
                port->driver->OnCommandError(
                    (uint8_t)(port - &ports[0]),
                    port->currentCommand,
                    (uint8_t)port->state
                );
            }

            PortManager_ReleaseCommand(port);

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


    port->txActive = false;

    port->txComplete = true;
}


/* =========================================================
 * Callback: recepción DMA de longitud fija
 * ========================================================= */

void HAL_UART_RxCpltCallback(UART_HandleTypeDef *huart)
{
    PortContainer_t *port;

    uint16_t commandIndex;


    port = PortManager_FindPortByUart(huart);

    if (port == NULL)
    {
        return;
    }


    if ((port->state != PORT_TX) &&
        (port->state != PORT_WAIT_RX))
    {
        return;
    }


    commandIndex = port->currentCommand;

    if (commandIndex >= port->commandCount)
    {
        return;
    }


    CommandRuntime_t *runtime = &port->commands[commandIndex];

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


    if ((port->state != PORT_TX) &&
        (port->state != PORT_WAIT_RX))
    {
        return;
    }


    /* Identificar comando */

    if (port->currentCommand >= port->commandCount)
    {
        return;
    }


    runtime = &port->commands[port->currentCommand];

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


        port->receivedLength = Size;

        port->rxComplete = true;

        /* Para modo continuo (streaming): rearmar RX DMA inmediatamente
         * para seguir recibiendo la siguiente línea sin depender de un
         * nuevo comando de solicitud. */

        if (config->continuous_rx)
        {
            runtime->useBufferB = !runtime->useBufferB;

            port->activeRxBuffer = runtime->useBufferB
                ? runtime->rxBufferB
                : runtime->rxBufferA;

            status = HAL_UARTEx_ReceiveToIdle_DMA(
                huart,
                port->activeRxBuffer,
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
            continue;
        }


        /* Actualizar planificación */

        PortManager_UpdatePending(port, currentTime);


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
