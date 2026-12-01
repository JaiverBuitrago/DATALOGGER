#include "ThermoDriver.h"

#include "storage.h"
#include "ff.h"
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
- Configuración general
- ========================================================= */

#define THERMO_COMMAND_PERIOD_MS          5000U
#define THERMO_COMMAND_TIMEOUT_MS          500U
#define THERMO_MAX_RESPONSE_SIZE             64U

#define THERMO_CSV_QUEUE_DEPTH               16U
#define THERMO_CSV_LINE_SIZE                 96U

/*
- Las mediciones de un analizador multigas deben pertenecer
- al mismo ciclo de adquisición. Si el conjunto queda
- incompleto durante un período completo, se descarta para
- evitar combinar datos de ciclos diferentes.
 */
#define THERMO_COLLECTION_WINDOW_MS       THERMO_COMMAND_PERIOD_MS

#define THERMO_STORAGE_RETRY_MS            1000U

#define THERMO_GAS_NO_BIT                  (1U << 0)
#define THERMO_GAS_NO2_BIT                 (1U << 1)
#define THERMO_GAS_NOX_BIT                 (1U << 2)

/* Configuración UART estándar de fábrica para serie Thermo C/i */
#define THERMO_DEFAULT_BAUDRATE            9600U


/* =========================================================
- Identificación interna de modelos
- ========================================================= */

typedef enum
{
    THERMO_MODEL_43C = 0,
    THERMO_MODEL_42C,
    THERMO_MODEL_48C,
    THERMO_MODEL_48I,
    THERMO_MODEL_49C,
    THERMO_MODEL_49I,
    THERMO_MODEL_COUNT
} ThermoModelId_t;


typedef struct
{
    const char *filename;
    const char *csvHeader;
    uint8_t gasCount;
    uint8_t completeMask;
} ThermoModelInfo_t;


static const ThermoModelInfo_t thermoModelInfo[THERMO_MODEL_COUNT] =
{
    [THERMO_MODEL_43C] =
    {
        "T43C.CSV",
        "timestamp,SO2,unit\r\n",
        1U,
        0x01U
    },

    [THERMO_MODEL_42C] =
    {
        "T42C.CSV",
        "timestamp,NO,NO2,NOX,unit\r\n",
        3U,
        (THERMO_GAS_NO_BIT | THERMO_GAS_NO2_BIT | THERMO_GAS_NOX_BIT)
    },

    [THERMO_MODEL_48C] =
    {
        "T48C.CSV",
        "timestamp,CO,unit\r\n",
        1U,
        0x01U
    },

    [THERMO_MODEL_48I] =
    {
        "T48I.CSV",
        "timestamp,CO,unit\r\n",
        1U,
        0x01U
    },

    [THERMO_MODEL_49C] =
    {
        "T49C.CSV",
        "timestamp,O3,unit\r\n",
        1U,
        0x01U
    },

    [THERMO_MODEL_49I] =
    {
        "T49I.CSV",
        "timestamp,O3,unit\r\n",
        1U,
        0x01U
    }
};


/* =========================================================
- Estado de adquisición multigas
- ========================================================= */

typedef struct
{
    float values[3];

    uint8_t validMask;

    uint32_t firstMeasurementTick;

} ThermoMeasurementSet_t;


static ThermoMeasurementSet_t thermoMeasurementSets[THERMO_MODEL_COUNT];


/* =========================================================
- Cola estática de registros CSV
- ========================================================= */

typedef struct
{
    ThermoModelId_t model;

    uint16_t length;

    char line[THERMO_CSV_LINE_SIZE];

} ThermoCsvRecord_t;


static ThermoCsvRecord_t thermoCsvQueue[THERMO_CSV_QUEUE_DEPTH];

static uint8_t thermoQueueHead = 0U;
static uint8_t thermoQueueTail = 0U;
static uint8_t thermoQueueCount = 0U;


/* =========================================================
- Estado de Storage y diagnóstico
- ========================================================= */

static bool thermoHeaderReady[THERMO_MODEL_COUNT];

static bool thermoStorageRetryPending = false;
static uint32_t thermoStorageLastAttempt = 0U;

static ThermoDriver_Diagnostics_t thermoDiagnostics;


/* =========================================================
- Prototipos internos
- ========================================================= */

static bool Thermo_ParseResponse(
    const uint8_t *data,
    uint16_t length,
    const char *expectedGas,
    float *concentration
);

