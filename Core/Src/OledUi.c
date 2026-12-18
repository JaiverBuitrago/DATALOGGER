#include "OledUi.h"

#include "AlarmManager.h"
#include "AppConfig.h"
#include "AppCore.h"
#include "DriverCatalog.h"
#include "PortManager.h"
#include "Ssd1315Oled.h"
#include "UiButtons.h"
#include "data_security.h"
#include "rtc_service.h"
#include "stm32h5xx_hal.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

/* =========================================================
 * Constantes de layout y temporización
 * ========================================================= */

#define OLED_UI_COLS               21U
#define OLED_UI_ROWS               8U
#define OLED_UI_CLOCK_REFRESH_MS   500U
#define OLED_UI_NOTICE_DURATION_MS 1500U
#define OLED_UI_HOME_ITEM_COUNT    3U
#define OLED_UI_CONFIG_ITEM_COUNT  6U
#define OLED_UI_RS232_COUNT        5U
#define OLED_UI_RS485_COUNT        3U
#define OLED_UI_RTC_FIELD_COUNT    6U
#define OLED_UI_ALARM_MAX_ITEMS    16U
#define OLED_UI_ALARM_PAGE_ROWS    6U

typedef enum
{
    OLED_SCREEN_HOME = 0,
    OLED_SCREEN_ALARMS,
    OLED_SCREEN_CONFIG_MENU,
    OLED_SCREEN_RS232_LIST,
    OLED_SCREEN_RS485_LIST,
    OLED_SCREEN_PORT_EDIT,
    OLED_SCREEN_RTC_EDIT,
    OLED_SCREEN_CONFIRM_SAVE,
    OLED_SCREEN_CONFIRM_RESET,
    OLED_SCREEN_NOTICE
} OledScreen_t;

/* =========================================================
 * Estado interno estático (cero asignación dinámica)
 * ========================================================= */

static OledScreen_t s_screen = OLED_SCREEN_HOME;
static OledScreen_t s_editReturnScreen = OLED_SCREEN_CONFIG_MENU;
static uint8_t s_homeMenuIdx = 0U;
static uint8_t s_configMenuIdx = 0U;
static uint8_t s_rs232Idx = 0U;
static uint8_t s_rs485Idx = 0U;

static bool s_forceRedraw = true;
static bool s_uiDirty = false;
static bool s_wasPresent = false;
static uint32_t s_lastClockTick = 0U;

static AppConfig_t s_editCfg;
static PortIndex_t s_selectedPort = PORT_1;
static uint8_t s_editField = 0U;
static bool s_editFieldActive = false;

static DS3231_DateTime_t s_editRtc;
static uint8_t s_rtcField = 0U;
static bool s_rtcFieldActive = false;
static uint8_t s_confirmSaveIdx = 0U;

static char s_noticeTitle[OLED_UI_COLS + 1U];
static char s_noticeMsg[OLED_UI_COLS + 1U];
static uint32_t s_noticeStartTick = 0U;

static char s_renderedLines[OLED_UI_ROWS][OLED_UI_COLS + 1U];
static uint8_t s_renderedInvMask = 0U;

static bool s_lastAcq = false;
static bool s_lastSd = false;
static bool s_lastAlarm = false;
static bool s_lastQueueEmpty = true;
static uint8_t s_lastActivePorts = 0U;
static bool s_lastRtcValid = false;
static uint8_t s_lastAlarmCount = 0U;
static uint32_t s_lastAlarmSig = 0U;

static AlarmListItem_t s_alarmItems[OLED_UI_ALARM_MAX_ITEMS];
static uint8_t s_alarmCount = 0U;
static uint8_t s_alarmScroll = 0U;

/* =========================================================
 * Tablas de puertos por categoría
 * ========================================================= */

static const PortIndex_t s_rs232Ports[OLED_UI_RS232_COUNT] =
{
    PORT_1, PORT_2, PORT_3, PORT_4, PORT_5
};

static const PortIndex_t s_rs485Ports[OLED_UI_RS485_COUNT] =
{
    PORT_485, PORT_485_2, PORT_485_3
};

/* =========================================================
 * Helpers de texto y metadatos
 * ========================================================= */

static void OledUi_CopyTruncated(char *dst, size_t dstSize, const char *src)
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

static void OledUi_PortShortLabel(PortIndex_t port, char *out, size_t outSize)
{
    switch (port)
    {
        case PORT_1:     OledUi_CopyTruncated(out, outSize, "P1");       break;
        case PORT_2:     OledUi_CopyTruncated(out, outSize, "P2");       break;
        case PORT_3:     OledUi_CopyTruncated(out, outSize, "P3");       break;
        case PORT_4:     OledUi_CopyTruncated(out, outSize, "P4");       break;
        case PORT_5:     OledUi_CopyTruncated(out, outSize, "P5");       break;
        case PORT_485:   OledUi_CopyTruncated(out, outSize, "1 device"); break;
        case PORT_485_2: OledUi_CopyTruncated(out, outSize, "2 device"); break;
        case PORT_485_3: OledUi_CopyTruncated(out, outSize, "3 device"); break;
        case PORT_USB:   OledUi_CopyTruncated(out, outSize, "USB");      break;
        case PORT_ETH:   OledUi_CopyTruncated(out, outSize, "ETH");      break;
        default:         OledUi_CopyTruncated(out, outSize, "?");        break;
    }
}

static bool OledUi_PortHasNodeId(const AppPortConfig_t *pc)
{
    if ((pc == NULL) || !pc->active)
    {
        return false;
    }

    const DriverCatalogEntry_t *entry = DriverCatalog_GetEntry(pc->driverId);
    return ((entry != NULL) && ((entry->caps & DRV_CAP_CUSTOM_NODE_ID) != 0U));
}

static void OledUi_GetNodeIdRange(const DriverCatalogEntry_t *entry,
                                  uint16_t *outMin,
                                  uint16_t *outMax)
{
    uint16_t minId = 0U;
    uint16_t maxId = 255U;

    if ((entry != NULL) && (entry->driver != NULL) && (entry->driver->family != NULL))
    {
        if (strcmp(entry->driver->family, "Thermo") == 0)
        {
            minId = 0U;
            maxId = 127U;
        }
        else if (strcmp(entry->driver->family, "API") == 0)
        {
            minId = 1U;
            maxId = 999U;
        }
    }

    if (outMin != NULL)
    {
        *outMin = minId;
    }
    if (outMax != NULL)
    {
        *outMax = maxId;
    }
}

