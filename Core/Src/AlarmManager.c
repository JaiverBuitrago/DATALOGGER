#include "AlarmManager.h"

#include "stm32h5xx_hal.h"
#include "AppCore.h"
#include "data_security.h"
#include "rtc_service.h"

#include <stdio.h>
#include <string.h>

/* =========================================================
 * Estado interno estático (sin asignación dinámica)
 * ========================================================= */

typedef struct
{
    AlarmGenBit_t bit;
    const char *label;
} AlarmGenDesc_t;

static const AlarmGenDesc_t s_genDescs[] =
{
    { ALM_GEN_SD_MISSING,   "SYS: SD MISSING"   },
    { ALM_GEN_SD_WRITE_ERR, "SYS: SD WRITE ERR" },
    { ALM_GEN_QUEUE_FULL,   "SYS: QUEUE FULL"   },
    { ALM_GEN_RTC_INVALID,  "SYS: RTC INVALID"  },
    { ALM_GEN_QUEUE_HIGH,   "SYS: QUEUE HIGH"   }
};

static uint32_t s_generalMask = 0U;
static PortAlarmState_t s_portAlarms[TOTAL_PORTS];

static bool AlarmManager_IsPortInAlarm(const PortAlarmState_t *st)
{
    if (st == NULL)
    {
        return false;
    }

    return (st->commTimeout || (st->sensorMask != 0U));
}

static void AlarmManager_CopySummary(char *dst, size_t dstSize, const char *src)
{
    if ((dst == NULL) || (dstSize == 0U))
    {
        return;
    }

    if (src == NULL)
    {
        dst[0] = '\0';
        return;
    }

    size_t i = 0U;
    while ((i + 1U < dstSize) && (src[i] != '\0'))
    {
        dst[i] = src[i];
        i++;
    }
    dst[i] = '\0';
}

static void AlarmManager_FormatPortLabel(uint8_t port,
                                         const PortAlarmState_t *st,
                                         char *outLabel,
                                         size_t outSize)
{
    if ((outLabel == NULL) || (outSize == 0U) || (st == NULL))
    {
        return;
    }

    const unsigned int portNum = (unsigned int)port + 1U;

    if (st->commTimeout)
    {
        if (st->commErrorType != 0U)
        {
            (void)snprintf(outLabel, outSize, "P%u: COMM ERR %u",
                           portNum, (unsigned int)st->commErrorType);
        }
        else
        {
            (void)snprintf(outLabel, outSize, "P%u: COMM TIMEOUT", portNum);
        }
    }
    else if (st->summary[0] != '\0')
    {
        (void)snprintf(outLabel, outSize, "P%u: %.16s", portNum, st->summary);
    }
    else
    {
        (void)snprintf(outLabel, outSize, "P%u: ALM 0x%08lX",
                       portNum, (unsigned long)st->sensorMask);
    }
}

/* =========================================================
 * API pública
 * ========================================================= */

void AlarmManager_Init(void)
{
    AlarmManager_ClearAll();
    AlarmManager_Process();
}

void AlarmManager_ClearAll(void)
{
    s_generalMask = 0U;
    (void)memset(s_portAlarms, 0, sizeof(s_portAlarms));
}

void AlarmManager_ClearPort(uint8_t port)
{
    if ((uint32_t)port >= TOTAL_PORTS)
    {
        return;
    }

    (void)memset(&s_portAlarms[port], 0, sizeof(s_portAlarms[port]));
}

void AlarmManager_Process(void)
{
    uint32_t mask = 0U;

    if (!AppCore_IsSdReady() || !DataSecurity_GetStatus().sd_ready)
    {
        mask |= (uint32_t)ALM_GEN_SD_MISSING;
    }

    if (DataSecurity_HasStorageAlarm())
    {
        mask |= (uint32_t)ALM_GEN_SD_WRITE_ERR;
    }

    if (DataSecurity_IsQueueFull())
    {
        mask |= (uint32_t)ALM_GEN_QUEUE_FULL;
    }
    else if (DataSecurity_IsQueueHigh())
    {
        mask |= (uint32_t)ALM_GEN_QUEUE_HIGH;
    }

    if (!RTC_Service_IsTimeValid())
    {
        mask |= (uint32_t)ALM_GEN_RTC_INVALID;
    }

    s_generalMask = mask;
}

