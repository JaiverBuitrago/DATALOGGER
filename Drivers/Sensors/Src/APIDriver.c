#include "APIDriver.h"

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

/* =========================================================
 * Configuracion general
 * ========================================================= */

#define API_COMMAND_PERIOD_MS              5000U
#define API_WARNING_PERIOD_MS             30000U
#define API_COMMAND_TIMEOUT_MS              800U

/*
 * El analizador puede intercalar una linea de warning (W ...) antes de la
 * respuesta T. Con IDLE se captura la rafaga completa y el parser busca la
 * linea que contiene el gas, por eso el buffer cubre dos lineas.
 */
#define API_MAX_RESPONSE_SIZE                192U

/* Periodo de promediado en RAM antes de escribir a Storage (60 s). */
#define API_AVERAGING_PERIOD_MS            60000U

/* Cantidad esperada de ciclos completos dentro de una ventana de promediado. */
#define API_EXPECTED_SAMPLES_PER_WINDOW \
    ((API_AVERAGING_PERIOD_MS >= API_COMMAND_PERIOD_MS) ? \
     (API_AVERAGING_PERIOD_MS / API_COMMAND_PERIOD_MS) : 1U)

/*
 * Un fichero por puerto y modelo (p. ej. P1_API400A.csv). El driver solo
 * formatea la fila y la entrega a DataSecurity_EnqueueCsv(), que centraliza
 * la cola RAM, el batching, la SD, los reintentos y las cabeceras.
 */
#define API_PORT_COUNT                       TOTAL_PORTS
#define API_CSV_LINE_SIZE                    96U

/*
 * Las mediciones de un analizador multigas deben pertenecer
 * al mismo ciclo de adquisicion.
 */
#define API_COLLECTION_WINDOW_MS            API_COMMAND_PERIOD_MS

/* Configuracion UART de los analizadores API: 19200 8N1. */
#define API_DEFAULT_BAUDRATE               19200U

/* Tokens maximos por linea de respuesta. */
#define API_MAX_TOKENS                         8U


/* =========================================================
 * Identificacion interna de modelos
 * ========================================================= */

typedef enum
{
    API_MODEL_400A = 0,
    API_MODEL_400E,
    API_MODEL_100A,
    API_MODEL_201A,
    API_MODEL_300EU,
    API_MODEL_300E,
    API_MODEL_200E,
    API_MODEL_200EU,
    API_MODEL_101A,
    API_MODEL_COUNT
} ApiModelId_t;


typedef struct
{
    const char *tag;             /* Nombre corto: API400A -> P1_API400A.csv */
    const char *csvHeader;
    const char *gasNames[3];     /* Canal 0..2; NULL si no se usa */
    const char *responseAlias;   /* Nombre alternativo admitido (p. ej. H2S/TRS) */
    uint16_t    deviceId;        /* ID que se envia en "T <id> <gas>" */
    uint8_t     gasCount;
    uint8_t     completeMask;
    float       minValue;        /* Rango fisico en ppb */
    float       maxValue;
} ApiModelInfo_t;


/* Tabla de informacion de modelo: 400A, 400E, 100A, 201A, 300EU, 300E, 200E, 200EU, 101A */
static const ApiModelInfo_t apiModelInfo[API_MODEL_COUNT] =
{
    [API_MODEL_400A] =
    {
        .tag = "API400A",
        .csvHeader = "timestamp,O3,unit,valid_pct\r\n",
        .gasNames = { "O3", NULL, NULL },
        .responseAlias = NULL,
        .deviceId = 400U,
        .gasCount = 1U,
        .completeMask = 0x01U,
        .minValue = -5.0f,
        .maxValue = 1000.0f
    },

    [API_MODEL_400E] =
    {
        .tag = "API400E",
        .csvHeader = "timestamp,O3,unit,valid_pct\r\n",
        .gasNames = { "O3", NULL, NULL },
        .responseAlias = NULL,
        .deviceId = 400U,
        .gasCount = 1U,
        .completeMask = 0x01U,
        .minValue = -5.0f,
        .maxValue = 1000.0f
    },

    [API_MODEL_100A] =
    {
        .tag = "API100A",
        .csvHeader = "timestamp,SO2,unit,valid_pct\r\n",
        .gasNames = { "SO2", NULL, NULL },
        .responseAlias = NULL,
        .deviceId = 100U,
        .gasCount = 1U,
        .completeMask = 0x01U,
        .minValue = -10.0f,
        .maxValue = 10000.0f
    },

    [API_MODEL_201A] =
    {
        .tag = "API201A",
        .csvHeader = "timestamp,NH3,unit,valid_pct\r\n",
        .gasNames = { "NH3", NULL, NULL },
        .responseAlias = NULL,
        .deviceId = 201U,
        .gasCount = 1U,
        .completeMask = 0x01U,
        .minValue = -10.0f,
        .maxValue = 10000.0f
    },

    [API_MODEL_300EU] =
    {
        .tag = "API300EU",
        .csvHeader = "timestamp,CO,unit,valid_pct\r\n",
        .gasNames = { "CO", NULL, NULL },
        .responseAlias = NULL,
        .deviceId = 300U,
        .gasCount = 1U,
        .completeMask = 0x01U,
        .minValue = -500.0f,
        .maxValue = 100000.0f
    },

    [API_MODEL_300E] =
    {
        .tag = "API300E",
        .csvHeader = "timestamp,CO,unit,valid_pct\r\n",
        .gasNames = { "CO", NULL, NULL },
        .responseAlias = NULL,
        .deviceId = 300U,
        .gasCount = 1U,
        .completeMask = 0x01U,
        .minValue = -500.0f,
        .maxValue = 100000.0f
    },

    [API_MODEL_200E] =
    {
        .tag = "API200E",
        .csvHeader = "timestamp,NO2,unit,valid_pct\r\n",
        .gasNames = { "NO2", NULL, NULL },
        .responseAlias = NULL,
        .deviceId = 200U,
        .gasCount = 1U,
        .completeMask = 0x01U,
        .minValue = -10.0f,
        .maxValue = 10000.0f
    },

    [API_MODEL_200EU] =
    {
        .tag = "API200EU",
        .csvHeader = "timestamp,NO2,unit,valid_pct\r\n",
        .gasNames = { "NO2", NULL, NULL },
        .responseAlias = NULL,
        .deviceId = 200U,
        .gasCount = 1U,
        .completeMask = 0x01U,
        .minValue = -10.0f,
        .maxValue = 10000.0f
    },

    /* El T101 puede reportar el test como H2S o H2S/TRS segun firmware. */
    [API_MODEL_101A] =
    {
        .tag = "API101A",
        .csvHeader = "timestamp,H2S,unit,valid_pct\r\n",
        .gasNames = { "H2S", NULL, NULL },
        .responseAlias = "H2S/TRS",
        .deviceId = 101U,
        .gasCount = 1U,
        .completeMask = 0x01U,
        .minValue = -10.0f,
        .maxValue = 10000.0f
    }
};


/* =========================================================
 * Estado de adquisicion multigas (ciclo instantaneo)
 * ========================================================= */

typedef struct
{
    float values[3];
    uint8_t validMask;
    uint32_t firstMeasurementTick;
} ApiMeasurementSet_t;

static ApiMeasurementSet_t apiMeasurementSets[API_PORT_COUNT];


/* =========================================================
 * Acumuladores en RAM para promediado temporal (uno por puerto)
 * ========================================================= */