static DriverId_t OledUi_FindFirstCompatibleDriver(PortIndex_t port, PortTransportMode_t mode)
{
    uint16_t count = DriverCatalog_GetCount();
    for (uint16_t i = 0U; i < count; i++)
    {
        const DriverCatalogEntry_t *entry = DriverCatalog_GetByIndex(i);
        if ((entry != NULL) && DriverCatalog_IsCompatible(entry->id, port, mode))
        {
            return entry->id;
        }
    }
    return DRIVER_ID_NONE;
}

static DriverId_t OledUi_NextCompatibleDriver(PortIndex_t port,
                                              PortTransportMode_t mode,
                                              DriverId_t current)
{
    uint16_t count = DriverCatalog_GetCount();
    if (count == 0U)
    {
        return DRIVER_ID_NONE;
    }

    int32_t startIdx = -1;
    for (uint16_t i = 0U; i < count; i++)
    {
        const DriverCatalogEntry_t *entry = DriverCatalog_GetByIndex(i);
        if ((entry != NULL) && (entry->id == current))
        {
            startIdx = (int32_t)i;
            break;
        }
    }

    for (uint16_t step = 1U; step <= count; step++)
    {
        uint16_t idx = (startIdx < 0)
            ? (uint16_t)((step - 1U) % count)
            : (uint16_t)(((uint16_t)startIdx + step) % count);

        const DriverCatalogEntry_t *entry = DriverCatalog_GetByIndex(idx);
        if ((entry != NULL) && DriverCatalog_IsCompatible(entry->id, port, mode))
        {
            return entry->id;
        }
    }

    return current;
}

static void OledUi_EnterScreen(OledScreen_t nextScreen)
{
    s_screen = nextScreen;
    s_editFieldActive = false;
    s_forceRedraw = true;
}

static void OledUi_ShowNotice(const char *title, const char *msg)
{
    OledUi_CopyTruncated(s_noticeTitle, sizeof(s_noticeTitle), title);
    OledUi_CopyTruncated(s_noticeMsg, sizeof(s_noticeMsg), msg);
    s_noticeStartTick = HAL_GetTick();
    OledUi_EnterScreen(OLED_SCREEN_NOTICE);
}

static void OledUi_EnterPortEdit(PortIndex_t port, OledScreen_t returnScreen)
{
    s_selectedPort = port;
    s_editReturnScreen = returnScreen;
    s_editField = 0U;
    s_editFieldActive = false;
    OledUi_EnterScreen(OLED_SCREEN_PORT_EDIT);
}

/* =========================================================
 * Persistencia / Aplicación atómica
 * ========================================================= */

static void OledUi_ExecuteSaveAndApply(void)
{
    if (AppCore_IsAcquisitionActive())
    {
        AppCore_RequestRunState(false);
    }

    AppConfig_t prevCfg = *AppConfig_Get();
    bool ok = true;

    for (uint8_t i = 0U; i < TOTAL_PORTS; i++)
    {
        if (!AppConfig_SetPort((PortIndex_t)i, &s_editCfg.ports[i]))
        {
            ok = false;
            break;
        }
    }

    if (ok)
    {
        ok = AppConfig_SaveToNvm();
    }

    if (!ok)
    {
        *AppConfig_GetMutable() = prevCfg;
        OledUi_ShowNotice("SAVE ERROR", "NVM / CFG FAILED");
        return;
    }

    AppCore_ApplyConfig();
    s_editCfg = *AppConfig_Get();
    OledUi_ShowNotice("CONFIG SAVED", "APPLIED TO PORTS");
}

/* =========================================================
 * Construcción de líneas por pantalla (21x8 sin guía)
 * ========================================================= */

static void OledUi_BuildHomeScreen(char lines[OLED_UI_ROWS][OLED_UI_COLS + 1U],
                                   uint8_t *outInvMask)
{
    char rtcIso[24];
    char sdBuf[8];
    char qBuf[6];

    const bool acq = AppCore_IsAcquisitionActive();
    const bool sdOk = AppCore_IsSdReady();
    const bool alarm = DataSecurity_HasStorageAlarm();
    const bool qEmpty = DataSecurity_IsQueueEmpty();
    const bool rtcValid = RTC_Service_IsTimeValid();
    const uint8_t activePorts = PortManager_GetActivePortCount();
    const uint8_t alarmCount = AlarmManager_GetActiveCount();

    (void)RTC_Service_FormatISO(rtcIso, sizeof(rtcIso));

    char dateStr[11];
    char timeStr[6];
    memcpy(dateStr, rtcIso, 10U);
    dateStr[10] = '\0';
    memcpy(timeStr, &rtcIso[11], 5U);
    timeStr[5] = '\0';

    if (!sdOk)
    {
        OledUi_CopyTruncated(sdBuf, sizeof(sdBuf), "NO");
    }
    else if (alarm)
    {
        OledUi_CopyTruncated(sdBuf, sizeof(sdBuf), "ALARM");
    }
    else
    {
        OledUi_CopyTruncated(sdBuf, sizeof(sdBuf), "OK");
    }

    OledUi_CopyTruncated(qBuf, sizeof(qBuf), qEmpty ? "EMPTY" : "PEND");

    (void)snprintf(lines[0], OLED_UI_COLS + 1U, "DATALOGGER");
    (void)snprintf(lines[1], OLED_UI_COLS + 1U, "%-10s    %c %-5s",
                   dateStr, rtcValid ? ' ' : '*', timeStr);
    lines[2][0] = '\0';
    (void)snprintf(lines[3], OLED_UI_COLS + 1U, "%c State: %s",
                   (s_homeMenuIdx == 0U) ? '>' : ' ',
                   acq ? "RUN" : "STOP");
    (void)snprintf(lines[4], OLED_UI_COLS + 1U, "%c Config Ports",
                   (s_homeMenuIdx == 1U) ? '>' : ' ');
    if (alarmCount == 0U)
    {
        (void)snprintf(lines[5], OLED_UI_COLS + 1U, "%c Alarms: ALM:OK",
                       (s_homeMenuIdx == 2U) ? '>' : ' ');
    }
    else
    {
        (void)snprintf(lines[5], OLED_UI_COLS + 1U, "%c Alarms: [!] ALM:%u",
                       (s_homeMenuIdx == 2U) ? '>' : ' ',
                       (unsigned int)alarmCount);
    }
    (void)snprintf(lines[6], OLED_UI_COLS + 1U, "SD: %-5s  Q: %s", sdBuf, qBuf);
    (void)snprintf(lines[7], OLED_UI_COLS + 1U, "ACTIVE PORTS:  %2u/%2u",
                   (unsigned int)activePorts, (unsigned int)TOTAL_PORTS);

    *outInvMask = 0x01U;
}

