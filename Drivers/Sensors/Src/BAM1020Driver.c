#include "BAM1020Driver.h"

#include "AlarmManager.h"
#include "PortManager.h"
#include "data_security.h"
#include "storage.h"
#include "stm32h5xx_hal.h"

#include <float.h>
#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* =========================================================
 * Configuracion general
 * ========================================================= */

#define BAM1020_COMMAND_PERIOD_MS             30000U  /* Consulta new data cada 30 s */
#define BAM1020_COMMAND_TIMEOUT_MS            10000U  /* Timeout de respuesta */
#define BAM1020_MAX_RESPONSE_SIZE              1024U  /* Respuesta CSV completa + '*' */
#define BAM1020_PORT_COUNT                    TOTAL_PORTS
#define BAM1020_CSV_LINE_SIZE                    96U
#define BAM1020_MAX_CONSECUTIVE_ERRORS            3U

/* Baudrate por defecto del BAM-1020 (manual Rev G: 115200; manuales antiguos: 9600). */
#define BAM1020_DEFAULT_BAUDRATE               19200U

/* Handshake de modo terminal (via PortManager) */
#define BAM1020_TERMINAL_HANDSHAKE_PERIOD_MS   5000U  /* Reintento cada 5 s */
#define BAM1020_HANDSHAKE_TIMEOUT_MS           3000U  /* Timeout de handshake */
#define BAM1020_HANDSHAKE_MAX_RESPONSE_SIZE      32U  /* Prompt '*' + residuales */

/* =========================================================
 * Identificacion del modelo
 * ========================================================= */

typedef enum
{
    BAM1020_MODEL_STD = 0,
    BAM1020_MODEL_COUNT
} BAM1020_ModelId_t;

typedef struct
{
    const char *tag;          /* Nombre corto para el CSV: BAM1020 -> P5_BAM1020.csv */
    const char *csvHeader;
    uint8_t fieldCount;
} BAM1020_ModelInfo_t;

static const BAM1020_ModelInfo_t bam1020ModelInfo[BAM1020_MODEL_COUNT] =
{
    [BAM1020_MODEL_STD] =
    {
        "BAM1020",
        "timestamp,Conc,Flow,AT,BP,Status\r\n",
        6U
    }
};

/* =========================================================
 * Estado de adquisicion (uno por puerto)
 * ========================================================= */

typedef struct
{
    float conc;      /* Concentracion ug/m3 */
    float flow;      /* Caudal lpm */
    float at;        /* Temperatura ambiente C */
    float bp;        /* Presion barometrica mmHg */
    uint16_t status; /* Estado de alarma */
} BAM1020_Sample_t;

static BAM1020_Sample_t bam1020Samples[BAM1020_PORT_COUNT];
static bool bam1020TerminalReady[BAM1020_PORT_COUNT];
static bool bam1020PortActive[BAM1020_PORT_COUNT];
static BAM1020_ModelId_t bam1020PortModel[BAM1020_PORT_COUNT];
static uint8_t bam1020ConsecutiveErrors[BAM1020_PORT_COUNT];

/* =========================================================
 * Diagnostico
 * ========================================================= */

static BAM1020Driver_Diagnostics_t bam1020Diagnostics;

/* =========================================================
 * Prototipos internos
 * ========================================================= */

static void BAM1020_ProcessHandshake(
    uint8_t port,
    const uint8_t *data,
    uint16_t length
);

static void BAM1020_ProcessNewData(
    uint8_t port,
    const uint8_t *data,
    uint16_t length
);

static bool BAM1020_IsCommandEnabled(
    uint8_t port,
    uint16_t commandIndex
);

static void BAM1020_OnCommandError(
    uint8_t port,
    uint16_t commandIndex,
    uint8_t errorType
);

static bool BAM1020_BuildFilename(
    uint8_t port,
    char *destination,
    size_t destinationSize
);

static bool BAM1020_QueueCsvRow(
    uint8_t port,
    const BAM1020_Sample_t *sample
);

static bool BAM1020_FormatFixed(
    float value,
    char *destination,
    size_t destinationSize
);

static bool BAM1020_GetCsvTimestamp(
    char *destination,
    size_t destinationSize
);

static bool BAM1020_IsCsvLine(
    const uint8_t *data,
    uint16_t start,
    uint16_t end
);