typedef struct
{
    double   sum[3];
    uint32_t validSampleCount;
    uint32_t windowStartTick;
} ApiAccumulator_t;

static ApiAccumulator_t apiAccumulators[API_PORT_COUNT];

static ApiModelId_t apiPortModel[API_PORT_COUNT];
static bool apiPortActive[API_PORT_COUNT];

#define API_TX_BUFFER_SIZE          24U
#define API_WARNING_MISS_THRESHOLD   2U

static bool     apiPortCustomIdSet[API_PORT_COUNT];
static uint16_t apiPortDeviceId[API_PORT_COUNT];
static uint8_t  apiPortTxBuffer[API_PORT_COUNT][API_TX_BUFFER_SIZE];
static uint8_t  apiPortWarningMissCount[API_PORT_COUNT];


/* =========================================================
 * Diagnostico del driver
 * ========================================================= */

static APIDriver_Diagnostics_t apiDiagnostics;


/* =========================================================
 * Prototipos internos
 * ========================================================= */

static bool Api_ParseConcentration(
    const uint8_t *data,
    uint16_t length,
    const char *expectedGas,
    const char *expectedAlias,
    uint16_t expectedId,
    float *concentration,
    bool *valueUnknown
);

static bool Api_IsSampleValid(
    ApiModelId_t model,
    uint8_t gasIndex,
    float value
);

static void Api_AccumulateValidSet(
    uint8_t port,
    ApiModelId_t model,
    const float *values,
    uint32_t currentTick
);

static void Api_FlushAverages(uint32_t currentTick, bool force);

static void Api_ExpireIncompleteSets(uint32_t currentTick);

static void Api_ProcessMeasurement(
    uint8_t port,
    ApiModelId_t model,
    uint8_t gasIndex,
    const uint8_t *data,
    uint16_t length
);

static bool Api_QueueCsvRow(
    uint8_t port,
    ApiModelId_t model,
    const float *values,
    float validRatio
);

static bool Api_BuildFilename(
    uint8_t port,
    ApiModelId_t model,
    char *destination,
    size_t destinationSize
);

static bool Api_FormatConcentration(
    float value,
    char *destination,
    size_t destinationSize
);

static bool Api_FormatRatio(
    float ratio,
    char *destination,
    size_t destinationSize
);

static bool Api_GetCsvTimestamp(
    char *destination,
    size_t destinationSize


);

/* =========================================================
 * Utilidades del parser
 * ========================================================= */

typedef struct
{
    uint16_t start;
    uint16_t length;
} ApiToken_t;


/* ---------- Utilidades de tokenizacion ---------- */

static bool Api_IsWhitespace(uint8_t character)
{
    return ((character == (uint8_t)' ') ||
            (character == (uint8_t)'\t'));
}


static bool Api_TokenEquals(
    const uint8_t *data,
    uint16_t tokenStart,
    uint16_t tokenLength,
    const char *expected
)
{
    uint16_t i = 0U;

    if ((data == NULL) || (expected == NULL))
    {
        return false;
    }

    while ((i < tokenLength) && (expected[i] != '\0'))
    {
        uint8_t received = data[tokenStart + i];
        uint8_t reference = (uint8_t)expected[i];

        if ((received >= (uint8_t)'A') && (received <= (uint8_t)'Z'))
        {
            received = (uint8_t)(received + ('a' - 'A'));
        }

        if ((reference >= (uint8_t)'A') && (reference <= (uint8_t)'Z'))
        {
            reference = (uint8_t)(reference + ('a' - 'A'));
        }

        if (received != reference)
        {
            return false;
        }

        i++;
    }

    return ((i == tokenLength) && (expected[i] == '\0'));
}


static uint8_t Api_Tokenize(
    const uint8_t *data,
    uint16_t lineStart,
    uint16_t lineEnd,
    ApiToken_t *tokens,
    uint8_t maxTokens
)
{
    uint8_t count = 0U;
    uint16_t position = lineStart;

    while ((position < lineEnd) && (count < maxTokens))
    {
        while ((position < lineEnd) && Api_IsWhitespace(data[position]))
        {
            position++;
        }

        if (position >= lineEnd)
        {
            break;
        }

        tokens[count].start = position;

        while ((position < lineEnd) && !Api_IsWhitespace(data[position]))
        {
            position++;
        }

        tokens[count].length = (uint16_t)(position - tokens[count].start);

        count++;
    }

    return count;
}


static bool Api_TokenSplitAssignment(
    const uint8_t *data,
    const ApiToken_t *token,
    uint16_t *nameLength,
    uint16_t *valueStart,
    uint16_t *valueLength
)
{
    if ((data == NULL) ||
        (token == NULL) ||
        (nameLength == NULL) ||
        (valueStart == NULL) ||
        (valueLength == NULL))
    {
        return false;
    }

    for (uint16_t i = 0U; i < token->length; i++)
    {
        if (data[token->start + i] == (uint8_t)'=')
        {
            *nameLength = i;
            *valueStart = (uint16_t)(token->start + i + 1U);
            *valueLength = (uint16_t)(token->length - i - 1U);
            return true;
        }
    }

    return false;
}


static bool Api_TokenToUnsigned(
    const uint8_t *data,
    const ApiToken_t *token,
    uint16_t *value
)
{
    uint32_t result = 0U;

    if ((data == NULL) ||
        (token == NULL) ||
        (value == NULL) ||
        (token->length == 0U) ||
        (token->length > 5U))
    {
        return false;
    }

    for (uint16_t i = 0U; i < token->length; i++)
    {
        uint8_t digit = data[token->start + i];

        if ((digit < (uint8_t)'0') || (digit > (uint8_t)'9'))
        {
            return false;
        }

        result = (result * 10U) + (uint32_t)(digit - (uint8_t)'0');
    }

    if (result > (uint32_t)UINT16_MAX)
    {
        return false;
    }

    *value = (uint16_t)result;

    return true;
}


static bool Api_IsNumericToken(
    const uint8_t *data,
    uint16_t start,
    uint16_t length
)
{
    uint16_t i = 0U;
    bool hasDigits = false;
    bool hasExponentDigits = false;

    if ((data == NULL) || (length == 0U))
    {
        return false;
    }

    if ((data[start] == (uint8_t)'+') ||
        (data[start] == (uint8_t)'-'))
    {
        i++;
    }

    while ((i < length) &&
           (data[start + i] >= (uint8_t)'0') &&
           (data[start + i] <= (uint8_t)'9'))
    {
        hasDigits = true;
        i++;
    }

    if ((i < length) && (data[start + i] == (uint8_t)'.'))
    {
        i++;

        while ((i < length) &&
               (data[start + i] >= (uint8_t)'0') &&
               (data[start + i] <= (uint8_t)'9'))
        {
            hasDigits = true;
            i++;
        }
    }

    if (!hasDigits)
    {
        return false;
    }

    if ((i < length) &&
        ((data[start + i] == (uint8_t)'e') ||
         (data[start + i] == (uint8_t)'E')))
    {
        i++;

        if ((i < length) &&
            ((data[start + i] == (uint8_t)'+') ||
             (data[start + i] == (uint8_t)'-')))
        {
            i++;
        }

        while ((i < length) &&
               (data[start + i] >= (uint8_t)'0') &&
               (data[start + i] <= (uint8_t)'9'))
        {
            hasExponentDigits = true;
            i++;
        }

        if (!hasExponentDigits)
        {
            return false;
        }
    }

    return (i == length);
}