static uint32_t OledUi_ComputeAlarmSignature(void)
{
    uint32_t sig = AlarmManager_GetGeneralMask() * 2654435761UL;
    for (uint8_t p = 0U; p < (uint8_t)TOTAL_PORTS; p++)
    {
        const PortAlarmState_t *st = AlarmManager_GetPortState(p);
        if (st != NULL)
        {
            sig ^= ((uint32_t)st->commTimeout << p);
            sig ^= ((uint32_t)st->commErrorType << ((p * 3U) & 0x1FU));
            sig ^= st->sensorMask;
            sig ^= st->rawCode;
            sig = (sig << 5) | (sig >> 27);
        }
    }
    return sig;
}

static void OledUi_BuildAlarmsScreen(char lines[OLED_UI_ROWS][OLED_UI_COLS + 1U],
                                     uint8_t *outInvMask)
{
    s_alarmCount = AlarmManager_BuildList(s_alarmItems, OLED_UI_ALARM_MAX_ITEMS);

    if (s_alarmCount <= OLED_UI_ALARM_PAGE_ROWS)
    {
        s_alarmScroll = 0U;
    }
    else if (s_alarmScroll > (uint8_t)(s_alarmCount - OLED_UI_ALARM_PAGE_ROWS))
    {
        s_alarmScroll = (uint8_t)(s_alarmCount - OLED_UI_ALARM_PAGE_ROWS);
    }

    if (s_alarmCount == 0U)
    {
        (void)snprintf(lines[0], OLED_UI_COLS + 1U, "    ALARMS (00)      ");
        for (uint8_t r = 1U; r <= OLED_UI_ALARM_PAGE_ROWS; r++)
        {
            lines[r][0] = '\0';
        }
        (void)snprintf(lines[3], OLED_UI_COLS + 1U, "  NO ACTIVE ALARMS   ");
    }
    else
    {
        (void)snprintf(lines[0], OLED_UI_COLS + 1U, "  ALARMS (%02u) %2u/%-2u ",
                       (unsigned int)(s_alarmCount % 100U),
                       (unsigned int)((s_alarmScroll + 1U) % 100U),
                       (unsigned int)(s_alarmCount % 100U));

        for (uint8_t r = 0U; r < OLED_UI_ALARM_PAGE_ROWS; r++)
        {
            const uint8_t idx = (uint8_t)(s_alarmScroll + r);
            if (idx < s_alarmCount)
            {
                OledUi_CopyTruncated(lines[r + 1U], OLED_UI_COLS + 1U,
                                     s_alarmItems[idx].label);
            }
            else
            {
                lines[r + 1U][0] = '\0';
            }
        }
    }

    if (s_alarmCount > OLED_UI_ALARM_PAGE_ROWS)
    {
        (void)snprintf(lines[7], OLED_UI_COLS + 1U, "NEXT:Scroll BACK:Exit");
    }
    else
    {
        (void)snprintf(lines[7], OLED_UI_COLS + 1U, "BACK/HOME: Exit      ");
    }

    *outInvMask = 0x01U;
}

static void OledUi_BuildConfigMenuScreen(char lines[OLED_UI_ROWS][OLED_UI_COLS + 1U],
                                         uint8_t *outInvMask)
{
    static const char * const kMenuLabels[OLED_UI_CONFIG_ITEM_COUNT] =
    {
        "RS-232",
        "RS-485",
        "USB",
        "ETH",
        "RTC",
        "[Reset Defaults]"
    };

    (void)snprintf(lines[0], OLED_UI_COLS + 1U, "    CONFIG PORTS     ");
    *outInvMask = 0x01U;

    for (uint8_t i = 0U; i < OLED_UI_CONFIG_ITEM_COUNT; i++)
    {
        uint8_t row = (uint8_t)(i + 1U);
        bool selected = (i == s_configMenuIdx);
        (void)snprintf(lines[row], OLED_UI_COLS + 1U, "%c %s",
                       selected ? '>' : ' ', kMenuLabels[i]);
        if (selected)
        {
            *outInvMask |= (uint8_t)(1U << row);
        }
    }

    for (uint8_t r = (uint8_t)(OLED_UI_CONFIG_ITEM_COUNT + 1U); r < OLED_UI_ROWS; r++)
    {
        lines[r][0] = '\0';
    }
}

static void OledUi_BuildPortGroupScreen(const char *title,
                                        const PortIndex_t *ports,
                                        uint8_t portCount,
                                        uint8_t cursor,
                                        char lines[OLED_UI_ROWS][OLED_UI_COLS + 1U],
                                        uint8_t *outInvMask)
{
    (void)snprintf(lines[0], OLED_UI_COLS + 1U, "%-21s", title);
    *outInvMask = 0x01U;

    for (uint8_t i = 0U; i < portCount; i++)
    {
        uint8_t row = (uint8_t)(i + 1U);
        PortIndex_t p = ports[i];
        const AppPortConfig_t *pc = &s_editCfg.ports[p];
        char label[10];
        const char *drvName = "OFF";

        OledUi_PortShortLabel(p, label, sizeof(label));
        if (pc->active && (pc->driverId != DRIVER_ID_NONE))
        {
            const char *sn = DriverCatalog_GetShortName(pc->driverId);
            if (sn != NULL)
            {
                drvName = sn;
            }
        }

        (void)snprintf(lines[row], OLED_UI_COLS + 1U, "%c%-8.8s:%-11.11s",
                       (i == cursor) ? '>' : ' ', label, drvName);
        if (i == cursor)
        {
            *outInvMask |= (uint8_t)(1U << row);
        }
    }

    for (uint8_t r = (uint8_t)(portCount + 1U); r < OLED_UI_ROWS; r++)
    {
        lines[r][0] = '\0';
    }
}