static uint16_t BAM1020_SplitCsv(
    const uint8_t *data,
    uint16_t start,
    uint16_t end,
    uint16_t *tokenStarts,
    uint16_t *tokenLengths,
    uint16_t maxTokens
);

static bool BAM1020_ParseNumeric(
    const uint8_t *data,
    uint16_t start,
    uint16_t length,
    float *value
);

/* =========================================================
 * Utilidades
 * ========================================================= */

static bool BAM1020_IsDigit(uint8_t c)
{
    return (c >= (uint8_t)'0') && (c <= (uint8_t)'9');
}

static bool BAM1020_IsCsvLine(
    const uint8_t *data,
    uint16_t start,
    uint16_t end
)
{
    uint16_t i;
    uint16_t commaCount = 0U;

    if ((data == NULL) || (start >= end))
    {
        return false;
    }

    while ((start < end) &&
           ((data[start] == (uint8_t)' ') || (data[start] == (uint8_t)'\t')))
    {
        start++;
    }

    if ((start >= end) || !BAM1020_IsDigit(data[start]))
    {
        return false;
    }

    for (i = start; i < end; i++)
    {
        if (data[i] == (uint8_t)',')
        {
            commaCount++;
        }
    }

    /* 15+ tokens requieren al menos 14 comas separadoras */
    return (commaCount >= 14U);
}

static uint16_t BAM1020_SplitCsv(
    const uint8_t *data,
    uint16_t start,
    uint16_t end,
    uint16_t *tokenStarts,
    uint16_t *tokenLengths,
    uint16_t maxTokens
)
{
    uint16_t count = 0U;
    uint16_t i = start;
    uint16_t tokenStart = start;

    while (i <= end && count < maxTokens)
    {
        if (i == end || data[i] == (uint8_t)',')
        {
            tokenStarts[count] = tokenStart;
            tokenLengths[count] = (uint16_t)(i - tokenStart);
            count++;
            tokenStart = (uint16_t)(i + 1U);
        }
        i++;
    }

    return count;
}

static bool BAM1020_ParseNumeric(
    const uint8_t *data,
    uint16_t start,
    uint16_t length,
    float *value
)
{
    char text[24];
    char *end;
    float parsed;

    if (data == NULL || value == NULL)
    {
        return false;
    }

    while ((length > 0U) &&
           ((data[start] == (uint8_t)' ') ||
            (data[start] == (uint8_t)'\t') ||
            (data[start] == (uint8_t)'\r') ||
            (data[start] == (uint8_t)'\n')))
    {
        start++;
        length--;
    }

    while ((length > 0U) &&
           ((data[start + length - 1U] == (uint8_t)' ') ||
            (data[start + length - 1U] == (uint8_t)'\t') ||
            (data[start + length - 1U] == (uint8_t)'\r') ||
            (data[start + length - 1U] == (uint8_t)'\n')))
    {
        length--;
    }

    if ((length == 0U) || (length >= sizeof(text)))
    {
        return false;
    }

    for (uint16_t i = 0U; i < length; i++)
    {
        text[i] = (char)data[start + i];
    }
    text[length] = '\0';

    parsed = strtof(text, &end);

    if ((end == text) || (*end != '\0'))
    {
        return false;
    }

    if (isnan(parsed) || isinf(parsed))
    {
        return false;
    }

    *value = parsed;
    return true;
}

static bool BAM1020_FormatFixed(
    float value,
    char *destination,
    size_t destinationSize
)
{
    double scaledValue;
    int32_t milliValue;
    int32_t integerPart;
    int32_t fractionalPart;
    uint32_t absoluteFraction;
    int written;

    if (destination == NULL || destinationSize == 0U)
    {
        return false;
    }

    scaledValue = (double)value * 1000.0;

    if ((scaledValue > ((double)INT32_MAX - 1.0)) ||
        (scaledValue < ((double)INT32_MIN + 1.0)))
    {
        return false;
    }

    if (scaledValue >= 0.0)
    {
        milliValue = (int32_t)(scaledValue + 0.5);
    }
    else
    {
        milliValue = (int32_t)(scaledValue - 0.5);
    }

    integerPart = milliValue / 1000;
    fractionalPart = milliValue % 1000;

    if (fractionalPart < 0)
    {
        absoluteFraction = (uint32_t)(-fractionalPart);
    }
    else
    {
        absoluteFraction = (uint32_t)fractionalPart;
    }

    if ((milliValue < 0) && (integerPart == 0))
    {
        written = snprintf(
            destination,
            destinationSize,
            "-0.%03lu",
            (unsigned long)absoluteFraction
        );
    }
    else
    {
        written = snprintf(
            destination,
            destinationSize,
            "%ld.%03lu",
            (long)integerPart,
            (unsigned long)absoluteFraction
        );
    }

    return ((written > 0) && ((size_t)written < destinationSize));
}