static bool Api_ParseNumericToken(
    const uint8_t *data,
    uint16_t start,
    uint16_t length,
    float *value
)
{
    char numericText[24];
    char *endPointer;
    float parsedValue;

    if ((data == NULL) ||
        (value == NULL) ||
        (length == 0U) ||
        (length >= sizeof(numericText)))
    {
        return false;
    }

    if (!Api_IsNumericToken(data, start, length))
    {
        return false;
    }

    for (uint16_t i = 0U; i < length; i++)
    {
        numericText[i] = (char)data[start + i];
    }

    numericText[length] = '\0';

    parsedValue = strtof(numericText, &endPointer);

    if ((endPointer == numericText) || (*endPointer != '\0'))
    {
        return false;
    }

    if ((parsedValue != parsedValue) ||
        (parsedValue > FLT_MAX) ||
        (parsedValue < -FLT_MAX))
    {
        return false;
    }

    *value = parsedValue;

    return true;
}


/* =========================================================
 * Parser de respuestas API
 *
 * Formato esperado (una o varias lineas):
 *   T  DDD:HH:MM  IIIII  GAS=valor unidad\r\n
 *
 * Se ignoran lineas W (warnings) y cualquier respuesta cuyo ID no
 * coincida con el descriptor. XXXX se considera respuesta valida
 * pero medida no disponible.
 * ========================================================= */

static bool Api_ParseConcentration(
    const uint8_t *data,
    uint16_t length,
    const char *expectedGas,
    const char *expectedAlias,
    uint16_t expectedId,
    float *concentration,
    bool *valueUnknown
)
{
    uint16_t position = 0U;

    if ((data == NULL) ||
        (length == 0U) ||
        (expectedGas == NULL) ||
        (concentration == NULL) ||
        (valueUnknown == NULL))
    {
        return false;
    }

    *valueUnknown = false;

    while (position < length)
    {
        uint16_t lineStart;
        uint16_t lineEnd;

        ApiToken_t tokens[API_MAX_TOKENS];
        uint8_t tokenCount;
        uint8_t assignmentIndex = 0xFFU;

        uint16_t nameLength = 0U;
        uint16_t valueStart = 0U;
        uint16_t valueLength = 0U;

        /* Saltar separadores de linea CR y LF. */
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

        tokenCount = Api_Tokenize(
            data,
            lineStart,
            lineEnd,
            tokens,
            (uint8_t)API_MAX_TOKENS
        );

        if (tokenCount < 2U)
        {
            continue;
        }

        /* Solo lineas de test (T ...); W y D se ignoran. */
        if (!Api_TokenEquals(
                data,
                tokens[0].start,
                tokens[0].length,
                "t"))
        {
            continue;
        }

        for (uint8_t i = 1U; i < tokenCount; i++)
        {
            if (Api_TokenSplitAssignment(
                    data,
                    &tokens[i],
                    &nameLength,
                    &valueStart,
                    &valueLength))
            {
                assignmentIndex = i;
                break;
            }
        }

        if (assignmentIndex == 0xFFU)
        {
            continue;
        }

        /* Verificar nombre del gas (o alias admitido). */
        if (!Api_TokenEquals(
                data,
                tokens[assignmentIndex].start,
                nameLength,
                expectedGas))
        {
            if ((expectedAlias == NULL) ||
                !Api_TokenEquals(
                    data,
                    tokens[assignmentIndex].start,
                    nameLength,
                    expectedAlias))
            {
                continue;
            }
        }

        /*
         * En la trama estandar el ID ocupa el tercer token y es
         * puramente numerico. Si no lo es (trama sin hora o sin ID),
         * no se aplica la comprobacion.
         */
        if (assignmentIndex >= 3U)
        {
            uint16_t receivedId = 0U;

            if (Api_TokenToUnsigned(data, &tokens[2], &receivedId) &&
                (receivedId != expectedId))
            {
                continue;
            }
        }

        if (valueLength == 0U)
        {
            continue;
        }

        /* XXXX: medida no disponible, no es un error de trama. */
        if (Api_TokenEquals(data, valueStart, valueLength, "xxxx"))
        {
            *valueUnknown = true;
            return true;
        }

        /* La unidad debe seguir al valor. */
        if ((uint8_t)(assignmentIndex + 1U) >= tokenCount)
        {
            continue;
        }

        bool isPpb = Api_TokenEquals(
            data,
            tokens[assignmentIndex + 1U].start,
            tokens[assignmentIndex + 1U].length,
            "ppb"
        );
        bool isPpm = !isPpb && Api_TokenEquals(
            data,
            tokens[assignmentIndex + 1U].start,
            tokens[assignmentIndex + 1U].length,
            "ppm"
        );

        if (!isPpb && !isPpm)
        {
            continue;
        }

        if (Api_ParseNumericToken(
                data,
                valueStart,
                valueLength,
                concentration))
        {
            if (isPpm)
            {
                if ((*concentration > (FLT_MAX / 1000.0f)) ||
                    (*concentration < (-FLT_MAX / 1000.0f)))
                {
                    return false;
                }

                *concentration *= 1000.0f;
            }

            return true;
        }
    }

    return false;
}


/* =========================================================
 * Validacion extensible y acumulacion en RAM
 * ========================================================= */

static bool Api_IsSampleValid(
    ApiModelId_t model,
    uint8_t gasIndex,
    float value
)
{
    (void)gasIndex; /* Disponible para reglas por canal especifico */

    if ((uint32_t)model >= (uint32_t)API_MODEL_COUNT)
    {
        return false;
    }

    if ((value != value) || (value > FLT_MAX) || (value < -FLT_MAX))
    {
        return false;
    }

    if ((value < apiModelInfo[model].minValue) ||
        (value > apiModelInfo[model].maxValue))
    {
        return false;
    }

    return true;
}


static void Api_AccumulateValidSet(
    uint8_t port,
    ApiModelId_t model,
    const float *values,
    uint32_t currentTick
)
{
    ApiAccumulator_t *acc;
    uint8_t gasCount;

    if ((port >= API_PORT_COUNT) ||
        ((uint32_t)model >= (uint32_t)API_MODEL_COUNT) ||
        (values == NULL))
    {
        return;
    }

    acc = &apiAccumulators[port];
    gasCount = apiModelInfo[model].gasCount;

    /* Todos los canales del conjunto deben ser validos antes de acumular. */
    for (uint8_t i = 0U; i < gasCount; i++)
    {
        if (!Api_IsSampleValid(model, i, values[i]))
        {
            apiDiagnostics.outOfRangeCount++;
            return;
        }
    }

    if (acc->validSampleCount == 0U)
    {
        acc->windowStartTick = currentTick;
    }

    for (uint8_t i = 0U; i < gasCount; i++)
    {
        acc->sum[i] += (double)values[i];
    }

    acc->validSampleCount++;
}


