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
 * Configuración general
 * ========================================================= */

#define THERMO_COMMAND_PERIOD_MS          5000U
#define THERMO_COMMAND_TIMEOUT_MS          500U
#define THERMO_MAX_RESPONSE_SIZE             64U

/* Período de promediado en RAM antes de escribir a Storage (ej. 60 s) */
#define THERMO_AVERAGING_PERIOD_MS        60000U

/* Cantidad esperada de ciclos completos dentro de una ventana de promediado */
#define THERMO_EXPECTED_SAMPLES_PER_WINDOW \
    ((THERMO_AVERAGING_PERIOD_MS >= THERMO_COMMAND_PERIOD_MS) ? \
     (THERMO_AVERAGING_PERIOD_MS / THERMO_COMMAND_PERIOD_MS) : 1U)

/*
 * Un fichero CSV por puerto y modelo (p. ej. P5_TH42C.csv). Cada puerto
 * acumula sus filas en RAM y las vuelca en un único f_open/f_write/f_close
 * al llenar su buffer o al pausar la adquisición.
 *
 * THERMO_CSV_BUFFER_ROWS = 15 equivale a ~15 minutos de muestreo (1 fila/min)
 * por sensor. Si la SD falta, al llenarse el buffer se dispara el auto-pause
 * para no seguir acumulando en RAM ni perder datos.
 */
#define THERMO_PORT_COUNT                     8U
#define THERMO_CSV_BUFFER_ROWS               15U
#define THERMO_CSV_LINE_SIZE                 96U
#define THERMO_CSV_BUFFER_SIZE \
    (THERMO_CSV_BUFFER_ROWS * THERMO_CSV_LINE_SIZE)

/*
 * Las mediciones de un analizador multigas deben pertenecer
 * al mismo ciclo de adquisición. Si el conjunto queda
 * incompleto durante un período completo, se descarta para
 * evitar combinar datos de ciclos diferentes.
 */
#define THERMO_COLLECTION_WINDOW_MS       THERMO_COMMAND_PERIOD_MS

#define THERMO_STORAGE_RETRY_MS            1000U
#define THERMO_STORAGE_RECOVERY_MS         5000U
#define THERMO_STORAGE_MAX_RETRIES            3U
#define THERMO_STORAGE_PRESENCE_MS         5000U

#define THERMO_GAS_NO_BIT                  (1U << 0)
#define THERMO_GAS_NO2_BIT                 (1U << 1)
#define THERMO_GAS_NOX_BIT                 (1U << 2)

/* Configuración UART estándar de fábrica para serie Thermo C/i */
#define THERMO_DEFAULT_BAUDRATE            9600U


/* =========================================================
 * Identificación interna de modelos
 * ========================================================= */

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
    const char *tag;          /* Nombre corto para el CSV: TH42C -> P5_TH42C.csv */
    const char *csvHeader;
    uint8_t gasCount;
    uint8_t completeMask;
} ThermoModelInfo_t;


static const ThermoModelInfo_t thermoModelInfo[THERMO_MODEL_COUNT] =
{
    [THERMO_MODEL_43C] =
    {
        "TH43C",
        "timestamp,SO2,unit,valid_pct\r\n",
        1U,
        0x01U
    },

    /*
     * El Thermo 42C mide físicamente NO y NOx.
     * NO2 se calcula internamente como (NOx - NO), por lo que
     * solo se solicitan los comandos 'no' y 'nox'.
     */
    [THERMO_MODEL_42C] =
    {
        "TH42C",
        "timestamp,NO,NO2,NOX,unit,valid_pct\r\n",
        3U,
        (THERMO_GAS_NO_BIT | THERMO_GAS_NOX_BIT)
    },

    [THERMO_MODEL_48C] =
    {
        "TH48C",
        "timestamp,CO,unit,valid_pct\r\n",
        1U,
        0x01U
    },

    [THERMO_MODEL_48I] =
    {
        "TH48I",
        "timestamp,CO,unit,valid_pct\r\n",
        1U,
        0x01U
    },

    [THERMO_MODEL_49C] =
    {
        "TH49C",
        "timestamp,O3,unit,valid_pct\r\n",
        1U,
        0x01U
    },

    [THERMO_MODEL_49I] =
    {
        "TH49I",
        "timestamp,O3,unit,valid_pct\r\n",
        1U,
        0x01U
    }
};