static void OledUi_BuildPortEditScreen(char lines[OLED_UI_ROWS][OLED_UI_COLS + 1U],
                                       uint8_t *outInvMask)
{
    const AppPortConfig_t *pc = &s_editCfg.ports[s_selectedPort];
    char portLabel[10];
    const char *drvName = "NONE";
    const bool hasNodeId = OledUi_PortHasNodeId(pc);

    OledUi_PortShortLabel(s_selectedPort, portLabel, sizeof(portLabel));
    if (pc->driverId != DRIVER_ID_NONE)
    {
        const char *sn = DriverCatalog_GetShortName(pc->driverId);
        if (sn != NULL)
        {
            drvName = sn;
        }
    }

    (void)snprintf(lines[0], OLED_UI_COLS + 1U, "EDIT %-16s", portLabel);
    *outInvMask = 0x01U;

    lines[1][0] = '\0';

    (void)snprintf(lines[2], OLED_UI_COLS + 1U, "%cState  : %s",
                   (s_editField == 0U) ? '>' : ' ',
                   pc->active ? "ON" : "OFF");

    (void)snprintf(lines[3], OLED_UI_COLS + 1U, "%cSensor :%-12s",
                   (s_editField == 1U) ? (s_editFieldActive ? '*' : '>') : ' ',
                   drvName);

    if (hasNodeId)
    {
        (void)snprintf(lines[4], OLED_UI_COLS + 1U, "%cNodeID : %u",
                       (s_editField == 2U) ? (s_editFieldActive ? '*' : '>') : ' ',
                       (unsigned int)pc->nodeId);
        (void)snprintf(lines[5], OLED_UI_COLS + 1U, "%c[Back]",
                       (s_editField == 3U) ? '>' : ' ');
        lines[6][0] = '\0';
    }
    else
    {
        (void)snprintf(lines[4], OLED_UI_COLS + 1U, "%c[Back]",
                       (s_editField == 2U) ? '>' : ' ');
        lines[5][0] = '\0';
        lines[6][0] = '\0';
    }

    lines[7][0] = '\0';

    if ((s_editField == 1U) && s_editFieldActive)
    {
        *outInvMask |= (uint8_t)(1U << 3U);
    }
    else if (hasNodeId && (s_editField == 2U) && s_editFieldActive)
    {
        *outInvMask |= (uint8_t)(1U << 4U);
    }
}

static uint8_t OledUi_DaysInMonth(uint16_t year, uint8_t month)
{
    static const uint8_t kDays[12] = { 31U, 28U, 31U, 30U, 31U, 30U, 31U, 31U, 30U, 31U, 30U, 31U };
    if ((month < 1U) || (month > 12U))
    {
        return 31U;
    }
    uint8_t d = kDays[month - 1U];
    bool leap = (((year % 4U) == 0U) && (((year % 100U) != 0U) || ((year % 400U) == 0U)));
    if ((month == 2U) && leap)
    {
        d = 29U;
    }
    return d;
}

static void OledUi_EnterRtcEdit(void)
{
    RTC_Service_GetDateTime(&s_editRtc);
    if ((s_editRtc.year < 2020U) || (s_editRtc.year > 2099U))
    {
        s_editRtc.year = 2026U;
    }
    if ((s_editRtc.month < 1U) || (s_editRtc.month > 12U))
    {
        s_editRtc.month = 1U;
    }
    uint8_t maxDay = OledUi_DaysInMonth(s_editRtc.year, s_editRtc.month);
    if ((s_editRtc.day < 1U) || (s_editRtc.day > maxDay))
    {
        s_editRtc.day = 1U;
    }
    if (s_editRtc.hours > 23U)
    {
        s_editRtc.hours = 0U;
    }
    if (s_editRtc.minutes > 59U)
    {
        s_editRtc.minutes = 0U;
    }
    if (s_editRtc.seconds > 59U)
    {
        s_editRtc.seconds = 0U;
    }
    if ((s_editRtc.dayOfWeek < 1U) || (s_editRtc.dayOfWeek > 7U))
    {
        s_editRtc.dayOfWeek = 1U;
    }

    s_rtcField = 0U;
    s_rtcFieldActive = false;
    OledUi_EnterScreen(OLED_SCREEN_RTC_EDIT);
}

static void OledUi_BuildRtcEditScreen(char lines[OLED_UI_ROWS][OLED_UI_COLS + 1U],
                                      uint8_t *outInvMask)
{
    (void)snprintf(lines[0], OLED_UI_COLS + 1U, "     RTC SETUP       ");
    *outInvMask = 0x01U;

    (void)snprintf(lines[1], OLED_UI_COLS + 1U, "%cYear  : %04u",
                   (s_rtcField == 0U) ? (s_rtcFieldActive ? '*' : '>') : ' ',
                   (unsigned int)s_editRtc.year);
    (void)snprintf(lines[2], OLED_UI_COLS + 1U, "%cMonth : %02u",
                   (s_rtcField == 1U) ? (s_rtcFieldActive ? '*' : '>') : ' ',
                   (unsigned int)s_editRtc.month);
    (void)snprintf(lines[3], OLED_UI_COLS + 1U, "%cDay   : %02u",
                   (s_rtcField == 2U) ? (s_rtcFieldActive ? '*' : '>') : ' ',
                   (unsigned int)s_editRtc.day);
    (void)snprintf(lines[4], OLED_UI_COLS + 1U, "%cHour  : %02u",
                   (s_rtcField == 3U) ? (s_rtcFieldActive ? '*' : '>') : ' ',
                   (unsigned int)s_editRtc.hours);
    (void)snprintf(lines[5], OLED_UI_COLS + 1U, "%cMin   : %02u",
                   (s_rtcField == 4U) ? (s_rtcFieldActive ? '*' : '>') : ' ',
                   (unsigned int)s_editRtc.minutes);
    (void)snprintf(lines[6], OLED_UI_COLS + 1U, "%c[Apply]",
                   (s_rtcField == 5U) ? '>' : ' ');
    lines[7][0] = '\0';

    if ((s_rtcField < 5U) && s_rtcFieldActive)
    {
        *outInvMask |= (uint8_t)(1U << (s_rtcField + 1U));
    }
    else if (s_rtcField == 5U)
    {
        *outInvMask |= (uint8_t)(1U << 6U);
    }
}

static bool OledUi_HasUnsavedChanges(void)
{
    return (memcmp(&s_editCfg, AppConfig_Get(), sizeof(AppConfig_t)) != 0);
}