static void Thermo_ProcessMeasurement(
    ThermoModelId_t model,
    uint8_t gasIndex,
    const char *expectedGas,
    const uint8_t *data,
    uint16_t length
);

static bool Thermo_QueueCsvRow(
    ThermoModelId_t model,
    const float *values
);

static void Thermo_QueueCompletedSets(void);

static bool Thermo_EnsureCsvHeader(ThermoModelId_t model);

static bool Thermo_FormatConcentration(
    float value,
    char *destination,
    size_t destinationSize
);

static bool Thermo_GetCsvTimestamp(
    char *destination,
    size_t destinationSize
);


/* =========================================================
- Utilidades del parser
- ========================================================= */

static bool Thermo_IsWhitespace(uint8_t character)
{
    return ((character == (uint8_t)' ') ||
            (character == (uint8_t)'\t'));
}


static bool Thermo_TokenEquals(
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

        /* Comparación ASCII sin distinguir mayúsculas. */
        if ((received >= (uint8_t)'A') &&
            (received <= (uint8_t)'Z'))
        {
            received = (uint8_t)(received + ('a' - 'A'));
        }

        if ((reference >= (uint8_t)'A') &&
            (reference <= (uint8_t)'Z'))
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


static bool Thermo_IsNumericToken(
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


static bool Thermo_ParseNumericToken(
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

    if (!Thermo_IsNumericToken(data, start, length))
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

    /* Rechazar NaN e infinitos. */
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
- Parser de respuestas Thermo
- ========================================================= */

static bool Thermo_ParseResponse(
    const uint8_t *data,
    uint16_t length,
    const char *expectedGas,
    float *concentration
)
{
    uint16_t position = 0U;

    if ((data == NULL) ||
        (length == 0U) ||
        (expectedGas == NULL) ||
        (concentration == NULL))
    {
        return false;
    }

    while (position < length)
    {
        uint16_t lineStart;
        uint16_t lineEnd;

        uint16_t token1Start;
        uint16_t token1Length;

        uint16_t token2Start;
        uint16_t token2Length;

        uint16_t token3Start;
        uint16_t token3Length;

        uint16_t cursor;

        /* Saltar separadores de línea CR y LF. */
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
        cursor = lineStart;

        /* Primer campo: nombre del gas. */
        while ((cursor < lineEnd) &&
               Thermo_IsWhitespace(data[cursor]))
        {
            cursor++;
        }

        token1Start = cursor;

        while ((cursor < lineEnd) &&
               !Thermo_IsWhitespace(data[cursor]))
        {
            cursor++;
        }

        token1Length = (uint16_t)(cursor - token1Start);

        /* Segundo campo: concentración. */
        while ((cursor < lineEnd) &&
               Thermo_IsWhitespace(data[cursor]))
        {
            cursor++;
        }

        token2Start = cursor;

        while ((cursor < lineEnd) &&
               !Thermo_IsWhitespace(data[cursor]))
        {
            cursor++;
        }

        token2Length = (uint16_t)(cursor - token2Start);

        /* Tercer campo: unidad. */
        while ((cursor < lineEnd) &&
               Thermo_IsWhitespace(data[cursor]))
        {
            cursor++;
        }

        token3Start = cursor;

        while ((cursor < lineEnd) &&
               !Thermo_IsWhitespace(data[cursor]))
        {
            cursor++;
        }

        token3Length = (uint16_t)(cursor - token3Start);

        /* No aceptar campos adicionales. */
        while ((cursor < lineEnd) &&
               Thermo_IsWhitespace(data[cursor]))
        {
            cursor++;
        }

        if (cursor != lineEnd)
        {
            continue;
        }

        /* La línea debe contener exactamente el gas solicitado,
- un valor numérico y la unidad ppb.
         */
        if ((token1Length == 0U) ||
            (token2Length == 0U) ||
            (token3Length == 0U))
        {
            continue;
        }

        if (!Thermo_TokenEquals(
                data,
                token1Start,
                token1Length,
                expectedGas))
        {
            continue;
        }

        if (!Thermo_TokenEquals(
                data,
                token3Start,
                token3Length,
                "ppb"))
        {
            continue;
        }

        if (Thermo_ParseNumericToken(
                data,
                token2Start,
                token2Length,
                concentration))
        {
            return true;
        }
    }

    return false;
}


/* =========================================================
- Fecha y hora CSV obtenidas desde FatFs (RTC)
- ========================================================= */

static bool Thermo_GetCsvTimestamp(
    char *destination,
    size_t destinationSize
)
{
    DWORD fatTime;
    unsigned int year;
    unsigned int month;
    unsigned int day;
    unsigned int hour;
    unsigned int minute;
    unsigned int second;
    int written;

    if ((destination == NULL) || (destinationSize == 0U))
    {
        return false;
    }

    fatTime = get_fattime();

    year   = 1980U + (unsigned int)((fatTime >> 25) & 0x7FU);
    month  = (unsigned int)((fatTime >> 21) & 0x0FU);
    day    = (unsigned int)((fatTime >> 16) & 0x1FU);
    hour   = (unsigned int)((fatTime >> 11) & 0x1FU);
    minute = (unsigned int)((fatTime >> 5)  & 0x3FU);
    second = (unsigned int)((fatTime & 0x1FU) * 2U);

    if ((month < 1U) || (month > 12U) ||
        (day < 1U)   || (day > 31U)   ||
        (hour > 23U) || (minute > 59U) || (second > 59U))
    {
        return false;
    }

    written = snprintf(
        destination,
        destinationSize,
        "%04u-%02u-%02u %02u:%02u:%02u",
        year,
        month,
        day,
        hour,
        minute,
        second
    );

    return ((written == 19) && ((size_t)written < destinationSize));
}


/* =========================================================
- Formato de concentración CSV
- ========================================================= */

static bool Thermo_FormatConcentration(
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


/* =========================================================
- Encolar una fila CSV completa
- ========================================================= */

static bool Thermo_QueueCsvRow(
    ThermoModelId_t model,
    const float *values
)
{
    ThermoCsvRecord_t *record;

    char timestampText[20];
    char formattedValues[3][20];

    int written;

    if (((uint32_t)model >= (uint32_t)THERMO_MODEL_COUNT) ||
        (values == NULL))
    {
        return false;
    }

    if (thermoQueueCount >= THERMO_CSV_QUEUE_DEPTH)
    {
        thermoDiagnostics.queueOverflowCount++;
        return false;
    }

    if (!Thermo_GetCsvTimestamp(timestampText, sizeof(timestampText)))
    {
        thermoDiagnostics.formatErrorCount++;
        return false;
    }

    for (uint8_t i = 0U; i < thermoModelInfo[model].gasCount; i++)
    {
        if (!Thermo_FormatConcentration(
                values[i],
                formattedValues[i],
                sizeof(formattedValues[i])))
        {
            thermoDiagnostics.formatErrorCount++;
            return false;
        }
    }

    record = &thermoCsvQueue[thermoQueueTail];

    if (thermoModelInfo[model].gasCount == 1U)
    {
        written = snprintf(
            record->line,
            sizeof(record->line),
            "%s,%s,ppb\r\n",
            timestampText,
            formattedValues[0]
        );
    }
    else
    {
        written = snprintf(
            record->line,
            sizeof(record->line),
            "%s,%s,%s,%s,ppb\r\n",
            timestampText,
            formattedValues[0],
            formattedValues[1],
            formattedValues[2]
        );
    }

    if ((written <= 0) ||
        ((size_t)written >= sizeof(record->line)))
    {
        thermoDiagnostics.formatErrorCount++;
        return false;
    }

    record->model = model;
    record->length = (uint16_t)written;

    thermoQueueTail++;

    if (thermoQueueTail >= THERMO_CSV_QUEUE_DEPTH)
    {
        thermoQueueTail = 0U;
    }

    thermoQueueCount++;

    return true;
}


/* =========================================================
- Encolar conjuntos multigas que quedaron completos
- ========================================================= */

static void Thermo_QueueCompletedSets(void)
{
    for (uint8_t i = 0U; i < (uint8_t)THERMO_MODEL_COUNT; i++)
    {
        ThermoMeasurementSet_t *set = &thermoMeasurementSets[i];

        if ((thermoModelInfo[i].gasCount > 1U) &&
            (set->validMask == thermoModelInfo[i].completeMask))
        {
            if (Thermo_QueueCsvRow(
                    (ThermoModelId_t)i,
                    set->values))
            {
                set->validMask = 0U;
                set->firstMeasurementTick = 0U;
            }
            else
            {
                return;
            }
        }
    }
}


/* =========================================================
- Procesamiento de una medición individual
- ========================================================= */

static void Thermo_ProcessMeasurement(
    ThermoModelId_t model,
    uint8_t gasIndex,
    const char *expectedGas,
    const uint8_t *data,
    uint16_t length
)
{
    float concentration;
    uint32_t currentTick;

    ThermoMeasurementSet_t *set;
    const ThermoModelInfo_t *info;

    if ((uint32_t)model >= (uint32_t)THERMO_MODEL_COUNT)
    {
        return;
    }

    info = &thermoModelInfo[model];

    if (gasIndex >= info->gasCount)
    {
        return;
    }

    if (!Thermo_ParseResponse(
            data,
            length,
            expectedGas,
            &concentration))
    {
        thermoDiagnostics.invalidResponseCount++;
        return;
    }

    currentTick = HAL_GetTick();

    if (info->gasCount == 1U)
    {
        float singleValue[3] = {0.0f, 0.0f, 0.0f};

        singleValue[0] = concentration;

        (void)Thermo_QueueCsvRow(
            model,
            singleValue
        );

        return;
    }

    set = &thermoMeasurementSets[model];

    if (set->validMask == info->completeMask)
    {
        Thermo_QueueCompletedSets();

        if (set->validMask == info->completeMask)
        {
            return;
        }
    }

    if ((set->validMask != 0U) &&
        ((uint32_t)(currentTick - set->firstMeasurementTick) >=
         THERMO_COLLECTION_WINDOW_MS))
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
        Thermo_QueueCompletedSets();
    }
}


/* =========================================================
- Callbacks específicos por modelo y comando
- ========================================================= */

static void Thermo43C_ProcessSO2(
    const uint8_t *data,
    uint16_t length
)
{
    Thermo_ProcessMeasurement(
        THERMO_MODEL_43C,
        0U,
        "so2",
        data,
        length
    );
}

static void Thermo42C_ProcessNO(
    const uint8_t *data,
    uint16_t length
)
{
    Thermo_ProcessMeasurement(
        THERMO_MODEL_42C,
        0U,
        "no",
        data,
        length
    );
}

static void Thermo42C_ProcessNO2(
    const uint8_t *data,
    uint16_t length
)
{
    Thermo_ProcessMeasurement(
        THERMO_MODEL_42C,
        1U,
        "no2",
        data,
        length
    );
}

static void Thermo42C_ProcessNOX(
    const uint8_t *data,
    uint16_t length
)
{
    Thermo_ProcessMeasurement(
        THERMO_MODEL_42C,
        2U,
        "nox",
        data,
        length
    );
}

static void Thermo48C_ProcessCO(
    const uint8_t *data,
    uint16_t length
)
{
    Thermo_ProcessMeasurement(
        THERMO_MODEL_48C,
        0U,
        "co",
        data,
        length
    );
}

static void Thermo48I_ProcessCO(
    const uint8_t *data,
    uint16_t length
)
{
    Thermo_ProcessMeasurement(
        THERMO_MODEL_48I,
        0U,
        "co",
        data,
        length
    );
}

static void Thermo49C_ProcessO3(
    const uint8_t *data,
    uint16_t length
)
{
    Thermo_ProcessMeasurement(
        THERMO_MODEL_49C,
        0U,
        "o3",
        data,
        length
    );
}

static void Thermo49I_ProcessO3(
    const uint8_t *data,
    uint16_t length
)
{
    Thermo_ProcessMeasurement(
        THERMO_MODEL_49I,
        0U,
        "o3",
        data,
        length
    );
}


/* =========================================================
- Tramas TX completas
- ========================================================= */

/* Thermo 43C */
static const uint8_t thermo43c_so2_tx[] =
{
    0xABU, 's', 'o', '2', 0x0DU
};

/* Thermo 42C */
static const uint8_t thermo42c_no_tx[] =
{
    0xAAU, 'n', 'o', 0x0DU
};

static const uint8_t thermo42c_no2_tx[] =
{
    0xAAU, 'n', 'o', '2', 0x0DU
};

static const uint8_t thermo42c_nox_tx[] =
{
    0xAAU, 'n', 'o', 'x', 0x0DU
};

/* Thermo 48C */
static const uint8_t thermo48c_co_tx[] =
{
    0xB0U, 'c', 'o', 0x0DU
};

/* Thermo 48I */
static const uint8_t thermo48i_co_tx[] =
{
    0xB1U, 'c', 'o', 0x0DU
};

/* Thermo 49C */
static const uint8_t thermo49c_o3_tx[] =
{
    0xB1U, 'o', '3', 0x0DU
};

/* Thermo 49I */
static const uint8_t thermo49i_o3_tx[] =
{
    0xB2U, 'o', '3', 0x0DU
};


/* =========================================================
- Descriptores de comandos
- ========================================================= */

#define THERMO_COMMAND_CONFIG(txArray, callbackFunction) \
{                                                        \
    .txData = (txArray),                                 \
    .txLength = (uint16_t)sizeof(txArray),               \
    .periodMs = THERMO_COMMAND_PERIOD_MS,                \
    .timeoutMs = THERMO_COMMAND_TIMEOUT_MS,              \
    .maxResponseSize = THERMO_MAX_RESPONSE_SIZE,         \
    .ProcessResponse = (callbackFunction),               \
    .rxMode = SENSOR_RX_IDLE,                            \
    .responseLength = 0U,                                \
    .terminator = 0U,                                    \
    .idleTimeoutMs = 0U                                  \
}

/* Thermo 43C */
static const SensorCommand_t thermo43c_commands[] =
{
    THERMO_COMMAND_CONFIG(
        thermo43c_so2_tx,
        Thermo43C_ProcessSO2
    )
};

/* Thermo 42C */
static const SensorCommand_t thermo42c_commands[] =
{
    THERMO_COMMAND_CONFIG(
        thermo42c_no_tx,
        Thermo42C_ProcessNO
    ),

    THERMO_COMMAND_CONFIG(
        thermo42c_no2_tx,
        Thermo42C_ProcessNO2
    ),

    THERMO_COMMAND_CONFIG(
        thermo42c_nox_tx,
        Thermo42C_ProcessNOX
    )
};

/* Thermo 48C */
static const SensorCommand_t thermo48c_commands[] =
{
    THERMO_COMMAND_CONFIG(
        thermo48c_co_tx,
        Thermo48C_ProcessCO
    )
};

/* Thermo 48I */
static const SensorCommand_t thermo48i_commands[] =
{
    THERMO_COMMAND_CONFIG(
        thermo48i_co_tx,
        Thermo48I_ProcessCO
    )
};

/* Thermo 49C */
static const SensorCommand_t thermo49c_commands[] =
{
    THERMO_COMMAND_CONFIG(
        thermo49c_o3_tx,
        Thermo49C_ProcessO3
    )
};

/* Thermo 49I */
static const SensorCommand_t thermo49i_commands[] =
{
    THERMO_COMMAND_CONFIG(
        thermo49i_o3_tx,
        Thermo49I_ProcessO3
    )
};


/* =========================================================
- Descriptores independientes de los seis modelos
- ========================================================= */

#define THERMO_DRIVER_SERIAL_DEFAULTS          \
    .baudRate   = THERMO_DEFAULT_BAUDRATE,     \
    .wordLength = UART_WORDLENGTH_8B,          \
    .stopBits   = UART_STOPBITS_1,             \
    .parity     = UART_PARITY_NONE

const SensorDriver_t Thermo43C_Driver =
{
    .family = "Thermo",
    .model = "43C",
    THERMO_DRIVER_SERIAL_DEFAULTS,
    .commands = thermo43c_commands,
    .commandCount = (uint16_t)(
        sizeof(thermo43c_commands) / sizeof(thermo43c_commands[0])
    )
};

const SensorDriver_t Thermo42C_Driver =
{
    .family = "Thermo",
    .model = "42C",
    THERMO_DRIVER_SERIAL_DEFAULTS,
    .commands = thermo42c_commands,
    .commandCount = (uint16_t)(
        sizeof(thermo42c_commands) / sizeof(thermo42c_commands[0])
    )
};

const SensorDriver_t Thermo48C_Driver =
{
    .family = "Thermo",
    .model = "48C",
    THERMO_DRIVER_SERIAL_DEFAULTS,
    .commands = thermo48c_commands,
    .commandCount = (uint16_t)(
        sizeof(thermo48c_commands) / sizeof(thermo48c_commands[0])
    )
};

const SensorDriver_t Thermo48I_Driver =
{
    .family = "Thermo",
    .model = "48I",
    THERMO_DRIVER_SERIAL_DEFAULTS,
    .commands = thermo48i_commands,
    .commandCount = (uint16_t)(
        sizeof(thermo48i_commands) / sizeof(thermo48i_commands[0])
    )
};

const SensorDriver_t Thermo49C_Driver =
{
    .family = "Thermo",
    .model = "49C",
    THERMO_DRIVER_SERIAL_DEFAULTS,
    .commands = thermo49c_commands,
    .commandCount = (uint16_t)(
        sizeof(thermo49c_commands) / sizeof(thermo49c_commands[0])
    )
};

const SensorDriver_t Thermo49I_Driver =
{
    .family = "Thermo",
    .model = "49I",
    THERMO_DRIVER_SERIAL_DEFAULTS,
    .commands = thermo49i_commands,
    .commandCount = (uint16_t)(
        sizeof(thermo49i_commands) / sizeof(thermo49i_commands[0])
    )
};


/* =========================================================
- Inicialización pública
- ========================================================= */

void ThermoDriver_Init(void)
{
    memset(thermoMeasurementSets, 0, sizeof(thermoMeasurementSets));

    memset(thermoCsvQueue, 0, sizeof(thermoCsvQueue));

    memset(thermoHeaderReady, 0, sizeof(thermoHeaderReady));

    memset(&thermoDiagnostics, 0, sizeof(thermoDiagnostics));

    thermoQueueHead = 0U;
    thermoQueueTail = 0U;
    thermoQueueCount = 0U;

    thermoStorageRetryPending = false;
    thermoStorageLastAttempt = 0U;
}


/* =========================================================
- Crear/verificar cabecera CSV
- ========================================================= */

static bool Thermo_EnsureCsvHeader(ThermoModelId_t model)
{
    DWORD fileSize = 0U;

    Storage_Status_t status;

    const char *filename;
    const char *header;

    if ((uint32_t)model >= (uint32_t)THERMO_MODEL_COUNT)
    {
        return false;
    }

    if (thermoHeaderReady[model])
    {
        return true;
    }

    filename = thermoModelInfo[model].filename;
    header = thermoModelInfo[model].csvHeader;

    status = Storage_FileSize(filename, &fileSize);

    if ((status == STORAGE_OK) && (fileSize > 0U))
    {
        thermoHeaderReady[model] = true;
        return true;
    }

    status = Storage_WriteFile(
        filename,
        header,
        (UINT)strlen(header)
    );

    if (status != STORAGE_OK)
    {
        thermoDiagnostics.storageErrorCount++;
        return false;
    }

    thermoHeaderReady[model] = true;

    return true;
}


/* =========================================================
- Vencimiento de conjuntos multigas incompletos
- ========================================================= */

static void Thermo_ExpireIncompleteSets(uint32_t currentTick)
{
    for (uint8_t i = 0U; i < (uint8_t)THERMO_MODEL_COUNT; i++)
    {
        ThermoMeasurementSet_t *set = &thermoMeasurementSets[i];

        if (thermoModelInfo[i].gasCount <= 1U)
        {
            continue;
        }

        if ((set->validMask != 0U) &&
            (set->validMask != thermoModelInfo[i].completeMask) &&
            ((uint32_t)(currentTick - set->firstMeasurementTick) >=
             THERMO_COLLECTION_WINDOW_MS))
        {
            set->validMask = 0U;
            set->firstMeasurementTick = 0U;
        }
    }
}


/* =========================================================
- Servicio público de escritura CSV
- ========================================================= */

void ThermoDriver_StorageProcess(void)
{
    ThermoCsvRecord_t *record;

    Storage_Status_t status;

    uint32_t currentTick = HAL_GetTick();

    Thermo_ExpireIncompleteSets(currentTick);

    if (thermoQueueCount == 0U)
    {
        return;
    }

    if (thermoStorageRetryPending &&
        ((uint32_t)(currentTick - thermoStorageLastAttempt) <
         THERMO_STORAGE_RETRY_MS))
    {
        return;
    }

    record = &thermoCsvQueue[thermoQueueHead];

    if (!Thermo_EnsureCsvHeader(record->model))
    {
        thermoStorageLastAttempt = currentTick;
        thermoStorageRetryPending = true;
        return;
    }

    status = Storage_AppendFile(
        thermoModelInfo[record->model].filename,
        record->line,
        (UINT)record->length
    );

    if (status != STORAGE_OK)
    {
        thermoDiagnostics.storageErrorCount++;

        thermoStorageLastAttempt = currentTick;
        thermoStorageRetryPending = true;

        return;
    }

    thermoQueueHead++;

    if (thermoQueueHead >= THERMO_CSV_QUEUE_DEPTH)
    {
        thermoQueueHead = 0U;
    }

    thermoQueueCount--;

    thermoStorageRetryPending = false;

    thermoDiagnostics.recordsWritten++;

    Thermo_QueueCompletedSets();
}


/* =========================================================
- Diagnóstico público
- ========================================================= */

const ThermoDriver_Diagnostics_t *ThermoDriver_GetDiagnostics(void)
{
    return &thermoDiagnostics;
}