static bool BAM1020_GetCsvTimestamp(
    char *destination,
    size_t destinationSize
)
{
    return Storage_GetCsvTimestamp(destination, destinationSize);
}

/* =========================================================
 * Nombre de fichero: P<puerto>_BAM1020.csv
 * ========================================================= */

static bool BAM1020_BuildFilename(
    uint8_t port,
    char *destination,
    size_t destinationSize
)
{
    int written;

    if ((port >= BAM1020_PORT_COUNT) ||
        (destination == NULL) || (destinationSize == 0U))
    {
        return false;
    }

    written = snprintf(
        destination,
        destinationSize,
        "P%u_%s.csv",
        (unsigned int)(port + 1U),
        bam1020ModelInfo[BAM1020_MODEL_STD].tag
    );

    return ((written > 0) && ((size_t)written < destinationSize));
}

/* =========================================================
 * Encolar fila CSV (lo escribe DataSecurity)
 * ========================================================= */

static bool BAM1020_QueueCsvRow(
    uint8_t port,
    const BAM1020_Sample_t *sample
)
{
    char line[BAM1020_CSV_LINE_SIZE];
    char filename[24];
    char timestampText[20];
    char concText[20];
    char flowText[20];
    char atText[20];
    char bpText[20];
    char statusText[20];
    int written;

    if ((port >= BAM1020_PORT_COUNT) || (sample == NULL))
    {
        return false;
    }

    if (!BAM1020_GetCsvTimestamp(timestampText, sizeof(timestampText)))
    {
        bam1020Diagnostics.formatErrorCount++;
        return false;
    }

    if (!BAM1020_FormatFixed(sample->conc, concText, sizeof(concText)) ||
        !BAM1020_FormatFixed(sample->flow, flowText, sizeof(flowText)) ||
        !BAM1020_FormatFixed(sample->at, atText, sizeof(atText)) ||
        !BAM1020_FormatFixed(sample->bp, bpText, sizeof(bpText)))
    {
        bam1020Diagnostics.formatErrorCount++;
        return false;
    }

    written = snprintf(
        statusText,
        sizeof(statusText),
        "%u",
        (unsigned int)sample->status
    );
    if ((written <= 0) || ((size_t)written >= sizeof(statusText)))
    {
        bam1020Diagnostics.formatErrorCount++;
        return false;
    }

    written = snprintf(
        line,
        sizeof(line),
        "%s,%s,%s,%s,%s,%s\r\n",
        timestampText,
        concText,
        flowText,
        atText,
        bpText,
        statusText
    );

    if ((written <= 0) || ((size_t)written >= sizeof(line)))
    {
        bam1020Diagnostics.formatErrorCount++;
        return false;
    }

    if (!BAM1020_BuildFilename(port, filename, sizeof(filename)))
    {
        bam1020Diagnostics.formatErrorCount++;
        return false;
    }

    if (!DataSecurity_EnqueueCsv(
            filename,
            bam1020ModelInfo[BAM1020_MODEL_STD].csvHeader,
            line))
    {
        bam1020Diagnostics.queueErrorCount++;
        printf("[BAM1020] queue full port=P%u\r\n",
               (unsigned int)(port + 1U));
        return false;
    }

    printf("[BAM1020] queued port=P%u file=%s line=%s",
           (unsigned int)(port + 1U),
           filename,
           line);

    return true;
}

/* =========================================================
 * Procesamiento de respuesta: comando '3' (New Data)
 * Recepcion activa unicamente para este comando.
 * ========================================================= */