static void OledUi_RequestExitToHome(void)
{
    if (OledUi_HasUnsavedChanges())
    {
        s_confirmSaveIdx = 0U;
        OledUi_EnterScreen(OLED_SCREEN_CONFIRM_SAVE);
    }
    else
    {
        OledUi_EnterScreen(OLED_SCREEN_HOME);
    }
}

static void OledUi_BuildConfirmSaveScreen(char lines[OLED_UI_ROWS][OLED_UI_COLS + 1U],
                                          uint8_t *outInvMask)
{
    (void)snprintf(lines[0], OLED_UI_COLS + 1U, "SAVE CHANGES?");
    lines[1][0] = '\0';
    (void)snprintf(lines[2], OLED_UI_COLS + 1U, "Save and apply port");
    (void)snprintf(lines[3], OLED_UI_COLS + 1U, "changes?");
    lines[4][0] = '\0';
    lines[5][0] = '\0';
    (void)snprintf(lines[6], OLED_UI_COLS + 1U, "%cSAVE       %cDISCARD",
                   (s_confirmSaveIdx == 0U) ? '>' : ' ',
                   (s_confirmSaveIdx == 1U) ? '>' : ' ');
    lines[7][0] = '\0';
    *outInvMask = 0x01U;
}

static void OledUi_BuildConfirmResetScreen(char lines[OLED_UI_ROWS][OLED_UI_COLS + 1U],
                                           uint8_t *outInvMask)
{
    (void)snprintf(lines[0], OLED_UI_COLS + 1U, "   RESET DEFAULTS?   ");
    lines[1][0] = '\0';
    (void)snprintf(lines[2], OLED_UI_COLS + 1U, "Restore factory");
    (void)snprintf(lines[3], OLED_UI_COLS + 1U, "NVM and port cfg?");
    lines[4][0] = '\0';
    (void)snprintf(lines[5], OLED_UI_COLS + 1U, "  OK  : Confirm");
    (void)snprintf(lines[6], OLED_UI_COLS + 1U, "  BACK: Cancel");
    lines[7][0] = '\0';
    *outInvMask = 0x01U;
}

static void OledUi_BuildNoticeScreen(char lines[OLED_UI_ROWS][OLED_UI_COLS + 1U],
                                     uint8_t *outInvMask)
{
    (void)snprintf(lines[0], OLED_UI_COLS + 1U, "%-21s", s_noticeTitle);
    lines[1][0] = '\0';
    lines[2][0] = '\0';
    (void)snprintf(lines[3], OLED_UI_COLS + 1U, "%-21s", s_noticeMsg);
    lines[4][0] = '\0';
    lines[5][0] = '\0';
    lines[6][0] = '\0';
    lines[7][0] = '\0';
    *outInvMask = 0x01U;
}

/* =========================================================
 * Manejo de botones
 * ========================================================= */

static void OledUi_HandleHomeButton(UiButtonId_t btn)
{
    switch (btn)
    {
        case UI_BTN_NEXT:
            s_homeMenuIdx = (uint8_t)((s_homeMenuIdx + 1U) % OLED_UI_HOME_ITEM_COUNT);
            s_uiDirty = true;
            break;

        case UI_BTN_OK:
            if (s_homeMenuIdx == 0U)
            {
                AppCore_RequestRunState(!AppCore_IsAcquisitionActive());
                s_uiDirty = true;
            }
            else if (s_homeMenuIdx == 1U)
            {
                s_editCfg = *AppConfig_Get();
                s_configMenuIdx = 0U;
                OledUi_EnterScreen(OLED_SCREEN_CONFIG_MENU);
            }
            else
            {
                s_alarmScroll = 0U;
                OledUi_EnterScreen(OLED_SCREEN_ALARMS);
            }
            break;

        case UI_BTN_BACK:
        case UI_BTN_HOME:
        default:
            break;
    }
}

static void OledUi_HandleAlarmsButton(UiButtonId_t btn)
{
    switch (btn)
    {
        case UI_BTN_NEXT:
            if (s_alarmCount > OLED_UI_ALARM_PAGE_ROWS)
            {
                if ((uint8_t)(s_alarmScroll + OLED_UI_ALARM_PAGE_ROWS) >= s_alarmCount)
                {
                    s_alarmScroll = 0U;
                }
                else
                {
                    s_alarmScroll++;
                }
                s_uiDirty = true;
            }
            break;

        case UI_BTN_BACK:
        case UI_BTN_HOME:
            OledUi_EnterScreen(OLED_SCREEN_HOME);
            break;

        case UI_BTN_OK:
        default:
            break;
    }
}

static void OledUi_HandleConfigMenuButton(UiButtonId_t btn)
{
    switch (btn)
    {
        case UI_BTN_NEXT:
            s_configMenuIdx = (uint8_t)((s_configMenuIdx + 1U) % OLED_UI_CONFIG_ITEM_COUNT);
            s_uiDirty = true;
            break;

        case UI_BTN_BACK:
            OledUi_RequestExitToHome();
            break;

        case UI_BTN_OK:
            switch (s_configMenuIdx)
            {
                case 0U: /* RS-232 */
                    s_rs232Idx = 0U;
                    OledUi_EnterScreen(OLED_SCREEN_RS232_LIST);
                    break;
                case 1U: /* RS-485 */
                    s_rs485Idx = 0U;
                    OledUi_EnterScreen(OLED_SCREEN_RS485_LIST);
                    break;
                case 2U: /* USB */
                    OledUi_EnterPortEdit(PORT_USB, OLED_SCREEN_CONFIG_MENU);
                    break;
                case 3U: /* ETH */
                    OledUi_EnterPortEdit(PORT_ETH, OLED_SCREEN_CONFIG_MENU);
                    break;
                case 4U: /* RTC */
                    OledUi_EnterRtcEdit();
                    break;
                case 5U: /* Reset Defaults */
                    OledUi_EnterScreen(OLED_SCREEN_CONFIRM_RESET);
                    break;
                default:
                    break;
            }
            break;

        default:
            break;
    }
}

static void OledUi_HandleRs232ListButton(UiButtonId_t btn)
{
    switch (btn)
    {
        case UI_BTN_NEXT:
            s_rs232Idx = (uint8_t)((s_rs232Idx + 1U) % OLED_UI_RS232_COUNT);
            s_uiDirty = true;
            break;

        case UI_BTN_BACK:
            OledUi_EnterScreen(OLED_SCREEN_CONFIG_MENU);
            break;

        case UI_BTN_OK:
            OledUi_EnterPortEdit(s_rs232Ports[s_rs232Idx], OLED_SCREEN_RS232_LIST);
            break;

        default:
            break;
    }
}