/* =========================================================
 * Estado de adquisición multigas (ciclo instantáneo)
 * ========================================================= */

typedef struct
{
    float values[3];
    uint8_t validMask;
    uint32_t firstMeasurementTick;
} ThermoMeasurementSet_t;

static ThermoMeasurementSet_t thermoMeasurementSets[THERMO_PORT_COUNT];


/* =========================================================
 * Acumuladores en RAM para promediado temporal (uno por puerto)
 * ========================================================= */

typedef struct
{
    double   sum[3];           /* Suma acumulada por canal en double */
    uint32_t validSampleCount; /* Contador de muestras/conjuntos válidos */
    uint32_t windowStartTick;  /* Inicio de la ventana de promediado */
} ThermoAccumulator_t;

static ThermoAccumulator_t thermoAccumulators[THERMO_PORT_COUNT];

/*
 * Modelo detectado en cada puerto. Se fija con la primera respuesta y
 * permite que dos unidades del mismo modelo en puertos distintos tengan
 * acumuladores, conjuntos y ficheros CSV independientes.
 */
static ThermoModelId_t thermoPortModel[THERMO_PORT_COUNT];
static bool thermoPortActive[THERMO_PORT_COUNT];


/* =========================================================
 * Buffer de lote por puerto (texto CSV concatenado)
 * ========================================================= */

typedef struct
{
    ThermoModelId_t model;
    uint16_t length;
    uint8_t rows;
    char data[THERMO_CSV_BUFFER_SIZE];
} ThermoCsvBuffer_t;

static ThermoCsvBuffer_t thermoCsvBuffers[THERMO_PORT_COUNT];


/* =========================================================
 * Estado de Storage y diagnóstico
 * ========================================================= */

static bool thermoHeaderReady[THERMO_PORT_COUNT];

static bool thermoStorageRetryPending = false;
static uint32_t thermoStorageLastAttempt = 0U;
static uint32_t thermoStorageLastPresenceCheck = 0U;
static bool thermoStorageAlarmActive = false;
static uint8_t thermoStorageRetryCount = 0U;

static ThermoDriver_Diagnostics_t thermoDiagnostics;


/* =========================================================
 * Prototipos internos
 * ========================================================= */

static bool Thermo_ParseResponse(
    const uint8_t *data,
    uint16_t length,
    const char *expectedGas,
    float *concentration
);

static bool Thermo_IsSampleValid(
    ThermoModelId_t model,
    uint8_t gasIndex,
    float value
);

static void Thermo_AccumulateValidSet(
    uint8_t port,
    ThermoModelId_t model,
    const float *values,
    uint32_t currentTick
);

static void Thermo_FlushAverages(uint32_t currentTick, bool force);

static void Thermo_ProcessMeasurement(
    uint8_t port,
    ThermoModelId_t model,
    uint8_t gasIndex,
    const char *expectedGas,
    const uint8_t *data,
    uint16_t length
);

static bool Thermo_QueueCsvRow(
    uint8_t port,
    ThermoModelId_t model,
    const float *values,
    float validRatio
);

static bool Thermo_FlushBuffers(uint32_t currentTick, bool flushAll);

static bool Thermo_EnsureCsvHeader(uint8_t port, ThermoModelId_t model);

static bool Thermo_BuildFilename(
    uint8_t port,
    ThermoModelId_t model,
    char *destination,
    size_t destinationSize
);

static bool Thermo_FormatConcentration(
    float value,
    char *destination,
    size_t destinationSize
);

static bool Thermo_FormatRatio(
    float ratio,
    char *destination,
    size_t destinationSize
);

static bool Thermo_GetCsvTimestamp(
    char *destination,
    size_t destinationSize
);


/* =========================================================
 * Utilidades del parser
 * ========================================================= */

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
 * Parser de respuestas Thermo
 * ========================================================= */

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

        /*
         * La línea debe contener exactamente el gas solicitado,
         * un valor numérico y la unidad ppb o ppm.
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

        bool isPpb = Thermo_TokenEquals(
            data,
            token3Start,
            token3Length,
            "ppb");
        bool isPpm = !isPpb && Thermo_TokenEquals(
            data,
            token3Start,
            token3Length,
            "ppm");

        if (!isPpb && !isPpm)
        {
            continue;
        }

        if (Thermo_ParseNumericToken(
                data,
                token2Start,
                token2Length,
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
 * Validación extensible y acumulación en RAM
 * ========================================================= */

