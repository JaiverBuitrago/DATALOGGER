#include "PartisolDriver.h"

#include "AlarmManager.h"
#include "PortManager.h"
#include "data_security.h"
#include "storage.h"
#include "stm32h5xx_hal.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <float.h>
#include <limits.h>
#include <math.h>

/* =========================================================
 * Configuracion general
 * ========================================================= */

/* Comando dummy: el Partisol no recibe solicitudes, pero PortManager
 * exige txData != NULL y txLength > 0. Se envia un byte nulo cada hora
 * solo para satisfacer la API; el dispositivo lo ignora en RealTime. */

static const uint8_t partisol_dummy_tx[] = { 0x00U };

/* Cabecera CSV de salida (timestamp reemplaza Hora/Fecha del dispositivo). */
static const char partisol_csv_header[] =
    "timestamp,OPMODE,STATUS,FLOW_STD,FLOW_VOL,TEMP_AMB,PRES_AMB,HUM_AMB,"
    "VOL_1,FILTER_CNT,FILTER_EXCH,FILTER_TMP,ELEC_TMP\r\n";

/* Nombres abreviados de canal para logs/debug. */
static const char * const partisol_channel_names[PARTISOL_MAX_CHANNELS] =
{
    "OPMODE", "STATUS", "FLOW_STD", "FLOW_VOL", "TEMP_AMB",
    "PRES_AMB", "HUM_AMB", "VOL_1", "FILTER_CNT", "FILTER_EXCH",
    "FILTER_TMP", "ELEC_TMP"
};

#define PARTISOL_PORT_COUNT TOTAL_PORTS

/* =========================================================
 * Estado interno
 * ========================================================= */

/* Buffer residual por puerto para armar lineas entre eventos IDLE de UART. */
static uint8_t partisolLineBuf[PARTISOL_PORT_COUNT][PARTISOL_MAX_LINE_SIZE];
static uint16_t partisolLineLen[PARTISOL_PORT_COUNT];

/* Diagnostico por puerto y agregado global. */
static PartisolDriver_Diagnostics_t partisolPortDiag[PARTISOL_PORT_COUNT];
static PartisolDriver_Diagnostics_t partisolDiag;

/* =========================================================
 * Prototipos internos
 * ========================================================= */

static bool Partisol_IsNumeric(const uint8_t *s, uint16_t len, float *out);
static bool Partisol_ParseLine(const uint8_t *data, uint16_t length,
                               float *values, uint8_t *count);
static bool Partisol_QueueCsvRow(uint8_t port, const float *values,
                                 uint8_t count);

/* =========================================================
 * Utilidad: verificar si un token es numerico
 * ========================================================= */

static bool Partisol_IsNumeric(const uint8_t *s, uint16_t len, float *out)
{
    char txt[24];
    char *end;
    float v;

    if (s == NULL || out == NULL || len == 0U || len >= sizeof(txt))
    {
        return false;
    }

    memcpy(txt, s, len);
    txt[len] = '\0';

    v = strtof(txt, &end);
    if (end == txt || *end != '\0')
    {
        return false;
    }

    if (v != v || v > FLT_MAX || v < -FLT_MAX)
    {
        return false;
    }

    *out = v;
    return true;
}

/* =========================================================
 * Parser de una linea Partisol
 *
 * Entrada:  Hora, Fecha, #,Value,#,Value,#,Value...
 * Salida:   values[] con los Value en orden, count = cantidad valida.
 *           Se ignoran Hora, Fecha y los codigos PRC (#).
 * ========================================================= */

static bool Partisol_ParseLine(const uint8_t *data, uint16_t length,
                               float *values, uint8_t *count)
{
    uint16_t i = 0U;
    uint16_t field = 0U;
    uint8_t chIndex = 0U;

    if (data == NULL || values == NULL || count == NULL)
    {
        return false;
    }

    *count = 0U;

    for (uint8_t c = 0; c < PARTISOL_MAX_CHANNELS; c++)
    {
        values[c] = 0.0f;
    }

    while (i <= length)
    {
        uint16_t start = i;

        /* Buscar fin de campo (coma o fin de buffer). */
        while (i < length && data[i] != (uint8_t)',')
        {
            i++;
        }

        uint16_t fieldLen = (uint16_t)(i - start);

        /* Validar los primeros dos campos: Hora (con ':') y Fecha (con '/' o '-'). */
        if (field == 0U)
        {
            if ((fieldLen < 5U) || (memchr(&data[start], ':', fieldLen) == NULL))
            {
                return false;
            }
            field++;
            if (i < length)
            {
                i++; /* saltar coma */
            }
            continue;
        }
        else if (field == 1U)
        {
            if ((fieldLen < 6U) ||
                ((memchr(&data[start], '/', fieldLen) == NULL) &&
                 (memchr(&data[start], '-', fieldLen) == NULL)))
            {
                return false;
            }
            field++;
            if (i < length)
            {
                i++; /* saltar coma */
            }
            continue;
        }

        /* A partir del campo 2, esperamos pares: #,Value.
         * field-2 par  => codigo PRC: ignorar.
         * field-2 impar => valor numerico: guardar. */

        if (((field - 2U) % 2U) == 0U)
        {
            /* Es un codigo PRC: ignorar. */
        }
        else
        {
            /* Es un valor numerico. */
            if (chIndex < PARTISOL_MAX_CHANNELS)
            {
                float v = 0.0f;
                if (!Partisol_IsNumeric(&data[start], fieldLen, &v))
                {
                    return false;
                }
                values[chIndex] = v;
                chIndex++;
            }
        }

        field++;

        if (i < length)
        {
            i++; /* saltar coma */
        }
        else
        {
            break;
        }
    }

    *count = chIndex;
    return (chIndex == PARTISOL_MAX_CHANNELS);
}

