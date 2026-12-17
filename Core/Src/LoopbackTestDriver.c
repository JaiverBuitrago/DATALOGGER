
#include "LoopbackTestDriver.h"

#include <stdbool.h>
#include <stddef.h>

/* =========================================================
 * Datos de prueba TX
 * ========================================================= */

static const uint8_t loopbackTxData[] =
{
    0x41U,
    0x42U,
    0x43U,
    0x44U
};


/* =========================================================
 * Variables de diagnóstico
 * ========================================================= */

volatile uint8_t LoopbackTest_LastRx[8] = {0U};
volatile uint16_t LoopbackTest_LastRxLength = 0U;
volatile uint32_t LoopbackTest_ResponseCount = 0U;
volatile uint32_t LoopbackTest_PassCount = 0U;
volatile uint32_t LoopbackTest_FailCount = 0U;
volatile uint8_t LoopbackTest_LastResult = LOOPBACK_RESULT_NONE;


/* =========================================================
 * Procesamiento de respuesta
 * ========================================================= */

static void LoopbackTest_ProcessResponse(
    uint8_t port,
    const uint8_t *data,
    uint16_t length
)
{
    bool responseMatches = true;
    uint16_t copyLength = length;

    (void)port;

    if (data == NULL)
    {
        responseMatches = false;
        copyLength = 0U;
    }

    if (copyLength > sizeof(LoopbackTest_LastRx))
    {
        copyLength = (uint16_t)sizeof(LoopbackTest_LastRx);
    }

    /* Limpiar el buffer de diagnóstico */
    for (uint16_t i = 0U; i < sizeof(LoopbackTest_LastRx); i++)
    {
        LoopbackTest_LastRx[i] = 0U;
    }

    /* Copiar los bytes recibidos para inspección */
    for (uint16_t i = 0U; i < copyLength; i++)
    {
        LoopbackTest_LastRx[i] = data[i];
    }

    LoopbackTest_LastRxLength = length;
    LoopbackTest_ResponseCount++;

    /* La prueba espera exactamente los cuatro bytes TX */
    if (length != sizeof(loopbackTxData))
    {
        responseMatches = false;
    }

    if (data == NULL)
    {
        responseMatches = false;
    }
    else
    {
        for (uint16_t i = 0U; i < sizeof(loopbackTxData); i++)
        {
            if ((i >= length) || (data[i] != loopbackTxData[i]))
            {
                responseMatches = false;
            }
        }
    }

    if (responseMatches)
    {
        LoopbackTest_LastResult = LOOPBACK_RESULT_PASS;
        LoopbackTest_PassCount++;
    }
    else
    {
        LoopbackTest_LastResult = LOOPBACK_RESULT_FAIL;
        LoopbackTest_FailCount++;
    }
}


/* =========================================================
 * Configuración de comandos
 * ========================================================= */

static const SensorCommand_t loopbackCommands[] =
{
    {
        .txData = loopbackTxData,
        .txLength = (uint16_t)sizeof(loopbackTxData),

        .periodMs = 1000U,
        .timeoutMs = 500U,

        .maxResponseSize = 8U,

        .ProcessResponse = LoopbackTest_ProcessResponse,

        .rxMode = SENSOR_RX_TERMINATOR,
        .responseLength = 0U,
        .terminator = 0x44U,
        .idleTimeoutMs = 0U
    }
};


/* =========================================================
 * Driver de prueba UART4 loopback
 * ========================================================= */

const SensorDriver_t LoopbackTestDriver =
{
    .family = "TEST",
    .model = "UART4_LOOPBACK",
    .commands = loopbackCommands,
    .commandCount = (uint16_t)(
        sizeof(loopbackCommands) / sizeof(loopbackCommands[0])
    ),
    .Init = NULL,
    .Tick = NULL
};
