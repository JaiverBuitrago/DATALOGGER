#include "rtc_service.h"
#include <stdio.h>

/* Resincronizar contra el DS3231 físico cada 3600 segundos (1 hora) */
#define RTC_RESYNC_INTERVAL_SEC     3600U

static uint32_t baseEpoch = 0U;
static uint32_t baseTickMs = 0U;
static uint32_t lastResyncEpoch = 0U;
static bool timeValid = false;

static bool IsLeapYear(uint16_t year)
{
    return ((year % 4U == 0U) && (year % 100U != 0U)) || (year % 400U == 0U);
}

static const uint8_t kDaysInMonth[12] =
{
    31U, 28U, 31U, 30U, 31U, 30U, 31U, 31U, 30U, 31U, 30U, 31U
};

static bool IsValidDateTime(const DS3231_DateTime_t *dt)
{
    if ((dt == NULL) || (dt->year < 1970U) ||
        (dt->month < 1U) || (dt->month > 12U) ||
        (dt->hours > 23U) || (dt->minutes > 59U) || (dt->seconds > 59U))
    {
        return false;
    }

    uint8_t maxDay = kDaysInMonth[dt->month - 1U];
    if ((dt->month == 2U) && IsLeapYear(dt->year))
    {
        maxDay = 29U;
    }

    return (dt->day >= 1U) && (dt->day <= maxDay);
}

static uint32_t DateTimeToEpoch(const DS3231_DateTime_t *dt)
{
    static const uint16_t daysBeforeMonth[12] =
    {
        0U, 31U, 59U, 90U, 120U, 151U, 181U, 212U, 243U, 273U, 304U, 334U
    };

    if (!IsValidDateTime(dt))
    {
        return 0U;
    }

    uint32_t days = 0U;

    for (uint16_t y = 1970U; y < dt->year; y++)
    {
        days += IsLeapYear(y) ? 366U : 365U;
    }

    days += daysBeforeMonth[dt->month - 1U];

    if ((dt->month > 2U) && IsLeapYear(dt->year))
    {
        days += 1U;
    }

    days += (uint32_t)(dt->day - 1U);

    return (days * 86400UL) +
           ((uint32_t)dt->hours * 3600UL) +
           ((uint32_t)dt->minutes * 60UL) +
           (uint32_t)dt->seconds;
}

static void EpochToDateTime(uint32_t epoch, DS3231_DateTime_t *dt)
{
    uint32_t remSeconds = epoch % 86400UL;
    uint32_t days = epoch / 86400UL;

    dt->hours   = (uint8_t)(remSeconds / 3600UL);
    remSeconds %= 3600UL;
    dt->minutes = (uint8_t)(remSeconds / 60UL);
    dt->seconds = (uint8_t)(remSeconds % 60UL);

    /* 1970-01-01 fue jueves (4) */
    dt->dayOfWeek = (uint8_t)(((days + 4U) % 7U) + 1U);

    uint16_t year = 1970U;
    while (1)
    {
        uint32_t daysInYear = IsLeapYear(year) ? 366U : 365U;
        if (days < daysInYear)
        {
            break;
        }
        days -= daysInYear;
        year++;
    }
    dt->year = year;

    uint8_t month = 0U;
    while (month < 11U)
    {
        uint32_t dim = kDaysInMonth[month];
        if ((month == 1U) && IsLeapYear(year))
        {
            dim++;
        }
        if (days < dim)
        {
            break;
        }
        days -= dim;
        month++;
    }

    dt->month = month + 1U;
    dt->day   = (uint8_t)(days + 1U);
}

static bool SyncFromHardware(void)
{
    DS3231_DateTime_t dt;

    if ((DS3231_GetDateTime(&dt) != DS3231_OK) || !IsValidDateTime(&dt))
    {
        return false;
    }

    baseEpoch = DateTimeToEpoch(&dt);
    baseTickMs = HAL_GetTick();
    lastResyncEpoch = baseEpoch;

    return true;
}

bool RTC_Service_Init(I2C_HandleTypeDef *hi2c)
{
    DS3231_Status_t status = DS3231_Init(hi2c);

    if (status == DS3231_OK)
    {
        timeValid = SyncFromHardware();
        return timeValid;
    }

    if (status == DS3231_OSCILLATOR_STOPPED)
    {
        /* El chip responde, pero perdió la hora (pila nueva/agotada).
         * Se inicializa con fecha base para evitar valores corruptos.
         */
        DS3231_DateTime_t defaultDt = {
            .seconds = 0, .minutes = 0, .hours = 0,
            .dayOfWeek = 1, .day = 1, .month = 1, .year = 2026
        };
        DS3231_SetDateTime(&defaultDt);
        SyncFromHardware();
        timeValid = false; /* Sigue marcada como no ajustada por usuario */
        return false;
    }

    /* Fallo físico en bus I2C: arrancamos contador relativo desde 0 */
    baseEpoch = 0U;
    baseTickMs = HAL_GetTick();
    timeValid = false;
    return false;
}

uint32_t RTC_Service_GetEpoch(void)
{
    uint32_t elapsedSec = (HAL_GetTick() - baseTickMs) / 1000U;
    return baseEpoch + elapsedSec;
}

void RTC_Service_Process(void)
{
    uint32_t currentEpoch = RTC_Service_GetEpoch();

    if ((currentEpoch - lastResyncEpoch) >= RTC_RESYNC_INTERVAL_SEC)
    {
        /* Resincroniza suavemente sin interrumpir el sistema si falla el bus */
        if (!SyncFromHardware())
        {
            lastResyncEpoch = currentEpoch;
        }
    }
}

bool RTC_Service_SetDateTime(const DS3231_DateTime_t *dt)
{
    if (DS3231_SetDateTime(dt) != DS3231_OK)
    {
        return false;
    }

    baseEpoch = DateTimeToEpoch(dt);
    baseTickMs = HAL_GetTick();
    lastResyncEpoch = baseEpoch;
    timeValid = true;

    return true;
}

void RTC_Service_GetDateTime(DS3231_DateTime_t *dt)
{
    if (dt != NULL)
    {
        EpochToDateTime(RTC_Service_GetEpoch(), dt);
    }
}

void RTC_Service_FormatISO(char *buffer, uint16_t maxLen)
{
    DS3231_DateTime_t dt;

    if ((buffer == NULL) || (maxLen < 20U))
    {
        return;
    }

    RTC_Service_GetDateTime(&dt);

    snprintf(buffer, maxLen, "%04u-%02u-%02u %02u:%02u:%02u",
             dt.year, dt.month, dt.day,
             dt.hours, dt.minutes, dt.seconds);
}

bool RTC_Service_IsTimeValid(void)
{
    return timeValid;
}