/* =========================================================
 * Formatear y encolar una fila CSV (la escribe DataSecurity)
 * ========================================================= */

static bool Partisol_QueueCsvRow(uint8_t port, const float *values,
                                 uint8_t count)
{
    char line[DATA_SECURITY_CSV_LINE_SIZE];
    char filename[24];
    char timestampText[20];
    char formatted[PARTISOL_MAX_CHANNELS][16];
    int written;
    int add;

    if (port >= PARTISOL_PORT_COUNT || values == NULL)
    {
        return false;
    }

    if (!Storage_GetCsvTimestamp(timestampText, sizeof(timestampText)))
    {
        partisolPortDiag[port].formatErrorCount++;
        partisolDiag.formatErrorCount++;
        return false;
    }

    for (uint8_t i = 0U; i < count && i < PARTISOL_MAX_CHANNELS; i++)
    {
        double scaled = (double)values[i] * 1000.0;
        if (!isfinite(scaled) ||
            scaled > ((double)INT32_MAX - 0.5) ||
            scaled < ((double)INT32_MIN + 0.5))
        {
            partisolPortDiag[port].formatErrorCount++;
            partisolDiag.formatErrorCount++;
            return false;
        }
        int32_t milli = (scaled >= 0.0) ? (int32_t)(scaled + 0.5)
                                        : (int32_t)(scaled - 0.5);
        int32_t intPart = milli / 1000;
        int32_t fracPart = milli % 1000;
        if (fracPart < 0)
        {
            fracPart = -fracPart;
        }

        written = snprintf(formatted[i], sizeof(formatted[i]),
                           "%ld.%03lu", (long)intPart,
                           (unsigned long)fracPart);
        if (written <= 0 || (size_t)written >= sizeof(formatted[i]))
        {
            partisolPortDiag[port].formatErrorCount++;
            partisolDiag.formatErrorCount++;
            return false;
        }
    }

    /* Construir la fila: timestamp, v0, v1, ... vN */
    written = snprintf(line, sizeof(line), "%s", timestampText);
    if (written <= 0 || (size_t)written >= sizeof(line))
    {
        partisolPortDiag[port].formatErrorCount++;
        partisolDiag.formatErrorCount++;
        return false;
    }

    for (uint8_t i = 0U; i < count && i < PARTISOL_MAX_CHANNELS; i++)
    {
        add = snprintf(line + written, sizeof(line) - (size_t)written,
                       ",%s", formatted[i]);
        if (add <= 0 || add >= (int)(sizeof(line) - (size_t)written))
        {
            partisolPortDiag[port].formatErrorCount++;
            partisolDiag.formatErrorCount++;
            return false;
        }
        written += add;
    }

    add = snprintf(line + written, sizeof(line) - (size_t)written, "\r\n");
    if (add <= 0 || add >= (int)(sizeof(line) - (size_t)written))
    {
        partisolPortDiag[port].formatErrorCount++;
        partisolDiag.formatErrorCount++;
        return false;
    }

    /* Nombre de archivo: P<puerto>_PARTISOL.csv */
    written = snprintf(filename, sizeof(filename), "P%u_PARTISOL.csv",
                       (unsigned int)(port + 1U));
    if (written <= 0 || (size_t)written >= sizeof(filename))
    {
        partisolPortDiag[port].formatErrorCount++;
        partisolDiag.formatErrorCount++;
        return false;
    }

    if (!DataSecurity_EnqueueCsv(filename, partisol_csv_header, line))
    {
        partisolPortDiag[port].queueErrorCount++;
        partisolDiag.queueErrorCount++;
        return false;
    }

    partisolPortDiag[port].lineCount++;
    partisolDiag.lineCount++;
    printf("[PARTISOL] queued port=P%u file=%s line=%s",
           (unsigned int)(port + 1U), filename, line);

    return true;
}

/* =========================================================
 * Callback de respuesta: se invoca cada vez que UART IDLE
 * entrega una linea completa del Partisol.
 * ========================================================= */