static void Api_FlushAverages(uint32_t currentTick, bool force)
{
    for (uint8_t i = 0U; i < (uint8_t)API_PORT_COUNT; i++)
    {
        ApiModelId_t model = apiPortModel[i];
        ApiAccumulator_t *acc = &apiAccumulators[i];
        uint8_t gasCount;

        if (!apiPortActive[i] ||
            ((uint32_t)model >= (uint32_t)API_MODEL_COUNT))
        {
            continue;
        }

        gasCount = apiModelInfo[model].gasCount;

        uint32_t primask = __get_PRIMASK();
        __disable_irq();

        uint32_t countSnapshot = acc->validSampleCount;
        uint32_t startTickSnapshot = acc->windowStartTick;

        if ((countSnapshot == 0U) ||
            (!force && ((uint32_t)(currentTick - startTickSnapshot) <
                        API_AVERAGING_PERIOD_MS)))
        {
            if (primask == 0U)
            {
                __enable_irq();
            }
            continue;
        }

        double sumSnapshot[3] = { acc->sum[0], acc->sum[1], acc->sum[2] };

        /* Reiniciar el acumulador antes de encolar para evitar duplicados o reentrancia */
        for (uint8_t g = 0U; g < 3U; g++)
        {
            acc->sum[g] = 0.0;
        }
        acc->validSampleCount = 0U;
        acc->windowStartTick = 0U;

        if (primask == 0U)
        {
            __enable_irq();
        }

        float averages[3] = {0.0f, 0.0f, 0.0f};
        double sampleCount = (double)countSnapshot;
        double expectedSamples;
        float validRatio;

        for (uint8_t g = 0U; g < gasCount; g++)
        {
            averages[g] = (float)(sumSnapshot[g] / sampleCount);
        }

        if (force)
        {
            uint32_t elapsedMs = (uint32_t)(currentTick - startTickSnapshot);
            uint32_t expectedPartial = (elapsedMs / API_COMMAND_PERIOD_MS) + 1U;

            if (expectedPartial < countSnapshot)
            {
                expectedPartial = countSnapshot;
            }
            else if (expectedPartial > API_EXPECTED_SAMPLES_PER_WINDOW)
            {
                expectedPartial = API_EXPECTED_SAMPLES_PER_WINDOW;
            }

            expectedSamples = (double)expectedPartial;
        }
        else
        {
            expectedSamples = (double)API_EXPECTED_SAMPLES_PER_WINDOW;
        }

        validRatio = (float)(sampleCount / expectedSamples);

        if (validRatio > 1.0f)
        {
            validRatio = 1.0f;
        }

        /* El acumulador ya se reinicio en la seccion critica previa. */
        (void)Api_QueueCsvRow(i, model, averages, validRatio);
    }
}


/* =========================================================
 * Fecha y hora CSV obtenidas desde Storage (DS3231 + SysTick)
 * ========================================================= */

static bool Api_GetCsvTimestamp(
    char *destination,
    size_t destinationSize
)
{
    return Storage_GetCsvTimestamp(destination, destinationSize);
}


/* =========================================================
 * Formato de concentracion y proporcion CSV (sin float printf)
 * ========================================================= */