static bool Thermo_IsSampleValid(
    ThermoModelId_t model,
    uint8_t gasIndex,
    float value
)
{
    (void)gasIndex; /* Disponible para reglas por canal específico */

    if ((uint32_t)model >= (uint32_t)THERMO_MODEL_COUNT)
    {
        return false;
    }

    /* 1. Verificación de número finito (doble seguridad tras parser) */
    if ((value != value) || (value > FLT_MAX) || (value < -FLT_MAX))
    {
        return false;
    }

    /*
     * 2. Rangos físicos por modelo/canal (en ppb) con tolerancia de ruido de cero.
     */
    switch (model)
    {
        case THERMO_MODEL_43C: /* SO2 (ppb) */
            if ((value < -10.0f) || (value > 10000.0f))
            {
                return false;
            }
            break;

        case THERMO_MODEL_42C: /* gasIndex: 0=NO, 1=NO2, 2=NOX (ppb) */
            if ((value < -10.0f) || (value > 10000.0f))
            {
                return false;
            }
            break;

        case THERMO_MODEL_48C:
        case THERMO_MODEL_48I: /* CO (ppb; equiv. -0.5 a 100.0 ppm) */
            if ((value < -500.0f) || (value > 100000.0f))
            {
                return false;
            }
            break;

        case THERMO_MODEL_49C:
        case THERMO_MODEL_49I: /* O3 (ppb) */
            if ((value < -5.0f) || (value > 1000.0f))
            {
                return false;
            }
            break;

        default:
            break;
    }

    return true;
}


static void Thermo_AccumulateValidSet(
    uint8_t port,
    ThermoModelId_t model,
    const float *values,
    uint32_t currentTick
)
{
    ThermoAccumulator_t *acc;
    uint8_t gasCount;

    if ((port >= THERMO_PORT_COUNT) ||
        ((uint32_t)model >= (uint32_t)THERMO_MODEL_COUNT) ||
        (values == NULL))
    {
        return;
    }

    acc = &thermoAccumulators[port];
    gasCount = thermoModelInfo[model].gasCount;

    /* Todos los canales del conjunto deben ser válidos antes de acumular */
    for (uint8_t i = 0U; i < gasCount; i++)
    {
        if (!Thermo_IsSampleValid(model, i, values[i]))
        {
            thermoDiagnostics.outOfRangeCount++;
            return;
        }
    }

    /* Si es la primera muestra válida de la ventana, inicia el temporizador */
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


static void Thermo_FlushAverages(uint32_t currentTick, bool force)
{
    for (uint8_t i = 0U; i < (uint8_t)THERMO_PORT_COUNT; i++)
    {
        ThermoModelId_t model = thermoPortModel[i];
        ThermoAccumulator_t *acc = &thermoAccumulators[i];
        uint8_t gasCount;

        if (!thermoPortActive[i] ||
            ((uint32_t)model >= (uint32_t)THERMO_MODEL_COUNT))
        {
            continue;
        }

        gasCount = thermoModelInfo[model].gasCount;

        /* Sección crítica breve para leer/reiniciar acumulador sin colisión con ISR */
        uint32_t primask = __get_PRIMASK();
        __disable_irq();

        uint32_t countSnapshot = acc->validSampleCount;
        uint32_t startTickSnapshot = acc->windowStartTick;

        if ((countSnapshot == 0U) ||
            (!force && ((uint32_t)(currentTick - startTickSnapshot) <
                        THERMO_AVERAGING_PERIOD_MS)))
        {
            if (primask == 0U)
            {
                __enable_irq();
            }
            continue;
        }

        double sumSnapshot[3] = { acc->sum[0], acc->sum[1], acc->sum[2] };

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
            /*
             * En cierre forzado por pausa, expectedPartial cuenta los huecos
             * de ejecución dentro de [primera muestra, pausa]: t=0, 5, 10... s.
             * La fórmula es deliberadamente conservadora: si una muestra estaba
             * en vuelo al pausar, PortManager_OnPause() la descarta y ese hueco
             * ya se cuenta aquí, de modo que valid_pct < 1.000 refleja cobertura
             * real y no un error de cálculo. No sustituir por un redondeo
             * simple (elapsed/period o (elapsed + period/2)/period): ambos
             * ocultan muestras descartadas o sobreestiman las esperadas.
             */
            uint32_t elapsedMs = (uint32_t)(currentTick - startTickSnapshot);
            uint32_t expectedPartial = (elapsedMs / THERMO_COMMAND_PERIOD_MS) + 1U;

            if (expectedPartial < countSnapshot)
            {
                expectedPartial = countSnapshot;
            }
            else if (expectedPartial > THERMO_EXPECTED_SAMPLES_PER_WINDOW)
            {
                expectedPartial = THERMO_EXPECTED_SAMPLES_PER_WINDOW;
            }

            expectedSamples = (double)expectedPartial;
        }
        else
        {
            expectedSamples = (double)THERMO_EXPECTED_SAMPLES_PER_WINDOW;
        }

        validRatio = (float)(sampleCount / expectedSamples);

        if (validRatio > 1.0f)
        {
            validRatio = 1.0f;
        }

        if (Thermo_QueueCsvRow(i, model, averages, validRatio))
        {
            primask = __get_PRIMASK();
            __disable_irq();

            /* Reiniciar contadores y acumuladores */
            for (uint8_t g = 0U; g < 3U; g++)
            {
                acc->sum[g] -= sumSnapshot[g];
            }
            acc->validSampleCount -= countSnapshot;
            acc->windowStartTick = (acc->validSampleCount > 0U) ? currentTick : 0U;

            if (primask == 0U)
            {
                __enable_irq();
            }
        }
        else if (thermoCsvBuffers[i].rows >= THERMO_CSV_BUFFER_ROWS)
        {
            /*
             * Buffer del puerto lleno (se activará pausa automática en main):
             * descartar este tramo que no cupo para no mezclar minutos.
             */
            primask = __get_PRIMASK();
            __disable_irq();

            acc->sum[0] = 0.0;
            acc->sum[1] = 0.0;
            acc->sum[2] = 0.0;
            acc->validSampleCount = 0U;
            acc->windowStartTick = 0U;

            if (primask == 0U)
            {
                __enable_irq();
            }
        }
    }
}