static void Partisol_ProcessResponse(uint8_t port,
                                     const uint8_t *data,
                                     uint16_t length)
{
    float values[PARTISOL_MAX_CHANNELS];
    uint8_t count = 0U;
    uint8_t *lineBuf;
    uint16_t *lineLen;

    if (port >= PARTISOL_PORT_COUNT)
    {
        return;
    }

    if (data == NULL || length == 0U)
    {
        partisolPortDiag[port].parseErrorCount++;
        partisolDiag.parseErrorCount++;
        return;
    }

    lineBuf = partisolLineBuf[port];
    lineLen = &partisolLineLen[port];

    /* Acumular bytes residuales en el buffer de linea del puerto */
    for (uint16_t i = 0U; i < length; i++)
    {
        uint8_t c = data[i];

        if (*lineLen < PARTISOL_MAX_LINE_SIZE - 1U)
        {
            lineBuf[(*lineLen)++] = c;
        }

        /* Fin de linea: CR o LF */
        if (c == (uint8_t)'\r' || c == (uint8_t)'\n')
        {
            if (*lineLen > 2U)
            {
                /* Quitar terminadores finales para parsear limpio */
                uint16_t cleanLen = *lineLen;
                while (cleanLen > 0U &&
                       (lineBuf[cleanLen - 1U] == (uint8_t)'\r' ||
                        lineBuf[cleanLen - 1U] == (uint8_t)'\n'))
                {
                    cleanLen--;
                }

                if (Partisol_ParseLine(lineBuf, cleanLen,
                                       values, &count))
                {
                    AlarmManager_ReportCommOk(port);
                    if (count > 1U)
                    {
                        uint32_t statusCode = (values[1] > 0.5f) ? (uint32_t)(values[1] + 0.5f) : 0U;
                        char summary[16];

                        if (statusCode == 0U)
                        {
                            summary[0] = '\0';
                        }
                        else
                        {
                            (void)snprintf(summary, sizeof(summary), "ST:%lu", (unsigned long)statusCode);
                        }
                        AlarmManager_ReportSensorStatus(port, statusCode, statusCode, summary);
                    }
                    Partisol_QueueCsvRow(port, values, count);
                }
                else
                {
                    partisolPortDiag[port].parseErrorCount++;
                    partisolDiag.parseErrorCount++;
                    printf("[PARTISOL] parse err port=P%u len=%u\r\n",
                           (unsigned int)(port + 1U),
                           (unsigned int)cleanLen);
                }
            }

            *lineLen = 0U;
        }
    }
}

/* =========================================================
 * Trama TX dummy (solo para satisfacer PortManager, no se usa realmente)
 * ========================================================= */

static const SensorCommand_t partisol_commands[] =
{
    {
        .txData = partisol_dummy_tx,
        .txLength = (uint16_t)sizeof(partisol_dummy_tx),
        .periodMs = PARTISOL_COMMAND_PERIOD_MS,
        .timeoutMs = PARTISOL_COMMAND_TIMEOUT_MS,
        .maxResponseSize = PARTISOL_MAX_LINE_SIZE,
        .ProcessResponse = Partisol_ProcessResponse,
        .rxMode = SENSOR_RX_IDLE,
        .responseLength = 0U,
        .terminator = 0U,
        .idleTimeoutMs = 0U,
        .continuous_rx = 1U
    }
};

/* =========================================================
 * Descriptor del driver Partisol 2025
 * ========================================================= */

const SensorDriver_t Partisol2025_Driver =
{
    .family = "Partisol",
    .model = "2025",
    .baudRate = 9600U,
    .wordLength = UART_WORDLENGTH_8B,
    .stopBits = UART_STOPBITS_1,
    .parity = UART_PARITY_NONE,
    .commands = partisol_commands,
    .commandCount = (uint16_t)(sizeof(partisol_commands) /
                              sizeof(partisol_commands[0])),
    .Init = PartisolDriver_Init,
    .Tick = PartisolDriver_Tick,
    .ForceFlush = PartisolDriver_ForceFlush
};

/* =========================================================
 * Inicializacion publica
 * ========================================================= */

void PartisolDriver_Init(void)
{
    (void)partisol_channel_names;
    memset(partisolLineBuf, 0, sizeof(partisolLineBuf));
    memset(partisolLineLen, 0, sizeof(partisolLineLen));
    memset(partisolPortDiag, 0, sizeof(partisolPortDiag));
    memset(&partisolDiag, 0, sizeof(partisolDiag));
}

/* =========================================================
 * Control publico de estado y cierre forzado
 * ========================================================= */

void PartisolDriver_ForceFlush(void)
{
    /* No hay acumuladores en RAM: cada linea se encola al llegar.
     * No hay nada que forzar. */
    (void)0;
}

void PartisolDriver_Tick(void)
{
    /* No hay planificacion de comandos periodicos para este driver:
     * el dispositivo envia streaming continuo. No hay nada que hacer
     * aqui aparte de existir para cumplir la interface del driver. */
    (void)0;
}

/* =========================================================
 * Diagnostico publico
 * ========================================================= */

const PartisolDriver_Diagnostics_t *PartisolDriver_GetDiagnostics(void)
{
    return &partisolDiag;
}

const PartisolDriver_Diagnostics_t *PartisolDriver_GetPortDiagnostics(uint8_t port)
{
    if (port >= PARTISOL_PORT_COUNT)
    {
        return NULL;
    }
    return &partisolPortDiag[port];
}