static void OledUi_HandleRs485ListButton(UiButtonId_t btn)
{
    switch (btn)
    {
        case UI_BTN_NEXT:
            s_rs485Idx = (uint8_t)((s_rs485Idx + 1U) % OLED_UI_RS485_COUNT);
            s_uiDirty = true;
            break;

        case UI_BTN_BACK:
            OledUi_EnterScreen(OLED_SCREEN_CONFIG_MENU);
            break;

        case UI_BTN_OK:
            OledUi_EnterPortEdit(s_rs485Ports[s_rs485Idx], OLED_SCREEN_RS485_LIST);
            break;

        default:
            break;
    }
}

static void OledUi_HandlePortEditButton(UiButtonId_t btn)
{
    AppPortConfig_t *pc = &s_editCfg.ports[s_selectedPort];
    const bool hasNodeId = OledUi_PortHasNodeId(pc);
    const uint8_t fieldCount = hasNodeId ? 4U : 3U;

    if (s_editField >= fieldCount)
    {
        s_editField = (uint8_t)(fieldCount - 1U);
    }

    if (s_editFieldActive)
    {
        if (btn == UI_BTN_NEXT)
        {
            if (s_editField == 1U)
            {
                DriverId_t nextId = OledUi_NextCompatibleDriver(
                    s_selectedPort, pc->transportMode, pc->driverId);
                if (nextId != pc->driverId)
                {
                    const DriverCatalogEntry_t *entry = DriverCatalog_GetEntry(nextId);
                    pc->driverId = nextId;
                    pc->nodeId = (entry != NULL) ? entry->defaultNodeId : 0U;
                    pc->useCustomNodeId = false;
                }
                s_uiDirty = true;
            }
            else if ((s_editField == 2U) && hasNodeId)
            {
                const DriverCatalogEntry_t *entry = DriverCatalog_GetEntry(pc->driverId);
                uint16_t minId = 0U;
                uint16_t maxId = 255U;
                OledUi_GetNodeIdRange(entry, &minId, &maxId);

                uint16_t curId = pc->nodeId;
                if ((curId < minId) || (curId >= maxId))
                {
                    curId = minId;
                }
                else
                {
                    curId++;
                }

                pc->nodeId = curId;
                pc->useCustomNodeId = (entry != NULL) && (curId != entry->defaultNodeId);
                s_uiDirty = true;
            }
        }
        else if ((btn == UI_BTN_OK) || (btn == UI_BTN_BACK))
        {
            s_editFieldActive = false;
            s_uiDirty = true;
        }
        return;
    }

    switch (btn)
    {
        case UI_BTN_NEXT:
            s_editField = (uint8_t)((s_editField + 1U) % fieldCount);
            s_uiDirty = true;
            break;

        case UI_BTN_BACK:
            OledUi_EnterScreen(s_editReturnScreen);
            break;

        case UI_BTN_OK:
            if (s_editField == 0U)
            {
                pc->active = !pc->active;
                if (pc->active &&
                    ((pc->driverId == DRIVER_ID_NONE) ||
                     !DriverCatalog_IsCompatible(pc->driverId, s_selectedPort, pc->transportMode)))
                {
                    DriverId_t firstId = OledUi_FindFirstCompatibleDriver(
                        s_selectedPort, pc->transportMode);
                    const DriverCatalogEntry_t *entry = DriverCatalog_GetEntry(firstId);
                    pc->driverId = firstId;
                    pc->nodeId = (entry != NULL) ? entry->defaultNodeId : 0U;
                    pc->useCustomNodeId = false;
                }
                s_uiDirty = true;
            }
            else if (s_editField == 1U)
            {
                if (!pc->active)
                {
                    pc->active = true;
                }
                if ((pc->driverId == DRIVER_ID_NONE) ||
                    !DriverCatalog_IsCompatible(pc->driverId, s_selectedPort, pc->transportMode))
                {
                    DriverId_t firstId = OledUi_FindFirstCompatibleDriver(
                        s_selectedPort, pc->transportMode);
                    const DriverCatalogEntry_t *entry = DriverCatalog_GetEntry(firstId);
                    pc->driverId = firstId;
                    pc->nodeId = (entry != NULL) ? entry->defaultNodeId : 0U;
                    pc->useCustomNodeId = false;
                }
                s_editFieldActive = true;
                s_uiDirty = true;
            }
            else if ((s_editField == 2U) && hasNodeId)
            {
                s_editFieldActive = true;
                s_uiDirty = true;
            }
            else
            {
                OledUi_EnterScreen(s_editReturnScreen);
            }
            break;

        default:
            break;
    }
}

static void OledUi_HandleRtcEditButton(UiButtonId_t btn)
{
    if (s_rtcFieldActive)
    {
        if (btn == UI_BTN_NEXT)
        {
            switch (s_rtcField)
            {
                case 0U:
                    s_editRtc.year = (s_editRtc.year >= 2099U) ? 2020U : (uint16_t)(s_editRtc.year + 1U);
                    break;
                case 1U:
                    s_editRtc.month = (s_editRtc.month >= 12U) ? 1U : (uint8_t)(s_editRtc.month + 1U);
                    break;
                case 2U:
                {
                    uint8_t maxDay = OledUi_DaysInMonth(s_editRtc.year, s_editRtc.month);
                    s_editRtc.day = (s_editRtc.day >= maxDay) ? 1U : (uint8_t)(s_editRtc.day + 1U);
                    break;
                }
                case 3U:
                    s_editRtc.hours = (s_editRtc.hours >= 23U) ? 0U : (uint8_t)(s_editRtc.hours + 1U);
                    break;
                case 4U:
                    s_editRtc.minutes = (s_editRtc.minutes >= 59U) ? 0U : (uint8_t)(s_editRtc.minutes + 1U);
                    break;
                default:
                    break;
            }
            uint8_t maxDay = OledUi_DaysInMonth(s_editRtc.year, s_editRtc.month);
            if (s_editRtc.day > maxDay)
            {
                s_editRtc.day = maxDay;
            }
            s_uiDirty = true;
        }
        else if ((btn == UI_BTN_OK) || (btn == UI_BTN_BACK))
        {
            s_rtcFieldActive = false;
            s_uiDirty = true;
        }
        return;
    }

    switch (btn)
    {
        case UI_BTN_NEXT:
            s_rtcField = (uint8_t)((s_rtcField + 1U) % OLED_UI_RTC_FIELD_COUNT);
            s_uiDirty = true;
            break;

        case UI_BTN_BACK:
            OledUi_EnterScreen(OLED_SCREEN_CONFIG_MENU);
            break;

        case UI_BTN_OK:
            if (s_rtcField < 5U)
            {
                s_rtcFieldActive = true;
                s_uiDirty = true;
            }
            else
            {
                s_editRtc.seconds = 0U;
                if (RTC_Service_SetDateTime(&s_editRtc))
                {
                    OledUi_ShowNotice("RTC UPDATED", "TIME APPLIED");
                }
                else
                {
                    OledUi_ShowNotice("RTC ERROR", "I2C WRITE FAILED");
                }
            }
            break;

        default:
            break;
    }
}