static void BAM1020_FormatStatusSummary(uint16_t status, char *summary, size_t maxSize)
{
    static const struct
    {
        uint16_t mask;
        char letter;
    } kStatusBits[] =
    {
        {    8U, 'P' },
        {   16U, 'F' },
        {   32U, 'N' },
        {   64U, 'R' },
        {  128U, 'L' },
        {  256U, 'I' },
        {  512U, 'M' },
        { 1024U, 'U' },
        { 2048U, 'E' }
    };
    uint16_t knownMask = 0U;
    size_t pos = 0U;

    if ((summary == NULL) || (maxSize == 0U))
    {
        return;
    }

    summary[0] = '\0';
    if (status == 0U)
    {
        return;
    }

    for (size_t i = 0U; i < (sizeof(kStatusBits) / sizeof(kStatusBits[0])); i++)
    {
        knownMask |= kStatusBits[i].mask;
        if (((status & kStatusBits[i].mask) != 0U) && ((pos + 1U) < maxSize))
        {
            summary[pos++] = kStatusBits[i].letter;
            summary[pos] = '\0';
        }
    }

    if ((status & (uint16_t)(~knownMask)) != 0U)
    {
        if (pos == 0U)
        {
            (void)snprintf(summary, maxSize, "S:%u", (unsigned int)status);
        }
        else if ((pos + 3U) < maxSize)
        {
            (void)snprintf(&summary[pos], maxSize - pos, " S:%u", (unsigned int)status);
        }
    }
}

static void BAM1020_ProcessNewData(
    uint8_t port,
    const uint8_t *data,
    uint16_t length
)
{
    BAM1020_Sample_t sample;
    uint16_t position;
    uint16_t lineStart;
    uint16_t lineEnd;
    bool anyCsvLine = false;
    bool anyValidRecord = false;
    uint16_t lastValidStatus = 0U;

    if ((port >= BAM1020_PORT_COUNT) ||
        (data == NULL) || (length == 0U) ||
        !bam1020TerminalReady[port])
    {
        return;
    }

    memset(&sample, 0, sizeof(sample));

    bam1020ConsecutiveErrors[port] = 0U;

    position = 0U;

    while (position < length)
    {
        while ((position < length) &&
               ((data[position] == (uint8_t)'\r') ||
                (data[position] == (uint8_t)'\n')))
        {
            position++;
        }

        if (position >= length)
        {
            break;
        }

        lineStart = position;

        while ((position < length) &&
               (data[position] != (uint8_t)'\r') &&
               (data[position] != (uint8_t)'\n'))
        {
            position++;
        }

        lineEnd = position;

        /* Ignorar '*' residuales al inicio de linea o linea prompt '*' */
        while ((lineStart < lineEnd) &&
               ((data[lineStart] == (uint8_t)'*') ||
                (data[lineStart] == (uint8_t)' ') ||
                (data[lineStart] == (uint8_t)'\t')))
        {
            lineStart++;
        }

        if (lineStart >= lineEnd)
        {
            continue;
        }

        if (!BAM1020_IsCsvLine(data, lineStart, lineEnd))
        {
            continue;
        }

        anyCsvLine = true;

        uint16_t tokenStarts[16];
        uint16_t tokenLengths[16];
        uint16_t tokenCount = BAM1020_SplitCsv(
            data, lineStart, lineEnd,
            tokenStarts, tokenLengths, 16
        );

        if (tokenCount < 15)
        {
            continue;
        }

        /* Campos: 0=Time, 1=Conc, 5=Flow, 8=AT, 10=BP, 14=Status */
        float statusValue = 0.0f;
        if (!BAM1020_ParseNumeric(data, tokenStarts[1], tokenLengths[1], &sample.conc) ||
            !BAM1020_ParseNumeric(data, tokenStarts[5], tokenLengths[5], &sample.flow) ||
            !BAM1020_ParseNumeric(data, tokenStarts[8], tokenLengths[8], &sample.at) ||
            !BAM1020_ParseNumeric(data, tokenStarts[10], tokenLengths[10], &sample.bp) ||
            !BAM1020_ParseNumeric(data, tokenStarts[14], tokenLengths[14], &statusValue))
        {
            continue;
        }

        if ((sample.conc < -100.0f) || (sample.conc > 100000.0f) ||
            (sample.flow < 0.0f) || (sample.flow > 100.0f) ||
            (sample.at < -50.0f) || (sample.at > 70.0f) ||
            (sample.bp < 300.0f) || (sample.bp > 1100.0f) ||
            (statusValue < 0.0f) || (statusValue > 65535.0f))
        {
            bam1020Diagnostics.outOfRangeCount++;
            continue;
        }

        sample.status = (uint16_t)statusValue;
        lastValidStatus = sample.status;
        anyValidRecord = true;

        if (BAM1020_QueueCsvRow(port, &sample))
        {
            bam1020Diagnostics.recordsWritten++;
        }
    }

    if (anyValidRecord)
    {
        char summary[16];
        BAM1020_FormatStatusSummary(lastValidStatus, summary, sizeof(summary));
        AlarmManager_ReportCommOk(port);
        AlarmManager_ReportSensorStatus(port, lastValidStatus, lastValidStatus, summary);
    }
    else if (!anyCsvLine)
    {
        if (memchr(data, '*', length) != NULL)
        {
            bam1020Diagnostics.noNewDataCount++;
            AlarmManager_ReportCommOk(port);
        }
        else
        {
            bam1020Diagnostics.invalidResponseCount++;
        }
    }
}