void AlarmManager_ReportCommOk(uint8_t port)
{
    if ((uint32_t)port >= TOTAL_PORTS)
    {
        return;
    }

    s_portAlarms[port].commTimeout = false;
    s_portAlarms[port].commErrorType = 0U;
    s_portAlarms[port].lastUpdateTick = HAL_GetTick();
}

void AlarmManager_ReportCommError(uint8_t port, uint8_t errorType)
{
    if ((uint32_t)port >= TOTAL_PORTS)
    {
        return;
    }

    s_portAlarms[port].commTimeout = true;
    s_portAlarms[port].commErrorType = errorType;
    s_portAlarms[port].lastUpdateTick = HAL_GetTick();
}

void AlarmManager_ReportSensorStatus(uint8_t port,
                                     uint32_t sensorMask,
                                     uint32_t rawCode,
                                     const char *summary)
{
    if ((uint32_t)port >= TOTAL_PORTS)
    {
        return;
    }

    s_portAlarms[port].sensorMask = sensorMask;
    s_portAlarms[port].rawCode = rawCode;
    AlarmManager_CopySummary(s_portAlarms[port].summary,
                             sizeof(s_portAlarms[port].summary),
                             summary);
    s_portAlarms[port].lastUpdateTick = HAL_GetTick();
}

uint32_t AlarmManager_GetGeneralMask(void)
{
    return s_generalMask;
}

const PortAlarmState_t *AlarmManager_GetPortState(uint8_t port)
{
    if ((uint32_t)port >= TOTAL_PORTS)
    {
        return NULL;
    }

    return &s_portAlarms[port];
}

uint8_t AlarmManager_GetActiveCount(void)
{
    uint8_t count = 0U;
    const size_t genCount = sizeof(s_genDescs) / sizeof(s_genDescs[0]);

    for (size_t i = 0U; i < genCount; i++)
    {
        if ((s_generalMask & (uint32_t)s_genDescs[i].bit) != 0U)
        {
            count++;
        }
    }

    for (uint8_t p = 0U; p < TOTAL_PORTS; p++)
    {
        if (AlarmManager_IsPortInAlarm(&s_portAlarms[p]))
        {
            count++;
        }
    }

    return count;
}

uint8_t AlarmManager_BuildList(AlarmListItem_t *outItems, uint8_t maxItems)
{
    if ((outItems == NULL) || (maxItems == 0U))
    {
        return 0U;
    }

    uint8_t count = 0U;
    const size_t genCount = sizeof(s_genDescs) / sizeof(s_genDescs[0]);

    for (size_t i = 0U; (i < genCount) && (count < maxItems); i++)
    {
        if ((s_generalMask & (uint32_t)s_genDescs[i].bit) != 0U)
        {
            outItems[count].isGeneral = true;
            outItems[count].port = PORT_NONE;
            AlarmManager_CopySummary(outItems[count].label,
                                     sizeof(outItems[count].label),
                                     s_genDescs[i].label);
            count++;
        }
    }

    for (uint8_t p = 0U; (p < TOTAL_PORTS) && (count < maxItems); p++)
    {
        if (AlarmManager_IsPortInAlarm(&s_portAlarms[p]))
        {
            outItems[count].isGeneral = false;
            outItems[count].port = p;
            AlarmManager_FormatPortLabel(p,
                                         &s_portAlarms[p],
                                         outItems[count].label,
                                         sizeof(outItems[count].label));
            count++;
        }
    }

    return count;
}