static bool Api_FormatConcentration(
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

    if ((destination == NULL) || (destinationSize == 0U))
    {
        return false;
    }

    scaledValue = (double)value * 1000.0;

    if ((value != value) ||
        (scaledValue > ((double)INT32_MAX - 1.0)) ||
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


static bool Api_FormatRatio(
    float ratio,
    char *destination,
    size_t destinationSize
)
{
    if (ratio < 0.0f)
    {
        ratio = 0.0f;
    }
    else if (ratio > 1.0f)
    {
        ratio = 1.0f;
    }

    return Api_FormatConcentration(ratio, destination, destinationSize);
}


/* =========================================================
 * Formatear y encolar una fila CSV (la escribe DataSecurity)
 * ========================================================= */

static bool Api_QueueCsvRow(
    uint8_t port,
    ApiModelId_t model,
    const float *values,
    float validRatio
)
{
    char line[API_CSV_LINE_SIZE];
    char filename[24];
    char timestampText[20];
    char formattedValues[3][20];
    char formattedRatio[12];

    int written;

    if ((port >= API_PORT_COUNT) ||
        ((uint32_t)model >= (uint32_t)API_MODEL_COUNT) ||
        (values == NULL))
    {
        return false;
    }

    if (!Api_GetCsvTimestamp(timestampText, sizeof(timestampText)))
    {
        apiDiagnostics.formatErrorCount++;
        return false;
    }

    for (uint8_t i = 0U; i < apiModelInfo[model].gasCount; i++)
    {
        if (!Api_FormatConcentration(
                values[i],
                formattedValues[i],
                sizeof(formattedValues[i])))
        {
            apiDiagnostics.formatErrorCount++;
            return false;
        }
    }

    if (!Api_FormatRatio(
            validRatio,
            formattedRatio,
            sizeof(formattedRatio)))
    {
        apiDiagnostics.formatErrorCount++;
        return false;
    }

    switch (apiModelInfo[model].gasCount)
    {
        case 1U:
            written = snprintf(
                line,
                sizeof(line),
                "%s,%s,ppb,%s\r\n",
                timestampText,
                formattedValues[0],
                formattedRatio
            );
            break;

        case 2U:
            written = snprintf(
                line,
                sizeof(line),
                "%s,%s,%s,ppb,%s\r\n",
                timestampText,
                formattedValues[0],
                formattedValues[1],
                formattedRatio
            );
            break;

        default:
            written = snprintf(
                line,
                sizeof(line),
                "%s,%s,%s,%s,ppb,%s\r\n",
                timestampText,
                formattedValues[0],
                formattedValues[1],
                formattedValues[2],
                formattedRatio
            );
            break;
    }

    if ((written <= 0) || ((size_t)written >= sizeof(line)))
    {
        apiDiagnostics.formatErrorCount++;
        return false;
    }

    if (!Api_BuildFilename(port, model, filename, sizeof(filename)))
    {
        apiDiagnostics.formatErrorCount++;
        return false;
    }

    /* Una sola capa de almacenamiento: cola RAM + SD en DataSecurity. */
    if (!DataSecurity_EnqueueCsv(filename, apiModelInfo[model].csvHeader, line))
    {
        apiDiagnostics.queueOverflowCount++;
        return false;
    }

    printf("[API] queued port=P%u model=%s file=%s line=%s",
           (unsigned int)(port + 1U),
           apiModelInfo[model].tag,
           filename,
           line);

    return true;
}


/* =========================================================
 * Procesamiento de una medicion individual
 * ========================================================= */

static void Api_ProcessMeasurement(
    uint8_t port,
    ApiModelId_t model,
    uint8_t gasIndex,
    const uint8_t *data,
    uint16_t length
)
{
    float concentration = 0.0f;
    bool valueUnknown = false;
    uint32_t currentTick;

    ApiMeasurementSet_t *set;
    const ApiModelInfo_t *info;

    if ((port >= API_PORT_COUNT) ||
        ((uint32_t)model >= (uint32_t)API_MODEL_COUNT))
    {
        return;
    }

    /*
     * El modelo queda fijado por el primer dato recibido en el puerto.
     * Si cambiara (no ocurre con un driver fijo por puerto), se reinicia
     * el estado para no mezclar acumuladores ni conjuntos multigas.
     */
    if (!apiPortActive[port] || (apiPortModel[port] != model))
    {
        memset(&apiMeasurementSets[port], 0,
               sizeof(apiMeasurementSets[port]));
        memset(&apiAccumulators[port], 0,
               sizeof(apiAccumulators[port]));
        apiPortModel[port] = model;
        apiPortActive[port] = true;
    }

    info = &apiModelInfo[model];

    if (gasIndex >= info->gasCount)
    {
        return;
    }

    uint16_t expectedDeviceId = apiPortCustomIdSet[port]
        ? apiPortDeviceId[port]
        : info->deviceId;

    if (!Api_ParseConcentration(
            data,
            length,
            info->gasNames[gasIndex],
            info->responseAlias,
            expectedDeviceId,
            &concentration,
            &valueUnknown))
    {
        apiDiagnostics.parseErrorCount++;
        printf("[API] parse err port=P%u model=%s gas=%s len=%u\r\n",
               (unsigned int)(port + 1U),
               info->tag,
               info->gasNames[gasIndex],
               (unsigned int)length);
        return;
    }

    apiDiagnostics.responseCount++;
    AlarmManager_ReportCommOk(port);

    if (valueUnknown)
    {
        /* XXXX: el analizador esta iniciando/calentando, no hay medida aun.
         * No es un error de trama ni un valor fuera de rango. */
        apiDiagnostics.warmupCount++;
        printf("[API] warmup port=P%u model=%s gas=%s val=XXXX (dispositivo iniciando)\r\n",
               (unsigned int)(port + 1U),
               info->tag,
               info->gasNames[gasIndex]);
        return;
    }

    {
        char valText[20];

        if (Api_FormatConcentration(concentration, valText, sizeof(valText)))
        {
            printf("[API] sample port=P%u model=%s gas=%s val=%s\r\n",
                   (unsigned int)(port + 1U),
                   info->tag,
                   info->gasNames[gasIndex],
                   valText);
        }
    }

    currentTick = HAL_GetTick();

    /* Equipos de un solo gas: validar y acumular directamente */
    if (info->gasCount == 1U)
    {
        float singleValue[3] = {0.0f, 0.0f, 0.0f};

        singleValue[0] = concentration;

        Api_AccumulateValidSet(
            port,
            model,
            singleValue,
            currentTick
        );

        return;
    }

    /* Equipos multigas (reservado para futuras ampliaciones) */
    set = &apiMeasurementSets[port];

    if ((set->validMask != 0U) &&
        ((uint32_t)(currentTick - set->firstMeasurementTick) >=
         API_COLLECTION_WINDOW_MS))
    {
        set->validMask = 0U;
        set->firstMeasurementTick = 0U;
    }

    if (set->validMask == 0U)
    {
        set->firstMeasurementTick = currentTick;
    }

    set->values[gasIndex] = concentration;
    set->validMask |= (uint8_t)(1U << gasIndex);

    if (set->validMask == info->completeMask)
    {
        Api_AccumulateValidSet(
            port,
            model,
            set->values,
            currentTick
        );

        set->validMask = 0U;
        set->firstMeasurementTick = 0U;
    }
}


/* =========================================================
 * Callbacks especificos por modelo y comando
 * ========================================================= */

static void API400A_ProcessO3(
    uint8_t port,
    const uint8_t *data,
    uint16_t length
)
{
    Api_ProcessMeasurement(port, API_MODEL_400A, 0U, data, length);
}

static void API400E_ProcessO3(
    uint8_t port,
    const uint8_t *data,
    uint16_t length
)
{
    Api_ProcessMeasurement(port, API_MODEL_400E, 0U, data, length);
}

static void API100A_ProcessSO2(
    uint8_t port,
    const uint8_t *data,
    uint16_t length
)
{
    Api_ProcessMeasurement(port, API_MODEL_100A, 0U, data, length);
}

static void API201A_ProcessNH3(
    uint8_t port,
    const uint8_t *data,
    uint16_t length
)
{
    Api_ProcessMeasurement(port, API_MODEL_201A, 0U, data, length);
}

static void API300EU_ProcessCO(
    uint8_t port,
    const uint8_t *data,
    uint16_t length
)
{
    Api_ProcessMeasurement(port, API_MODEL_300EU, 0U, data, length);
}

static void API300E_ProcessCO(
    uint8_t port,
    const uint8_t *data,
    uint16_t length
)
{
    Api_ProcessMeasurement(port, API_MODEL_300E, 0U, data, length);
}

static void API200E_ProcessNO2(
    uint8_t port,
    const uint8_t *data,
    uint16_t length
)
{
    Api_ProcessMeasurement(port, API_MODEL_200E, 0U, data, length);
}

static void API200EU_ProcessNO2(
    uint8_t port,
    const uint8_t *data,
    uint16_t length
)
{
    Api_ProcessMeasurement(port, API_MODEL_200EU, 0U, data, length);
}

static void API101A_ProcessH2S(
    uint8_t port,
    const uint8_t *data,
    uint16_t length
)
{
    Api_ProcessMeasurement(port, API_MODEL_101A, 0U, data, length);
}

static char Api_ToUpperAscii(char c)
{
    if ((c >= 'a') && (c <= 'z'))
    {
        return (char)(c - ('a' - 'A'));
    }
    return c;
}

static bool Api_ContainsNoCase(const char *haystack, const char *needle)
{
    size_t needleLen;

    if ((haystack == NULL) || (needle == NULL))
    {
        return false;
    }

    needleLen = strlen(needle);
    if (needleLen == 0U)
    {
        return true;
    }

    for (const char *p = haystack; *p != '\0'; p++)
    {
        size_t i = 0U;
        while ((i < needleLen) && (p[i] != '\0') &&
               (Api_ToUpperAscii(p[i]) == Api_ToUpperAscii(needle[i])))
        {
            i++;
        }
        if (i == needleLen)
        {
            return true;
        }
    }

    return false;
}

static void Api_AppendSummaryTag(char *summary, size_t maxSize, const char *tag)
{
    size_t curLen;
    size_t tagLen;

    if ((summary == NULL) || (tag == NULL) || (maxSize == 0U))
    {
        return;
    }

    curLen = strlen(summary);
    tagLen = strlen(tag);

    if (curLen == 0U)
    {
        if (tagLen < maxSize)
        {
            memcpy(summary, tag, tagLen + 1U);
        }
        return;
    }

    if ((curLen + 1U + tagLen) < maxSize)
    {
        summary[curLen] = ',';
        memcpy(&summary[curLen + 1U], tag, tagLen + 1U);
    }
}

static uint16_t Api_GetExpectedDeviceId(uint8_t port)
{
    PortStatusSnapshot_t snap;

    if (port >= API_PORT_COUNT)
    {
        return 0U;
    }

    if (apiPortCustomIdSet[port])
    {
        return apiPortDeviceId[port];
    }

    if (apiPortActive[port] && ((uint32_t)apiPortModel[port] < (uint32_t)API_MODEL_COUNT))
    {
        return apiModelInfo[apiPortModel[port]].deviceId;
    }

    /* Antes de la primera medicion, resolver el modelo desde el driver registrado. */
    if (PortManager_GetPortSnapshot((PortIndex_t)port, &snap) && (snap.driver != NULL))
    {
        if (snap.driver == &API400A_Driver)  return apiModelInfo[API_MODEL_400A].deviceId;
        if (snap.driver == &API400E_Driver)  return apiModelInfo[API_MODEL_400E].deviceId;
        if (snap.driver == &API100A_Driver)  return apiModelInfo[API_MODEL_100A].deviceId;
        if (snap.driver == &API201A_Driver)  return apiModelInfo[API_MODEL_201A].deviceId;
        if (snap.driver == &API300EU_Driver) return apiModelInfo[API_MODEL_300EU].deviceId;
        if (snap.driver == &API300E_Driver)  return apiModelInfo[API_MODEL_300E].deviceId;
        if (snap.driver == &API200E_Driver)  return apiModelInfo[API_MODEL_200E].deviceId;
        if (snap.driver == &API200EU_Driver) return apiModelInfo[API_MODEL_200EU].deviceId;
        if (snap.driver == &API101A_Driver)  return apiModelInfo[API_MODEL_101A].deviceId;
    }

    return apiModelInfo[apiPortModel[port]].deviceId;
}

static void Api_ProcessWarnings(
    uint8_t port,
    const uint8_t *data,
    uint16_t length
)
{
    char buf[API_MAX_RESPONSE_SIZE + 1U];
    uint16_t position = 0U;
    uint16_t expectedDeviceId;
    uint32_t mask = 0U;
    char summary[16];
    bool sawMatchingLine = false;
    bool hasTmpTag = false;

    if ((port >= API_PORT_COUNT) || (data == NULL) || (length == 0U))
    {
        return;
    }

    expectedDeviceId = Api_GetExpectedDeviceId(port);
    summary[0] = '\0';

    while (position < length)
    {
        uint16_t lineStart;
        uint16_t lineEnd;
        uint16_t lineLen;
        uint16_t copyLen;
        ApiToken_t tokens[API_MAX_TOKENS];
        uint8_t tokenCount;
        char *start;
        size_t len;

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

        tokenCount = Api_Tokenize(
            data,
            lineStart,
            lineEnd,
            tokens,
            (uint8_t)API_MAX_TOKENS
        );

        /*
         * En respuestas estandar ("W <stamp> <id> <msg>"), filtrar por
         * expectedDeviceId para ignorar tramas de otros nodos en RS-485.
         */
        if ((tokenCount >= 3U) &&
            Api_TokenEquals(data, tokens[0].start, tokens[0].length, "w"))
        {
            uint16_t receivedId = 0U;

            if (Api_TokenToUnsigned(data, &tokens[2], &receivedId) &&
                (receivedId != expectedDeviceId))
            {
                continue;
            }
        }

        lineLen = (uint16_t)(lineEnd - lineStart);
        copyLen = (lineLen > API_MAX_RESPONSE_SIZE) ? API_MAX_RESPONSE_SIZE : lineLen;
        memcpy(buf, &data[lineStart], copyLen);
        buf[copyLen] = '\0';

        start = buf;
        while ((*start == ' ') || (*start == '\t'))
        {
            start++;
        }

        len = strlen(start);
        while ((len > 0U) &&
               ((start[len - 1U] == ' ') || (start[len - 1U] == '\t')))
        {
            start[--len] = '\0';
        }

        if (len == 0U)
        {
            continue;
        }

        sawMatchingLine = true;

        if (!Api_ContainsNoCase(start, "NO WARNINGS") &&
            !Api_ContainsNoCase(start, "NONE") &&
            !((len == 2U) && (Api_ToUpperAscii(start[0]) == 'O') && (Api_ToUpperAscii(start[1]) == 'K')))
        {
            if (Api_ContainsNoCase(start, "SAMPLE FLOW") && ((mask & (1UL << 0)) == 0U))
            {
                mask |= (1UL << 0);
                Api_AppendSummaryTag(summary, sizeof(summary), "FLW");
            }
            if (Api_ContainsNoCase(start, "PHOTO REF") && ((mask & (1UL << 1)) == 0U))
            {
                mask |= (1UL << 1);
                Api_AppendSummaryTag(summary, sizeof(summary), "REF");
            }
            if (Api_ContainsNoCase(start, "SAMPLE PRESS") && ((mask & (1UL << 2)) == 0U))
            {
                mask |= (1UL << 2);
                Api_AppendSummaryTag(summary, sizeof(summary), "PRS");
            }
            if (Api_ContainsNoCase(start, "SAMPLE TEMP") && ((mask & (1UL << 3)) == 0U))
            {
                mask |= (1UL << 3);
                Api_AppendSummaryTag(summary, sizeof(summary), "TMP");
                hasTmpTag = true;
            }
            if ((Api_ContainsNoCase(start, "O3 GEN") || Api_ContainsNoCase(start, "LAMP")) &&
                ((mask & (1UL << 4)) == 0U))
            {
                mask |= (1UL << 4);
                Api_AppendSummaryTag(summary, sizeof(summary), "LMP");
            }
            if (Api_ContainsNoCase(start, "TEMP") && ((mask & (1UL << 5)) == 0U))
            {
                mask |= (1UL << 5);
                if (!hasTmpTag)
                {
                    Api_AppendSummaryTag(summary, sizeof(summary), "TMP");
                    hasTmpTag = true;
                }
            }

            if (mask == 0U)
            {
                const char *msg = start;
                if (((msg[0] == 'W') || (msg[0] == 'w')) && (msg[1] == ' '))
                {
                    msg += 2;
                }
                mask = (1UL << 31);
                (void)snprintf(summary, sizeof(summary), "%.15s", msg);
            }
        }
    }

    if (!sawMatchingLine)
    {
        return;
    }

    apiPortWarningMissCount[port] = 0U;
    AlarmManager_ReportCommOk(port);
    AlarmManager_ReportSensorStatus(port, mask, mask, summary);
}


/* =========================================================
 * Tramas TX completas: "T <id> <gas>" + CR
 * ========================================================= */

static const uint8_t api400a_o3_tx[] =
{
    'T', ' ', '4', '0', '0', ' ', 'O', '3', 0x0DU
};

static const uint8_t api400e_o3_tx[] =
{
    'T', ' ', '4', '0', '0', ' ', 'O', '3', 0x0DU
};

static const uint8_t api100a_so2_tx[] =
{
    'T', ' ', '1', '0', '0', ' ', 'S', 'O', '2', 0x0DU
};

static const uint8_t api201a_nh3_tx[] =
{
    'T', ' ', '2', '0', '1', ' ', 'N', 'H', '3', 0x0DU
};

static const uint8_t api300eu_co_tx[] =
{
    'T', ' ', '3', '0', '0', ' ', 'C', 'O', 0x0DU
};

static const uint8_t api300e_co_tx[] =
{
    'T', ' ', '3', '0', '0', ' ', 'C', 'O', 0x0DU
};

static const uint8_t api200e_no2_tx[] =
{
    'T', ' ', '2', '0', '0', ' ', 'N', 'O', '2', 0x0DU
};

static const uint8_t api200eu_no2_tx[] =
{
    'T', ' ', '2', '0', '0', ' ', 'N', 'O', '2', 0x0DU
};

static const uint8_t api101a_h2s_tx[] =
{
    'T', ' ', '1', '0', '1', ' ', 'H', '2', 'S', 0x0DU
};

static const uint8_t api_warning_tx[] =
{
    'W', 0x0DU
};


/* =========================================================
 * Descriptores de comandos
 * ========================================================= */

#define API_COMMAND_CONFIG_FULL(txArray, period, callbackFunction, ignoreAlarm) \
{                                                                               \
    .txData = (txArray),                                                        \
    .txLength = (uint16_t)sizeof(txArray),                                      \
    .periodMs = (period),                                                       \
    .timeoutMs = API_COMMAND_TIMEOUT_MS,                                        \
    .maxResponseSize = API_MAX_RESPONSE_SIZE,                                   \
    .ProcessResponse = (callbackFunction),                                      \
    .rxMode = SENSOR_RX_IDLE,                                                   \
    .responseLength = 0U,                                                       \
    .terminator = 0U,                                                           \
    .idleTimeoutMs = 0U,                                                        \
    .ignoreCommAlarm = (ignoreAlarm)                                            \
}

#define API_COMMAND_CONFIG(txArray, callbackFunction) \
    API_COMMAND_CONFIG_FULL(txArray, API_COMMAND_PERIOD_MS, callbackFunction, 0U)

#define API_WARNING_COMMAND_CONFIG() \
    API_COMMAND_CONFIG_FULL(api_warning_tx, API_WARNING_PERIOD_MS, Api_ProcessWarnings, 1U)

static const SensorCommand_t api400a_commands[] =
{
    API_COMMAND_CONFIG(api400a_o3_tx, API400A_ProcessO3),
    API_WARNING_COMMAND_CONFIG()
};

static const SensorCommand_t api400e_commands[] =
{
    API_COMMAND_CONFIG(api400e_o3_tx, API400E_ProcessO3),
    API_WARNING_COMMAND_CONFIG()
};

static const SensorCommand_t api100a_commands[] =
{
    API_COMMAND_CONFIG(api100a_so2_tx, API100A_ProcessSO2),
    API_WARNING_COMMAND_CONFIG()
};

static const SensorCommand_t api201a_commands[] =
{
    API_COMMAND_CONFIG(api201a_nh3_tx, API201A_ProcessNH3),
    API_WARNING_COMMAND_CONFIG()
};

static const SensorCommand_t api300eu_commands[] =
{
    API_COMMAND_CONFIG(api300eu_co_tx, API300EU_ProcessCO),
    API_WARNING_COMMAND_CONFIG()
};

static const SensorCommand_t api300e_commands[] =
{
    API_COMMAND_CONFIG(api300e_co_tx, API300E_ProcessCO),
    API_WARNING_COMMAND_CONFIG()
};

static const SensorCommand_t api200e_commands[] =
{
    API_COMMAND_CONFIG(api200e_no2_tx, API200E_ProcessNO2),
    API_WARNING_COMMAND_CONFIG()
};

static const SensorCommand_t api200eu_commands[] =
{
    API_COMMAND_CONFIG(api200eu_no2_tx, API200EU_ProcessNO2),
    API_WARNING_COMMAND_CONFIG()
};

static const SensorCommand_t api101a_commands[] =
{
    API_COMMAND_CONFIG(api101a_h2s_tx, API101A_ProcessH2S),
    API_WARNING_COMMAND_CONFIG()
};


static const uint8_t *Api_GetTxData(
    uint8_t port,
    const SensorCommand_t *command,
    uint16_t *outLength
)
{
    uint16_t gasStart = 0U;
    uint16_t gasLen   = 0U;
    int      prefixLen;

    if ((port >= API_PORT_COUNT) ||
        (command == NULL) ||
        (command->txData == NULL) ||
        (command->txLength == 0U) ||
        (outLength == NULL))
    {
        return NULL;
    }

    if (command->txData[0] == (uint8_t)'W')
    {
        PortStatusSnapshot_t snap;
        bool isRs485 = PortManager_GetPortSnapshot((PortIndex_t)port, &snap) &&
                       (snap.transportMode == PORT_MODE_RS485_GPIO_DE);
        uint16_t deviceId;
        int wLen;

        if (!apiPortCustomIdSet[port] && !isRs485)
        {
            return NULL;
        }

        deviceId = Api_GetExpectedDeviceId(port);
        wLen = snprintf(
            (char *)apiPortTxBuffer[port],
            API_TX_BUFFER_SIZE,
            "W %u\r",
            (unsigned int)deviceId
        );
        if ((wLen <= 0) || ((size_t)wLen >= API_TX_BUFFER_SIZE))
        {
            return NULL;
        }
        *outLength = (uint16_t)wLen;
        return apiPortTxBuffer[port];
    }

    if (!apiPortCustomIdSet[port] ||
        (command->txData[0] != (uint8_t)'T') ||
        (command->txLength < 7U))
    {
        return NULL;
    }

    /* Las tramas por defecto tienen formato "T <id> <gas>\r" */
    for (uint16_t i = 2U; i < (uint16_t)(command->txLength - 1U); i++)
    {
        if (command->txData[i] == (uint8_t)' ')
        {
            gasStart = (uint16_t)(i + 1U);
            break;
        }
    }

    if ((gasStart == 0U) || (gasStart >= (uint16_t)(command->txLength - 1U)))
    {
        return NULL;
    }

    gasLen = (uint16_t)((command->txLength - 1U) - gasStart);

    prefixLen = snprintf(
        (char *)apiPortTxBuffer[port],
        API_TX_BUFFER_SIZE,
        "T %u ",
        (unsigned int)apiPortDeviceId[port]
    );

    if ((prefixLen <= 0) ||
        (((size_t)prefixLen + (size_t)gasLen + 1U) >= API_TX_BUFFER_SIZE))
    {
        return NULL;
    }

    memcpy(&apiPortTxBuffer[port][prefixLen], &command->txData[gasStart], gasLen);
    apiPortTxBuffer[port][(uint16_t)prefixLen + gasLen] = 0x0DU;
    *outLength = (uint16_t)((uint16_t)prefixLen + gasLen + 1U);

    return apiPortTxBuffer[port];
}

static void Api_OnCommandError(
    uint8_t port,
    uint16_t commandIndex,
    uint8_t errorType
)
{
    (void)errorType;

    if ((port < API_PORT_COUNT) && (commandIndex == 1U))
    {
        if (apiPortWarningMissCount[port] < UINT8_MAX)
        {
            apiPortWarningMissCount[port]++;
        }

        if (apiPortWarningMissCount[port] >= API_WARNING_MISS_THRESHOLD)
        {
            AlarmManager_ReportSensorStatus(port, 0U, 0U, "");
        }
    }
}


/* =========================================================
 * Descriptores independientes de los nueve modelos
 * ========================================================= */

#define API_DRIVER_SERIAL_DEFAULTS             \
    .baudRate   = API_DEFAULT_BAUDRATE,        \
    .wordLength = UART_WORDLENGTH_8B,          \
    .stopBits   = UART_STOPBITS_1,             \
    .parity     = UART_PARITY_NONE

const SensorDriver_t API400A_Driver =
{
    .family = "API",
    .model = "400A",
    API_DRIVER_SERIAL_DEFAULTS,
    .commands = api400a_commands,
    .commandCount = (uint16_t)(
        sizeof(api400a_commands) / sizeof(api400a_commands[0])
    ),
    .Init           = APIDriver_Init,
    .Tick           = APIDriver_Tick,
    .ForceFlush     = APIDriver_ForceFlush,
    .OnCommandError = Api_OnCommandError,
    .GetTxData      = Api_GetTxData
};

const SensorDriver_t API400E_Driver =
{
    .family = "API",
    .model = "400E",
    API_DRIVER_SERIAL_DEFAULTS,
    .commands = api400e_commands,
    .commandCount = (uint16_t)(
        sizeof(api400e_commands) / sizeof(api400e_commands[0])
    ),
    .Init           = APIDriver_Init,
    .Tick           = APIDriver_Tick,
    .ForceFlush     = APIDriver_ForceFlush,
    .OnCommandError = Api_OnCommandError,
    .GetTxData      = Api_GetTxData
};

const SensorDriver_t API100A_Driver =
{
    .family = "API",
    .model = "100A",
    API_DRIVER_SERIAL_DEFAULTS,
    .commands = api100a_commands,
    .commandCount = (uint16_t)(
        sizeof(api100a_commands) / sizeof(api100a_commands[0])
    ),
    .Init           = APIDriver_Init,
    .Tick           = APIDriver_Tick,
    .ForceFlush     = APIDriver_ForceFlush,
    .OnCommandError = Api_OnCommandError,
    .GetTxData      = Api_GetTxData
};

const SensorDriver_t API201A_Driver =
{
    .family = "API",
    .model = "201A",
    API_DRIVER_SERIAL_DEFAULTS,
    .commands = api201a_commands,
    .commandCount = (uint16_t)(
        sizeof(api201a_commands) / sizeof(api201a_commands[0])
    ),
    .Init           = APIDriver_Init,
    .Tick           = APIDriver_Tick,
    .ForceFlush     = APIDriver_ForceFlush,
    .OnCommandError = Api_OnCommandError,
    .GetTxData      = Api_GetTxData
};

const SensorDriver_t API300EU_Driver =
{
    .family = "API",
    .model = "300EU",
    API_DRIVER_SERIAL_DEFAULTS,
    .commands = api300eu_commands,
    .commandCount = (uint16_t)(
        sizeof(api300eu_commands) / sizeof(api300eu_commands[0])
    ),
    .Init           = APIDriver_Init,
    .Tick           = APIDriver_Tick,
    .ForceFlush     = APIDriver_ForceFlush,
    .OnCommandError = Api_OnCommandError,
    .GetTxData      = Api_GetTxData
};

const SensorDriver_t API300E_Driver =
{
    .family = "API",
    .model = "300E",
    API_DRIVER_SERIAL_DEFAULTS,
    .commands = api300e_commands,
    .commandCount = (uint16_t)(
        sizeof(api300e_commands) / sizeof(api300e_commands[0])
    ),
    .Init           = APIDriver_Init,
    .Tick           = APIDriver_Tick,
    .ForceFlush     = APIDriver_ForceFlush,
    .OnCommandError = Api_OnCommandError,
    .GetTxData      = Api_GetTxData
};

const SensorDriver_t API200E_Driver =
{
    .family = "API",
    .model = "200E",
    API_DRIVER_SERIAL_DEFAULTS,
    .commands = api200e_commands,
    .commandCount = (uint16_t)(
        sizeof(api200e_commands) / sizeof(api200e_commands[0])
    ),
    .Init           = APIDriver_Init,
    .Tick           = APIDriver_Tick,
    .ForceFlush     = APIDriver_ForceFlush,
    .OnCommandError = Api_OnCommandError,
    .GetTxData      = Api_GetTxData
};

const SensorDriver_t API200EU_Driver =
{
    .family = "API",
    .model = "200EU",
    API_DRIVER_SERIAL_DEFAULTS,
    .commands = api200eu_commands,
    .commandCount = (uint16_t)(
        sizeof(api200eu_commands) / sizeof(api200eu_commands[0])
    ),
    .Init           = APIDriver_Init,
    .Tick           = APIDriver_Tick,
    .ForceFlush     = APIDriver_ForceFlush,
    .OnCommandError = Api_OnCommandError,
    .GetTxData      = Api_GetTxData
};

const SensorDriver_t API101A_Driver =
{
    .family = "API",
    .model = "101A",
    API_DRIVER_SERIAL_DEFAULTS,
    .commands = api101a_commands,
    .commandCount = (uint16_t)(
        sizeof(api101a_commands) / sizeof(api101a_commands[0])
    ),
    .Init           = APIDriver_Init,
    .Tick           = APIDriver_Tick,
    .ForceFlush     = APIDriver_ForceFlush,
    .OnCommandError = Api_OnCommandError,
    .GetTxData      = Api_GetTxData
};


/* =========================================================
 * Inicializacion publica
 * ========================================================= */

void APIDriver_Init(void)
{
    memset(apiMeasurementSets, 0, sizeof(apiMeasurementSets));

    memset(apiAccumulators, 0, sizeof(apiAccumulators));

    memset(apiPortModel, 0, sizeof(apiPortModel));

    memset(apiPortActive, 0, sizeof(apiPortActive));

    memset(apiPortCustomIdSet, 0, sizeof(apiPortCustomIdSet));

    memset(apiPortDeviceId, 0, sizeof(apiPortDeviceId));

    memset(apiPortTxBuffer, 0, sizeof(apiPortTxBuffer));

    memset(apiPortWarningMissCount, 0, sizeof(apiPortWarningMissCount));

    memset(&apiDiagnostics, 0, sizeof(apiDiagnostics));
}

void APIDriver_SetPortDeviceId(uint8_t port, uint16_t deviceId)
{
    if (port >= API_PORT_COUNT)
    {
        return;
    }

    apiPortDeviceId[port]    = deviceId;
    apiPortCustomIdSet[port] = true;
}


/* =========================================================
 * Control publico de estado y cierre forzado
 * ========================================================= */

void APIDriver_ForceFlush(void)
{
    Api_FlushAverages(HAL_GetTick(), true);
}

void APIDriver_Tick(void)
{
    uint32_t currentTick = HAL_GetTick();

    /* Cierra ventanas multigas incompletas y promedios de 60 s. */
    Api_ExpireIncompleteSets(currentTick);
    Api_FlushAverages(currentTick, false);
}


/* =========================================================
 * Nombre de fichero: P<puerto>_<modelo>.csv (p. ej. P1_API400A.csv)
 * ========================================================= */

static bool Api_BuildFilename(
    uint8_t port,
    ApiModelId_t model,
    char *destination,
    size_t destinationSize
)
{
    int written;

    if ((port >= API_PORT_COUNT) ||
        ((uint32_t)model >= (uint32_t)API_MODEL_COUNT) ||
        (destination == NULL) ||
        (destinationSize == 0U))
    {
        return false;
    }

    written = snprintf(
        destination,
        destinationSize,
        "P%u_%s.csv",
        (unsigned int)(port + 1U),
        apiModelInfo[model].tag
    );

    return ((written > 0) && ((size_t)written < destinationSize));
}


/* =========================================================
 * Vencimiento de conjuntos multigas incompletos
 * ========================================================= */

static void Api_ExpireIncompleteSets(uint32_t currentTick)
{
    for (uint8_t i = 0U; i < (uint8_t)API_PORT_COUNT; i++)
    {
        ApiModelId_t model = apiPortModel[i];
        ApiMeasurementSet_t *set = &apiMeasurementSets[i];

        if (!apiPortActive[i] ||
            ((uint32_t)model >= (uint32_t)API_MODEL_COUNT) ||
            (apiModelInfo[model].gasCount <= 1U))
        {
            continue;
        }

        if ((set->validMask != 0U) &&
            (set->validMask != apiModelInfo[model].completeMask) &&
            ((uint32_t)(currentTick - set->firstMeasurementTick) >=
             API_COLLECTION_WINDOW_MS))
        {
            set->validMask = 0U;
            set->firstMeasurementTick = 0U;
        }
    }
}


/* =========================================================
 * Diagnostico publico
 * ========================================================= */

const APIDriver_Diagnostics_t *APIDriver_GetDiagnostics(void)
{
    return &apiDiagnostics;
}