/* =========================================================
 * Procesamiento de handshake de modo terminal (3 CR -> '*')
 * ========================================================= */

static void BAM1020_ProcessHandshake(
    uint8_t port,
    const uint8_t *data,
    uint16_t length
)
{
    if ((port >= BAM1020_PORT_COUNT) || (data == NULL) || (length == 0U))
    {
        return;
    }

    if (memchr(data, '*', length) != NULL)
    {
        bool wasReady = bam1020TerminalReady[port];
        bam1020TerminalReady[port] = true;
        bam1020PortActive[port] = true;
        bam1020PortModel[port] = BAM1020_MODEL_STD;
        bam1020ConsecutiveErrors[port] = 0U;
        AlarmManager_ReportCommOk(port);

        if (!wasReady)
        {
            printf("[BAM1020] terminal ready port=P%u\r\n",
                   (unsigned int)(port + 1U));
        }
    }
    else
    {
        bam1020Diagnostics.invalidResponseCount++;
    }
}

/* =========================================================
 * Tramas TX: handshake (3 CR) y comando '3' + CR (New Data)
 * ========================================================= */

static const uint8_t bam1020_handshake_tx[] =
{
    0x0DU, 0x0DU, 0x0DU
};

static const uint8_t bam1020_new_data_tx[] =
{
    '3', 0x0DU
};

/* =========================================================
 * Descriptores de comandos
 * [0]: Handshake modo terminal (3 CR -> '*') cada 5 s
 * [1]: Consulta '3' + CR (New Data) cada 30 s
 * ========================================================= */

static const SensorCommand_t bam1020_commands[] =
{
    {
        .txData = bam1020_handshake_tx,
        .txLength = (uint16_t)sizeof(bam1020_handshake_tx),
        .periodMs = BAM1020_TERMINAL_HANDSHAKE_PERIOD_MS,
        .timeoutMs = BAM1020_HANDSHAKE_TIMEOUT_MS,
        .maxResponseSize = BAM1020_HANDSHAKE_MAX_RESPONSE_SIZE,
        .ProcessResponse = BAM1020_ProcessHandshake,
        .rxMode = SENSOR_RX_TERMINATOR,
        .responseLength = 0U,
        .terminator = (uint8_t)'*',
        .idleTimeoutMs = 0U
    },
    {
        .txData = bam1020_new_data_tx,
        .txLength = (uint16_t)sizeof(bam1020_new_data_tx),
        .periodMs = BAM1020_COMMAND_PERIOD_MS,
        .timeoutMs = BAM1020_COMMAND_TIMEOUT_MS,
        .maxResponseSize = BAM1020_MAX_RESPONSE_SIZE,
        .ProcessResponse = BAM1020_ProcessNewData,
        .rxMode = SENSOR_RX_TERMINATOR,
        .responseLength = 0U,
        .terminator = (uint8_t)'*',
        .idleTimeoutMs = 0U
    }
};

static bool BAM1020_IsCommandEnabled(
    uint8_t port,
    uint16_t commandIndex
)
{
    if (port >= BAM1020_PORT_COUNT)
    {
        return false;
    }

    if (commandIndex == 0U)
    {
        return !bam1020TerminalReady[port];
    }

    if (commandIndex == 1U)
    {
        return bam1020TerminalReady[port];
    }

    return false;
}