static void OledUi_HandleConfirmSaveButton(UiButtonId_t btn)
{
    if (btn == UI_BTN_NEXT)
    {
        s_confirmSaveIdx = (uint8_t)((s_confirmSaveIdx + 1U) % 2U);
        s_uiDirty = true;
    }
    else if (btn == UI_BTN_OK)
    {
        if (s_confirmSaveIdx == 0U)
        {
            OledUi_ExecuteSaveAndApply();
        }
        else
        {
            s_editCfg = *AppConfig_Get();
            OledUi_EnterScreen(OLED_SCREEN_HOME);
        }
    }
    /* BACK y HOME desactivados aquí para evitar descartes accidentales */
}

static void OledUi_HandleConfirmResetButton(UiButtonId_t btn)
{
    if (btn == UI_BTN_OK)
    {
        if (AppCore_IsAcquisitionActive())
        {
            AppCore_RequestRunState(false);
        }

        AppConfig_t prevCfg = *AppConfig_Get();
        if (AppConfig_ResetToDefaultsAndSave())
        {
            AppCore_ApplyConfig();
            s_editCfg = *AppConfig_Get();
            OledUi_ShowNotice("FACTORY RESET", "DEFAULTS RESTORED");
        }
        else
        {
            *AppConfig_GetMutable() = prevCfg;
            OledUi_ShowNotice("RESET ERROR", "NVM WRITE FAILED");
        }
    }
    else if (btn == UI_BTN_BACK)
    {
        OledUi_EnterScreen(OLED_SCREEN_CONFIG_MENU);
    }
}

static void OledUi_HandleButton(UiButtonId_t btn)
{
    if (btn == UI_BTN_HOME)
    {
        if (s_screen == OLED_SCREEN_CONFIRM_SAVE)
        {
            return;
        }
        if (s_screen == OLED_SCREEN_NOTICE)
        {
            OledUi_EnterScreen(OLED_SCREEN_HOME);
            return;
        }
        if (s_screen != OLED_SCREEN_HOME)
        {
            OledUi_RequestExitToHome();
        }
        return;
    }

    switch (s_screen)
    {
        case OLED_SCREEN_HOME:
            OledUi_HandleHomeButton(btn);
            break;
        case OLED_SCREEN_ALARMS:
            OledUi_HandleAlarmsButton(btn);
            break;
        case OLED_SCREEN_CONFIG_MENU:
            OledUi_HandleConfigMenuButton(btn);
            break;
        case OLED_SCREEN_RS232_LIST:
            OledUi_HandleRs232ListButton(btn);
            break;
        case OLED_SCREEN_RS485_LIST:
            OledUi_HandleRs485ListButton(btn);
            break;
        case OLED_SCREEN_PORT_EDIT:
            OledUi_HandlePortEditButton(btn);
            break;
        case OLED_SCREEN_RTC_EDIT:
            OledUi_HandleRtcEditButton(btn);
            break;
        case OLED_SCREEN_CONFIRM_SAVE:
            OledUi_HandleConfirmSaveButton(btn);
            break;
        case OLED_SCREEN_CONFIRM_RESET:
            OledUi_HandleConfirmResetButton(btn);
            break;
        case OLED_SCREEN_NOTICE:
            if ((btn == UI_BTN_OK) || (btn == UI_BTN_BACK))
            {
                OledUi_EnterScreen(OLED_SCREEN_HOME);
            }
            break;
        default:
            OledUi_EnterScreen(OLED_SCREEN_HOME);
            break;
    }
}

/* =========================================================
 * Renderizado diferencial (solo filas modificadas)
 * ========================================================= */