/* =========================================================
 * Fecha y hora CSV obtenidas desde Storage (DS3231 + SysTick)
 * ========================================================= */

static bool Thermo_GetCsvTimestamp(
    char *destination,
    size_t destinationSize
)
{
    return Storage_GetCsvTimestamp(destination, destinationSize);
}


/* =========================================================
 * Formato de concentración y proporción CSV (sin float printf)
 * ========================================================= */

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


static bool Thermo_FormatRatio(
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

    return Thermo_FormatConcentration(ratio, destination, destinationSize);
}


/* =========================================================
 * Añadir una fila CSV al buffer de lote del puerto
 * ========================================================= */

static bool Thermo_QueueCsvRow(
    uint8_t port,
    ThermoModelId_t model,
    const float *values,
    float validRatio
)
{
    ThermoCsvBuffer_t *buffer;

    char line[THERMO_CSV_LINE_SIZE];
    char timestampText[20];
    char formattedValues[3][20];
    char formattedRatio[12];

    int written;

    if ((port >= THERMO_PORT_COUNT) ||
        ((uint32_t)model >= (uint32_t)THERMO_MODEL_COUNT) ||
        (values == NULL))
    {
        return false;
    }

    buffer = &thermoCsvBuffers[port];

    if (buffer->rows >= THERMO_CSV_BUFFER_ROWS)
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

    if (!Thermo_FormatRatio(
            validRatio,
            formattedRatio,
            sizeof(formattedRatio)))
    {
        thermoDiagnostics.formatErrorCount++;
        return false;
    }

    if (thermoModelInfo[model].gasCount == 1U)
    {
        written = snprintf(
            line,
            sizeof(line),
            "%s,%s,ppb,%s\r\n",
            timestampText,
            formattedValues[0],
            formattedRatio
        );
    }
    else
    {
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
    }

    if ((written <= 0) || ((size_t)written >= sizeof(line)))
    {
        thermoDiagnostics.formatErrorCount++;
        return false;
    }

    if (((uint32_t)buffer->length + (uint32_t)written) >
        THERMO_CSV_BUFFER_SIZE)
    {
        thermoDiagnostics.queueOverflowCount++;
        return false;
    }

    memcpy(&buffer->data[buffer->length], line, (size_t)written);
    buffer->length = (uint16_t)(buffer->length + (uint16_t)written);
    buffer->rows++;
    buffer->model = model;

    /* Nuevo ciclo de guardado: habilitar una nueva ronda de hasta 3 intentos */
    thermoStorageRetryCount = 0U;
    thermoStorageRetryPending = false;

    printf("[THERMO] queued port=P%u model=%u q=%u line=%s",
           (unsigned int)(port + 1U),
           (unsigned int)model,
           (unsigned int)buffer->rows,
           line);

    return true;
}