static void BAM1020_OnCommandError(
    uint8_t port,
    uint16_t commandIndex,
    uint8_t errorType
)
{
    if (port >= BAM1020_PORT_COUNT)
    {
        return;
    }

    printf("[BAM1020] cmd error port=P%u cmd=%u type=%u\r\n",
           (unsigned int)(port + 1U),
           (unsigned int)commandIndex,
           (unsigned int)errorType);

    if (commandIndex == 1U)
    {
        if (bam1020ConsecutiveErrors[port] < UINT8_MAX)
        {
            bam1020ConsecutiveErrors[port]++;
        }

        if (bam1020ConsecutiveErrors[port] >= BAM1020_MAX_CONSECUTIVE_ERRORS)
        {
            bam1020TerminalReady[port] = false;
            bam1020ConsecutiveErrors[port] = 0U;
            printf("[BAM1020] re-handshake scheduled port=P%u\r\n",
                   (unsigned int)(port + 1U));
        }
    }
    else
    {
        bam1020ConsecutiveErrors[port] = 0U;
    }
}

/* =========================================================
 * Descriptor del driver
 * ========================================================= */

const SensorDriver_t BAM1020_Driver =
{
    .family = "BAM1020",
    .model = "STD",
    .baudRate = BAM1020_DEFAULT_BAUDRATE,
    .wordLength = UART_WORDLENGTH_8B,
    .stopBits = UART_STOPBITS_1,
    .parity = UART_PARITY_NONE,
    .commands = bam1020_commands,
    .commandCount = (uint16_t)(
        sizeof(bam1020_commands) / sizeof(bam1020_commands[0])
    ),
    .Init = BAM1020Driver_Init,
    .Tick = BAM1020Driver_Tick,
    .ForceFlush = BAM1020Driver_ForceFlush,
    .IsCommandEnabled = BAM1020_IsCommandEnabled,
    .OnCommandError = BAM1020_OnCommandError
};

/* =========================================================
 * Inicializacion publica
 * ========================================================= */

void BAM1020Driver_Init(void)
{
    memset(bam1020Samples, 0, sizeof(bam1020Samples));
    memset(bam1020TerminalReady, 0, sizeof(bam1020TerminalReady));
    memset(bam1020PortActive, 0, sizeof(bam1020PortActive));
    memset(bam1020PortModel, 0, sizeof(bam1020PortModel));
    memset(bam1020ConsecutiveErrors, 0, sizeof(bam1020ConsecutiveErrors));
    memset(&bam1020Diagnostics, 0, sizeof(bam1020Diagnostics));
    printf("[BAM1020] init\r\n");
}

/* =========================================================
 * Reinicio no bloqueante de estado de modo terminal
 * El handshake real (3 CR -> '*') se ejecuta por PortManager
 * mediante bam1020_commands[0].
 * ========================================================= */

void BAM1020Driver_EnterTerminal(void)
{
    memset(bam1020TerminalReady, 0, sizeof(bam1020TerminalReady));
    memset(bam1020PortActive, 0, sizeof(bam1020PortActive));
    memset(bam1020ConsecutiveErrors, 0, sizeof(bam1020ConsecutiveErrors));
    for (uint8_t i = 0U; i < BAM1020_PORT_COUNT; i++)
    {
        bam1020PortModel[i] = BAM1020_MODEL_STD;
    }
}

void BAM1020Driver_ForceFlush(void)
{
    /* El BAM1020 ya envia datos agregados (top-of-hour). No hay ventana de promediado. */
    printf("[BAM1020] flush written=%lu queue_err=%lu range_err=%lu fmt_err=%lu\r\n",
           (unsigned long)bam1020Diagnostics.recordsWritten,
           (unsigned long)bam1020Diagnostics.queueErrorCount,
           (unsigned long)bam1020Diagnostics.outOfRangeCount,
           (unsigned long)bam1020Diagnostics.formatErrorCount);
}

void BAM1020Driver_Tick(void)
{
    /* Servicio ligero: el handshake y la consulta periodica corren via PortManager. */
}

/* =========================================================
 * Diagnostico publico
 * ========================================================= */

const BAM1020Driver_Diagnostics_t *BAM1020Driver_GetDiagnostics(void)
{
    return &bam1020Diagnostics;
}