static void OledUi_RenderIfNeeded(bool force)
{
    const uint32_t now = HAL_GetTick();
    bool needEvaluate = force || s_uiDirty;

    if (s_screen == OLED_SCREEN_HOME)
    {
        const bool acq = AppCore_IsAcquisitionActive();
        const bool sdOk = AppCore_IsSdReady();
        const bool alarm = DataSecurity_HasStorageAlarm();
        const bool qEmpty = DataSecurity_IsQueueEmpty();
        const uint8_t activePorts = PortManager_GetActivePortCount();
        const bool rtcValid = RTC_Service_IsTimeValid();
        const uint8_t alarmCount = AlarmManager_GetActiveCount();
        const uint32_t alarmSig = OledUi_ComputeAlarmSignature();

        const bool stateChanged =
            (acq != s_lastAcq) ||
            (sdOk != s_lastSd) ||
            (alarm != s_lastAlarm) ||
            (qEmpty != s_lastQueueEmpty) ||
            (activePorts != s_lastActivePorts) ||
            (rtcValid != s_lastRtcValid) ||
            (alarmCount != s_lastAlarmCount) ||
            (alarmSig != s_lastAlarmSig);

        const bool clockDue =
            ((uint32_t)(now - s_lastClockTick) >= OLED_UI_CLOCK_REFRESH_MS);

        if (stateChanged || clockDue)
        {
            needEvaluate = true;
        }

        if (!needEvaluate)
        {
            return;
        }

        s_lastAcq = acq;
        s_lastSd = sdOk;
        s_lastAlarm = alarm;
        s_lastQueueEmpty = qEmpty;
        s_lastActivePorts = activePorts;
        s_lastRtcValid = rtcValid;
        s_lastAlarmCount = alarmCount;
        s_lastAlarmSig = alarmSig;
        s_lastClockTick = now;
    }
    else if (s_screen == OLED_SCREEN_ALARMS)
    {
        const uint8_t alarmCount = AlarmManager_GetActiveCount();
        const uint32_t alarmSig = OledUi_ComputeAlarmSignature();

        if ((alarmCount != s_lastAlarmCount) || (alarmSig != s_lastAlarmSig))
        {
            needEvaluate = true;
        }

        if (!needEvaluate)
        {
            return;
        }

        s_lastAlarmCount = alarmCount;
        s_lastAlarmSig = alarmSig;
    }
    else if (!needEvaluate)
    {
        return;
    }

    char nextLines[OLED_UI_ROWS][OLED_UI_COLS + 1U];
    uint8_t nextInvMask = 0U;
    memset(nextLines, 0, sizeof(nextLines));

    switch (s_screen)
    {
        case OLED_SCREEN_HOME:
            OledUi_BuildHomeScreen(nextLines, &nextInvMask);
            break;
        case OLED_SCREEN_ALARMS:
            OledUi_BuildAlarmsScreen(nextLines, &nextInvMask);
            break;
        case OLED_SCREEN_CONFIG_MENU:
            OledUi_BuildConfigMenuScreen(nextLines, &nextInvMask);
            break;
        case OLED_SCREEN_RS232_LIST:
            OledUi_BuildPortGroupScreen("       RS-232        ",
                                        s_rs232Ports, OLED_UI_RS232_COUNT,
                                        s_rs232Idx, nextLines, &nextInvMask);
            break;
        case OLED_SCREEN_RS485_LIST:
            OledUi_BuildPortGroupScreen("       RS-485        ",
                                        s_rs485Ports, OLED_UI_RS485_COUNT,
                                        s_rs485Idx, nextLines, &nextInvMask);
            break;
        case OLED_SCREEN_PORT_EDIT:
            OledUi_BuildPortEditScreen(nextLines, &nextInvMask);
            break;
        case OLED_SCREEN_RTC_EDIT:
            OledUi_BuildRtcEditScreen(nextLines, &nextInvMask);
            break;
        case OLED_SCREEN_CONFIRM_SAVE:
            OledUi_BuildConfirmSaveScreen(nextLines, &nextInvMask);
            break;
        case OLED_SCREEN_CONFIRM_RESET:
            OledUi_BuildConfirmResetScreen(nextLines, &nextInvMask);
            break;
        case OLED_SCREEN_NOTICE:
            OledUi_BuildNoticeScreen(nextLines, &nextInvMask);
            break;
        default:
            break;
    }

    if (!force &&
        (nextInvMask == s_renderedInvMask) &&
        (memcmp(nextLines, s_renderedLines, sizeof(nextLines)) == 0))
    {
        s_uiDirty = false;
        return;
    }

    if (force)
    {
        Ssd1315_Clear();
    }

    for (uint8_t row = 0U; row < OLED_UI_ROWS; row++)
    {
        const bool inv = ((nextInvMask & (uint8_t)(1U << row)) != 0U);
        const bool prevInv = ((s_renderedInvMask & (uint8_t)(1U << row)) != 0U);

        if (force ||
            (inv != prevInv) ||
            (strncmp(nextLines[row], s_renderedLines[row], OLED_UI_COLS + 1U) != 0))
        {
            if (!force || inv)
            {
                Ssd1315_FillRect(0U, (uint8_t)(row * 8U), SSD1315_WIDTH, 8U, inv);
            }

            if (nextLines[row][0] != '\0')
            {
                uint8_t x = 0U;
                bool centerRow = ((row == 0U) && (s_screen == OLED_SCREEN_HOME)) ||
                                 ((s_screen == OLED_SCREEN_CONFIRM_SAVE) &&
                                  ((row == 0U) || (row == 2U) || (row == 3U)));
                if (centerRow)
                {
                    uint16_t textW = (uint16_t)strlen(nextLines[row]) * 6U;
                    if (textW < SSD1315_WIDTH)
                    {
                        x = (uint8_t)((SSD1315_WIDTH - textW) / 2U);
                    }
                }
                Ssd1315_DrawText(x, (uint8_t)(row * 8U), nextLines[row], inv);
            }
        }
    }

    memcpy(s_renderedLines, nextLines, sizeof(nextLines));
    s_renderedInvMask = nextInvMask;
    s_forceRedraw = false;
    s_uiDirty = false;
}

/* =========================================================
 * API pública
 * ========================================================= */

void OledUi_Init(void)
{
    s_screen = OLED_SCREEN_HOME;
    s_editReturnScreen = OLED_SCREEN_CONFIG_MENU;
    s_homeMenuIdx = 0U;
    s_configMenuIdx = 0U;
    s_rs232Idx = 0U;
    s_rs485Idx = 0U;
    s_editField = 0U;
    s_editFieldActive = false;
    s_forceRedraw = true;
    s_uiDirty = false;
    s_wasPresent = Ssd1315_IsPresent();
    s_lastClockTick = HAL_GetTick();
    s_lastAlarmCount = 0U;
    s_lastAlarmSig = 0U;
    s_alarmCount = 0U;
    s_alarmScroll = 0U;
    s_editCfg = *AppConfig_Get();
    memset(s_renderedLines, 0, sizeof(s_renderedLines));
    s_renderedInvMask = 0U;

    if (s_wasPresent)
    {
        OledUi_RenderIfNeeded(true);
    }
}

void OledUi_Process(void)
{
    const bool present = Ssd1315_IsPresent();

    /* Drenar siempre la FIFO de botones para evitar saturación sin OLED */
    UiButtonId_t btnEv;
    while ((btnEv = UiButtons_PollEvent()) != UI_BTN_NONE)
    {
        if (present)
        {
            OledUi_HandleButton(btnEv);
        }
    }

    if (!present)
    {
        s_wasPresent = false;
        return;
    }

    if (!s_wasPresent)
    {
        s_wasPresent = true;
        s_forceRedraw = true;
    }

    if ((s_screen == OLED_SCREEN_NOTICE) &&
        ((uint32_t)(HAL_GetTick() - s_noticeStartTick) >= OLED_UI_NOTICE_DURATION_MS))
    {
        OledUi_EnterScreen(OLED_SCREEN_HOME);
    }

    OledUi_RenderIfNeeded(s_forceRedraw);
}