/* =========================================================
 * Procesamiento de una medición individual
 * ========================================================= */

static void Thermo_ProcessMeasurement(
    uint8_t port,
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

    if ((port >= THERMO_PORT_COUNT) ||
        ((uint32_t)model >= (uint32_t)THERMO_MODEL_COUNT))
    {
        return;
    }

    /*
     * El modelo queda fijado por el primer dato recibido en el puerto.
     * Si cambiara (no ocurre con un driver fijo por puerto), se reinicia
     * el estado para no mezclar acumuladores ni conjuntos multigas.
     */
    if (!thermoPortActive[port] || (thermoPortModel[port] != model))
    {
        memset(&thermoMeasurementSets[port], 0,
               sizeof(thermoMeasurementSets[port]));
        memset(&thermoAccumulators[port], 0,
               sizeof(thermoAccumulators[port]));
        thermoPortModel[port] = model;
        thermoPortActive[port] = true;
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
        printf("[THERMO] parse err port=P%u model=%u gas=%s len=%u\r\n",
               (unsigned int)(port + 1U),
               (unsigned int)model,
               expectedGas,
               (unsigned int)length);
        return;
    }

    {
        char valText[20];
        if (Thermo_FormatConcentration(concentration, valText, sizeof(valText)))
        {
            printf("[THERMO] sample port=P%u model=%u gas=%s val=%s\r\n",
                   (unsigned int)(port + 1U),
                   (unsigned int)model,
                   expectedGas,
                   valText);
        }
    }

    currentTick = HAL_GetTick();

    /* Equipos de un solo gas: validar y acumular directamente */
    if (info->gasCount == 1U)
    {
        float singleValue[3] = {0.0f, 0.0f, 0.0f};

        singleValue[0] = concentration;

        Thermo_AccumulateValidSet(
            port,
            model,
            singleValue,
            currentTick
        );

        return;
    }

    /* Equipos multigas (Thermo 42C) */
    set = &thermoMeasurementSets[port];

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
        if (model == THERMO_MODEL_42C)
        {
            /* values[0] = NO, values[2] = NOX -> calculamos values[1] = NO2 */
            float no2 = set->values[2] - set->values[0];

            /* Acotar ruido de cero si NOX es ligeramente menor que NO */
            if ((no2 < 0.0f) && (no2 >= -10.0f))
            {
                no2 = 0.0f;
            }

            set->values[1] = no2;
        }

        Thermo_AccumulateValidSet(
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
 * Callbacks específicos por modelo y comando
 * ========================================================= */

static void Thermo43C_ProcessSO2(
    uint8_t port,
    const uint8_t *data,
    uint16_t length
)
{
    Thermo_ProcessMeasurement(
        port,
        THERMO_MODEL_43C,
        0U,
        "so2",
        data,
        length
    );
}

static void Thermo42C_ProcessNO(
    uint8_t port,
    const uint8_t *data,
    uint16_t length
)
{
    Thermo_ProcessMeasurement(
        port,
        THERMO_MODEL_42C,
        0U,
        "no",
        data,
        length
    );
}

static void Thermo42C_ProcessNOX(
    uint8_t port,
    const uint8_t *data,
    uint16_t length
)
{
    Thermo_ProcessMeasurement(
        port,
        THERMO_MODEL_42C,
        2U,
        "nox",
        data,
        length
    );
}

static void Thermo48C_ProcessCO(
    uint8_t port,
    const uint8_t *data,
    uint16_t length
)
{
    Thermo_ProcessMeasurement(
        port,
        THERMO_MODEL_48C,
        0U,
        "co",
        data,
        length
    );
}

static void Thermo48I_ProcessCO(
    uint8_t port,
    const uint8_t *data,
    uint16_t length
)
{
    Thermo_ProcessMeasurement(
        port,
        THERMO_MODEL_48I,
        0U,
        "co",
        data,
        length
    );
}

static void Thermo49C_ProcessO3(
    uint8_t port,
    const uint8_t *data,
    uint16_t length
)
{
    Thermo_ProcessMeasurement(
        port,
        THERMO_MODEL_49C,
        0U,
        "o3",
        data,
        length
    );
}

static void Thermo49I_ProcessO3(
    uint8_t port,
    const uint8_t *data,
    uint16_t length
)
{
    Thermo_ProcessMeasurement(
        port,
        THERMO_MODEL_49I,
        0U,
        "o3",
        data,
        length
    );
}


/* =========================================================
 * Tramas TX completas
 * ========================================================= */

/* Thermo 43C */
static const uint8_t thermo43c_so2_tx[] =
{
    0xABU, 's', 'o', '2', 0x0DU
};

/* Thermo 42C (solo NO y NOX; NO2 se calcula internamente) */
static const uint8_t thermo42c_no_tx[] =
{
    0xAAU, 'n', 'o', 0x0DU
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
 * Descriptores de comandos
 * ========================================================= */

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
 * Descriptores independientes de los seis modelos
 * ========================================================= */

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
 * Inicialización pública
 * ========================================================= */

void ThermoDriver_Init(void)
{
    memset(thermoMeasurementSets, 0, sizeof(thermoMeasurementSets));

    memset(thermoAccumulators, 0, sizeof(thermoAccumulators));

    memset(thermoPortModel, 0, sizeof(thermoPortModel));

    memset(thermoPortActive, 0, sizeof(thermoPortActive));

    memset(thermoCsvBuffers, 0, sizeof(thermoCsvBuffers));

    memset(thermoHeaderReady, 0, sizeof(thermoHeaderReady));

    memset(&thermoDiagnostics, 0, sizeof(thermoDiagnostics));

    thermoStorageRetryPending = false;
    thermoStorageLastAttempt = 0U;
    thermoStorageLastPresenceCheck = 0U;
    thermoStorageAlarmActive = false;
    thermoStorageRetryCount = 0U;
}


/* =========================================================
 * Control público de estado y cierre forzado
 * ========================================================= */

void ThermoDriver_ForceFlush(void)
{
    Thermo_FlushAverages(HAL_GetTick(), true);
}

void ThermoDriver_InvalidateHeaders(void)
{
    memset(thermoHeaderReady, 0, sizeof(thermoHeaderReady));
}

void ThermoDriver_ResetStorageRetry(void)
{
    thermoStorageRetryCount = 0U;
    thermoStorageRetryPending = false;
}

bool ThermoDriver_IsQueueEmpty(void)
{
    for (uint8_t i = 0U; i < THERMO_PORT_COUNT; i++)
    {
        if (thermoCsvBuffers[i].rows > 0U)
        {
            return false;
        }
    }

    return true;
}

bool ThermoDriver_IsQueueFull(void)
{
    for (uint8_t i = 0U; i < THERMO_PORT_COUNT; i++)
    {
        if (thermoCsvBuffers[i].rows >= THERMO_CSV_BUFFER_ROWS)
        {
            return true;
        }
    }

    return false;
}

bool ThermoDriver_HasStorageAlarm(void)
{
    return thermoStorageAlarmActive;
}


/* =========================================================
 * Nombre de fichero: P<puerto>_<modelo>.csv (p. ej. P5_TH42C.csv)
 * ========================================================= */

static bool Thermo_BuildFilename(
    uint8_t port,
    ThermoModelId_t model,
    char *destination,
    size_t destinationSize
)
{
    int written;

    if ((port >= THERMO_PORT_COUNT) ||
        ((uint32_t)model >= (uint32_t)THERMO_MODEL_COUNT) ||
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
        thermoModelInfo[model].tag
    );

    return ((written > 0) && ((size_t)written < destinationSize));
}


/* =========================================================
 * Crear/verificar cabecera CSV
 * ========================================================= */

static bool Thermo_EnsureCsvHeader(uint8_t port, ThermoModelId_t model)
{
    DWORD fileSize = 0U;

    Storage_Status_t status;

    char filename[24];
    const char *header;

    if (!Thermo_BuildFilename(port, model, filename, sizeof(filename)))
    {
        return false;
    }

    if (thermoHeaderReady[port])
    {
        return true;
    }

    header = thermoModelInfo[model].csvHeader;

    status = Storage_FileSize(filename, &fileSize);

    if ((status == STORAGE_OK) && (fileSize > 0U))
    {
        thermoHeaderReady[port] = true;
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

    thermoHeaderReady[port] = true;

    return true;
}


/* =========================================================
 * Vencimiento de conjuntos multigas incompletos
 * ========================================================= */

static void Thermo_ExpireIncompleteSets(uint32_t currentTick)
{
    for (uint8_t i = 0U; i < (uint8_t)THERMO_PORT_COUNT; i++)
    {
        ThermoModelId_t model = thermoPortModel[i];
        ThermoMeasurementSet_t *set = &thermoMeasurementSets[i];

        if (!thermoPortActive[i] ||
            ((uint32_t)model >= (uint32_t)THERMO_MODEL_COUNT) ||
            (thermoModelInfo[model].gasCount <= 1U))
        {
            continue;
        }

        if ((set->validMask != 0U) &&
            (set->validMask != thermoModelInfo[model].completeMask) &&
            ((uint32_t)(currentTick - set->firstMeasurementTick) >=
             THERMO_COLLECTION_WINDOW_MS))
        {
            set->validMask = 0U;
            set->firstMeasurementTick = 0U;
        }
    }
}


/* =========================================================
 * Volcado en lote por puerto
 * ========================================================= */

static bool Thermo_FlushPortBuffer(
    uint8_t port,
    uint32_t currentTick,
    bool flushAll
)
{
    ThermoCsvBuffer_t *buffer = &thermoCsvBuffers[port];
    ThermoModelId_t model = buffer->model;

    Storage_Status_t status;

    char filename[24];

    uint16_t rows;
    uint16_t bytes;

    if ((port >= THERMO_PORT_COUNT) ||
        ((uint32_t)model >= (uint32_t)THERMO_MODEL_COUNT))
    {
        return true;
    }

    if (buffer->rows == 0U)
    {
        return true;
    }

    /*
     * En RUN solo se vuelca al llenarse el buffer del puerto. Al pausar
     * (flushAll) se vuelca siempre. Si hay alarma de SD se reintenta aunque
     * el buffer no esté lleno, para drenar en cuanto vuelva la tarjeta.
     */
    if (!flushAll &&
        !thermoStorageAlarmActive &&
        (buffer->rows < THERMO_CSV_BUFFER_ROWS))
    {
        return true;
    }

    if (!Thermo_BuildFilename(port, model, filename, sizeof(filename)))
    {
        thermoDiagnostics.formatErrorCount++;
        return false;
    }

    /* 1. Presencia física de la SD antes de abrir el fichero */
    if (!Storage_IsCardPresent())
    {
        thermoDiagnostics.storageErrorCount++;
        thermoStorageAlarmActive = true;
        thermoStorageLastAttempt = currentTick;
        thermoStorageRetryPending = true;
        thermoStorageRetryCount++;
        ThermoDriver_InvalidateHeaders();
        printf("[THERMO] SD not present (retry=%u)\r\n",
               (unsigned int)thermoStorageRetryCount);
        return false;
    }

    /* 2. Cabecera del CSV (se crea una sola vez por montaje y puerto) */
    if (!Thermo_EnsureCsvHeader(port, model))
    {
        thermoDiagnostics.storageErrorCount++;
        thermoStorageAlarmActive = true;
        thermoStorageLastAttempt = currentTick;
        thermoStorageRetryPending = true;
        thermoStorageRetryCount++;
        ThermoDriver_InvalidateHeaders();
        (void)Storage_Remount();
        printf("[THERMO] header err port=P%u (retry=%u)\r\n",
               (unsigned int)(port + 1U),
               (unsigned int)thermoStorageRetryCount);
        return false;
    }

    /* 3. Una sola apertura/escritura/cierre para todo el lote del puerto */
    status = Storage_AppendFile(filename, buffer->data, (UINT)buffer->length);

    if (status != STORAGE_OK)
    {
        thermoDiagnostics.storageErrorCount++;
        thermoStorageAlarmActive = true;
        thermoStorageLastAttempt = currentTick;
        thermoStorageRetryPending = true;
        thermoStorageRetryCount++;
        ThermoDriver_InvalidateHeaders();
        (void)Storage_Remount();
        printf("[THERMO] write err=%d port=P%u (retry=%u)\r\n",
               (int)status,
               (unsigned int)(port + 1U),
               (unsigned int)thermoStorageRetryCount);
        return false;
    }

    rows  = buffer->rows;
    bytes = buffer->length;

    buffer->rows   = 0U;
    buffer->length = 0U;

    thermoStorageRetryPending = false;
    thermoStorageAlarmActive = false;
    thermoStorageRetryCount = 0U;

    thermoDiagnostics.recordsWritten += rows;
    printf("[THERMO] written %s rows=%u bytes=%u total=%lu\r\n",
           filename,
           (unsigned int)rows,
           (unsigned int)bytes,
           (unsigned long)thermoDiagnostics.recordsWritten);

    return true;
}


static bool Thermo_FlushBuffers(uint32_t currentTick, bool flushAll)
{
    for (uint8_t i = 0U; i < (uint8_t)THERMO_PORT_COUNT; i++)
    {
        if (thermoCsvBuffers[i].rows == 0U)
        {
            continue;
        }

        if (!Thermo_FlushPortBuffer(i, currentTick, flushAll))
        {
            /* Mismo fallo de SD para todos los puertos: no insistir ahora */
            return false;
        }
    }

    return true;
}



/* =========================================================
 * Servicio público de escritura CSV
 * ========================================================= */

void ThermoDriver_StorageProcess(bool flushAll)
{
    uint32_t currentTick = HAL_GetTick();
    uint16_t totalRows = 0U;
    bool anyFull = false;

    Thermo_ExpireIncompleteSets(currentTick);

    Thermo_FlushAverages(currentTick, false);

    for (uint8_t i = 0U; i < (uint8_t)THERMO_PORT_COUNT; i++)
    {
        totalRows = (uint16_t)(totalRows + thermoCsvBuffers[i].rows);

        if (thermoCsvBuffers[i].rows >= THERMO_CSV_BUFFER_ROWS)
        {
            anyFull = true;
        }
    }

    if (totalRows == 0U)
    {
        return;
    }

    /*
     * Watchdog de extracción en caliente: comprueba la tarjeta (CMD58) sin
     * escribir nada, para no perder la detección inmediata al retirar la SD.
     */
    if (!flushAll && !thermoStorageAlarmActive &&
        ((uint32_t)(currentTick - thermoStorageLastPresenceCheck) >=
         THERMO_STORAGE_PRESENCE_MS))
    {
        thermoStorageLastPresenceCheck = currentTick;

        if (!Storage_IsCardPresent())
        {
            thermoStorageAlarmActive = true;
            thermoStorageRetryCount = THERMO_STORAGE_MAX_RETRIES;
            thermoStorageLastAttempt = currentTick;
            thermoStorageRetryPending = true;
            ThermoDriver_InvalidateHeaders();
            printf("[THERMO] SD removed (pending=%u)\r\n",
                   (unsigned int)totalRows);
        }
    }

    /*
     * En RUN no se escribe cada fila: cada puerto acumula hasta llenar su
     * buffer (THERMO_CSV_BUFFER_ROWS). Al pausar (flushAll=true) se vuelca
     * todo lo pendiente de inmediato. Si ya hay alarma se sigue reintentando
     * aunque ningún buffer esté lleno, para drenar en cuanto vuelva la SD.
     */
    if (!flushAll && !thermoStorageAlarmActive && !anyFull)
    {
        return;
    }

    /* Si agotó los 3 reintentos rápidos, sondear recuperación lenta cada 5 s */
    if (thermoStorageRetryCount >= THERMO_STORAGE_MAX_RETRIES)
    {
        if ((uint32_t)(currentTick - thermoStorageLastAttempt) <
            THERMO_STORAGE_RECOVERY_MS)
        {
            return;
        }

        thermoStorageLastAttempt = currentTick;

        if (!Storage_IsCardPresent())
        {
            return;
        }

        ThermoDriver_ResetStorageRetry();
        ThermoDriver_InvalidateHeaders();
    }

    if (thermoStorageRetryPending &&
        ((uint32_t)(currentTick - thermoStorageLastAttempt) <
         THERMO_STORAGE_RETRY_MS))
    {
        return;
    }

    (void)Thermo_FlushBuffers(currentTick, flushAll);
}


/* =========================================================
 * Diagnóstico público
 * ========================================================= */

const ThermoDriver_Diagnostics_t *ThermoDriver_GetDiagnostics(void)
{
    return &thermoDiagnostics;
}
