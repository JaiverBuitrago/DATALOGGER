#include "OledUi.h"

#include "AlarmManager.h"
#include "AppConfig.h"
#include "AppCore.h"
#include "DriverCatalog.h"
#include "EspLinkDispatch.h"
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
#define OLED_UI_CONFIG_ITEM_COUNT  7U
#define OLED_UI_WIRELESS_MENU_COUNT 5U
#define OLED_UI_WIRELESS_REFRESH_MS 1000U
#define OLED_UI_WIRELESS_PAGE_DEVS 2U
#define OLED_UI_RS232_COUNT        5U
#define OLED_UI_RS485_COUNT        3U
#define OLED_UI_RTC_FIELD_COUNT    6U
#define OLED_UI_ALARM_MENU_COUNT   6U
#define OLED_UI_ALARM_PAGE_ROWS    6U
#define OLED_UI_ALARM_DETAIL_MAX   12U
#define OLED_UI_SPLASH_STEP_MS     140U
#define OLED_UI_SPLASH_STEPS       12U

typedef enum
{
    OLED_SCREEN_HOME = 0,
    OLED_SCREEN_SPLASH,
    OLED_SCREEN_ALARMS,
    OLED_SCREEN_ALARM_PORTS,
    OLED_SCREEN_ALARM_DETAIL,
    OLED_SCREEN_CONFIG_MENU,
    OLED_SCREEN_RS232_LIST,
    OLED_SCREEN_RS485_LIST,
    OLED_SCREEN_PORT_EDIT,
    OLED_SCREEN_WIRELESS_MENU,
    OLED_SCREEN_WIRELESS_DEVICES,
    OLED_SCREEN_WIRELESS_DEVICE_DETAIL,
    OLED_SCREEN_RTC_EDIT,
    OLED_SCREEN_CONFIRM_SAVE,
    OLED_SCREEN_CONFIRM_RESET,
    OLED_SCREEN_NOTICE
} OledScreen_t;

typedef enum
{
    ALARM_GRP_SD = 0,
    ALARM_GRP_RTC,
    ALARM_GRP_RS232,
    ALARM_GRP_RS485,
    ALARM_GRP_USB,
    ALARM_GRP_ETH
} AlarmGroupKind_t;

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
static uint8_t s_lastActivePorts = 0U;
static bool s_lastRtcValid = false;
static uint8_t s_lastAlarmCount = 0U;
static uint32_t s_lastAlarmSig = 0U;
static uint8_t s_lastWirelessSig = 0U;

static uint8_t s_alarmMenuIdx = 0U;
static AlarmGroupKind_t s_alarmGroupKind = ALARM_GRP_SD;
static uint8_t s_alarmPortCursor = 0U;
static PortIndex_t s_alarmDetailPort = PORT_1;
static uint8_t s_alarmDetailCount = 0U;
static uint8_t s_alarmDetailScroll = 0U;
static uint8_t s_splashStep = 0U;
static uint32_t s_splashTick = 0U;

static uint8_t s_wirelessMenuIdx = 0U;
static uint8_t s_wirelessDevKind = ESP_WIRELESS_KIND_WIFI;
static uint8_t s_wirelessDevScroll = 0U;
static uint8_t s_wirelessDevCount = 0U;
static uint32_t s_lastWirelessTick = 0U;
static EspWirelessDevice_t s_wirelessDevBuf[ESP_WIRELESS_MAX_DEVICES];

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
        ok = AppConfig_SetWireless(&s_editCfg.wireless);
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

static void OledUi_RenderSplashFrame(uint8_t step)
{
    /* Glifos 5x7 (columnas LSB arriba) para "SIAM" escalados 3x (15x21 px) */
    static const uint8_t kSiamGlyphs[4][5] =
    {
        { 0x46U, 0x49U, 0x49U, 0x49U, 0x31U }, /* S */
        { 0x00U, 0x41U, 0x7FU, 0x41U, 0x00U }, /* I */
        { 0x7EU, 0x11U, 0x11U, 0x11U, 0x7EU }, /* A */
        { 0x7FU, 0x02U, 0x0CU, 0x02U, 0x7FU }  /* M */
    };

    const uint8_t scale = 3U;
    const uint8_t charW = 5U * scale;
    const uint8_t gap = 4U;
    const uint8_t x0 = 28U;
    const uint8_t y0 = 10U;

    Ssd1315_Clear();
    Ssd1315_DrawRect(2U, 2U, 124U, 60U, true);

    const uint8_t lettersToDraw = (step < 4U) ? (uint8_t)(step + 1U) : 4U;
    for (uint8_t g = 0U; g < lettersToDraw; g++)
    {
        const uint8_t gx = (uint8_t)(x0 + g * (charW + gap));
        for (uint8_t col = 0U; col < 5U; col++)
        {
            const uint8_t bits = kSiamGlyphs[g][col];
            for (uint8_t row = 0U; row < 7U; row++)
            {
                if ((bits & (uint8_t)(1U << row)) != 0U)
                {
                    Ssd1315_FillRect((uint8_t)(gx + col * scale),
                                     (uint8_t)(y0 + row * scale),
                                     scale, scale, true);
                }
            }
        }
    }

    if (step >= 4U)
    {
        Ssd1315_DrawText(34U, 36U, "DATALOGGER", false);
    }

    if (step >= 4U)
    {
        const uint8_t barMaxW = 92U;
        const uint8_t barStep = (uint8_t)(step - 4U);
        const uint8_t barTotal = (uint8_t)(OLED_UI_SPLASH_STEPS - 4U);
        uint8_t fillW = (uint8_t)((uint16_t)barStep * barMaxW / barTotal);
        if (fillW > barMaxW)
        {
            fillW = barMaxW;
        }
        Ssd1315_DrawRect(16U, 49U, 96U, 7U, true);
        if (fillW > 0U)
        {
            Ssd1315_FillRect(18U, 51U, fillW, 3U, true);
        }
    }
}

static void OledUi_BuildHomeScreen(char lines[OLED_UI_ROWS][OLED_UI_COLS + 1U],
                                   uint8_t *outInvMask)
{
    char rtcIso[24];

    const bool acq = AppCore_IsAcquisitionActive();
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
        (void)snprintf(lines[5], OLED_UI_COLS + 1U, "%c Alarms: OK",
                       (s_homeMenuIdx == 2U) ? '>' : ' ');
    }
    else
    {
        (void)snprintf(lines[5], OLED_UI_COLS + 1U, "%c Alarms: [!] %u",
                       (s_homeMenuIdx == 2U) ? '>' : ' ',
                       (unsigned int)alarmCount);
    }
    lines[6][0] = '\0';
    (void)snprintf(lines[7], OLED_UI_COLS + 1U, "ACTIVE PORTS:  %2u/%2u",
                   (unsigned int)activePorts, (unsigned int)TOTAL_PORTS);

    *outInvMask = 0x01U;
}

static void OledUi_FormatCenteredTitle(char *dst, size_t dstSize, const char *title)
{
    if ((dst == NULL) || (dstSize < (OLED_UI_COLS + 1U)))
    {
        return;
    }

    memset(dst, ' ', OLED_UI_COLS);
    dst[OLED_UI_COLS] = '\0';

    if (title == NULL)
    {
        return;
    }

    size_t len = strlen(title);
    if (len > OLED_UI_COLS)
    {
        len = OLED_UI_COLS;
    }

    const size_t pad = (OLED_UI_COLS - len) / 2U;
    memcpy(&dst[pad], title, len);
}

static void OledUi_FormatCountBadge(uint8_t count, char outBadge[3])
{
    if (count == 0U)
    {
        outBadge[0] = 'O';
        outBadge[1] = 'K';
        outBadge[2] = '\0';
    }
    else
    {
        const uint8_t capped = (count > 99U) ? 99U : count;
        (void)snprintf(outBadge, 3U, "%02u", (unsigned int)capped);
    }
}

static uint8_t OledUi_CountPortAlarms(PortIndex_t port)
{
    const PortAlarmState_t *st = AlarmManager_GetPortState((uint8_t)port);
    if (st == NULL)
    {
        return 0U;
    }

    uint8_t count = 0U;
    if (st->commTimeout)
    {
        count++;
    }
    if (st->sensorMask != 0U)
    {
        count++;
    }
    return count;
}

static uint8_t OledUi_CountAlarmGroup(AlarmGroupKind_t grp)
{
    const uint32_t gen = AlarmManager_GetGeneralMask();
    uint8_t count = 0U;

    switch (grp)
    {
        case ALARM_GRP_SD:
            if ((gen & (uint32_t)ALM_GEN_SD_MISSING) != 0U) { count++; }
            if ((gen & (uint32_t)ALM_GEN_SD_WRITE_ERR) != 0U) { count++; }
            if ((gen & (uint32_t)ALM_GEN_QUEUE_FULL) != 0U) { count++; }
            if ((gen & (uint32_t)ALM_GEN_QUEUE_HIGH) != 0U) { count++; }
            break;

        case ALARM_GRP_RTC:
            if ((gen & (uint32_t)ALM_GEN_RTC_INVALID) != 0U) { count++; }
            break;

        case ALARM_GRP_RS232:
            for (uint8_t i = 0U; i < OLED_UI_RS232_COUNT; i++)
            {
                count = (uint8_t)(count + OledUi_CountPortAlarms(s_rs232Ports[i]));
            }
            break;

        case ALARM_GRP_RS485:
            for (uint8_t i = 0U; i < OLED_UI_RS485_COUNT; i++)
            {
                count = (uint8_t)(count + OledUi_CountPortAlarms(s_rs485Ports[i]));
            }
            break;

        case ALARM_GRP_USB:
            count = OledUi_CountPortAlarms(PORT_USB);
            break;

        case ALARM_GRP_ETH:
            count = OledUi_CountPortAlarms(PORT_ETH);
            break;

        default:
            break;
    }

    return count;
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
    static const char * const kGroupLabels[OLED_UI_ALARM_MENU_COUNT] =
    {
        "SD:",
        "RTC:",
        "RS-232:",
        "RS-485:",
        "USB:",
        "ETH:"
    };

    OledUi_FormatCenteredTitle(lines[0], OLED_UI_COLS + 1U, "ALARMS");
    *outInvMask = 0x01U;

    for (uint8_t i = 0U; i < OLED_UI_ALARM_MENU_COUNT; i++)
    {
        const uint8_t row = (uint8_t)(i + 1U);
        const bool selected = (i == s_alarmMenuIdx);
        char badge[3];
        OledUi_FormatCountBadge(OledUi_CountAlarmGroup((AlarmGroupKind_t)i), badge);

        (void)snprintf(lines[row], OLED_UI_COLS + 1U, "%c%-17s %2s",
                       selected ? '>' : ' ', kGroupLabels[i], badge);
        if (selected)
        {
            *outInvMask |= (uint8_t)(1U << row);
        }
    }

    lines[7][0] = '\0';
}

static void OledUi_BuildAlarmPortsScreen(char lines[OLED_UI_ROWS][OLED_UI_COLS + 1U],
                                         uint8_t *outInvMask)
{
    const PortIndex_t *ports = (s_alarmGroupKind == ALARM_GRP_RS485)
        ? s_rs485Ports
        : s_rs232Ports;
    const uint8_t portCount = (s_alarmGroupKind == ALARM_GRP_RS485)
        ? OLED_UI_RS485_COUNT
        : OLED_UI_RS232_COUNT;
    const char *title = (s_alarmGroupKind == ALARM_GRP_RS485)
        ? "RS-485"
        : "RS-232";

    if (s_alarmPortCursor >= portCount)
    {
        s_alarmPortCursor = 0U;
    }

    OledUi_FormatCenteredTitle(lines[0], OLED_UI_COLS + 1U, title);
    *outInvMask = 0x01U;

    for (uint8_t i = 0U; i < portCount; i++)
    {
        const uint8_t row = (uint8_t)(i + 1U);
        const bool selected = (i == s_alarmPortCursor);
        char portLabel[10];
        char badge[3];

        OledUi_PortShortLabel(ports[i], portLabel, sizeof(portLabel));
        OledUi_FormatCountBadge(OledUi_CountPortAlarms(ports[i]), badge);

        (void)snprintf(lines[row], OLED_UI_COLS + 1U, "%c%-17s %2s",
                       selected ? '>' : ' ', portLabel, badge);
        if (selected)
        {
            *outInvMask |= (uint8_t)(1U << row);
        }
    }

    for (uint8_t r = (uint8_t)(portCount + 1U); r < OLED_UI_ROWS; r++)
    {
        lines[r][0] = '\0';
    }
}

static void OledUi_AppendDetailLine(char items[OLED_UI_ALARM_DETAIL_MAX][OLED_UI_COLS + 1U],
                                    uint8_t *count,
                                    const char *text)
{
    if ((*count >= OLED_UI_ALARM_DETAIL_MAX) || (text == NULL) || (text[0] == '\0'))
    {
        return;
    }

    OledUi_CopyTruncated(items[*count], OLED_UI_COLS + 1U, text);
    (*count)++;
}

static void OledUi_BuildAlarmDetailScreen(char lines[OLED_UI_ROWS][OLED_UI_COLS + 1U],
                                          uint8_t *outInvMask)
{
    char detailItems[OLED_UI_ALARM_DETAIL_MAX][OLED_UI_COLS + 1U];
    uint8_t count = 0U;
    const char *title = "ALARMS";

    if (s_alarmGroupKind == ALARM_GRP_SD)
    {
        const uint32_t gen = AlarmManager_GetGeneralMask();
        title = "SD ALARMS";
        if ((gen & (uint32_t)ALM_GEN_SD_MISSING) != 0U)
        {
            OledUi_AppendDetailLine(detailItems, &count, "SD MISSING");
        }
        if ((gen & (uint32_t)ALM_GEN_SD_WRITE_ERR) != 0U)
        {
            OledUi_AppendDetailLine(detailItems, &count, "SD WRITE ERROR");
        }
        if ((gen & (uint32_t)ALM_GEN_QUEUE_FULL) != 0U)
        {
            OledUi_AppendDetailLine(detailItems, &count, "CSV QUEUE FULL");
        }
        if ((gen & (uint32_t)ALM_GEN_QUEUE_HIGH) != 0U)
        {
            OledUi_AppendDetailLine(detailItems, &count, "CSV QUEUE HIGH");
        }
    }
    else if (s_alarmGroupKind == ALARM_GRP_RTC)
    {
        const uint32_t gen = AlarmManager_GetGeneralMask();
        title = "RTC ALARMS";
        if ((gen & (uint32_t)ALM_GEN_RTC_INVALID) != 0U)
        {
            OledUi_AppendDetailLine(detailItems, &count, "RTC INVALID TIME");
        }
    }
    else
    {
        const AppConfig_t *cfg = AppConfig_Get();
        const AppPortConfig_t *pc = &cfg->ports[s_alarmDetailPort];
        const PortAlarmState_t *st = AlarmManager_GetPortState((uint8_t)s_alarmDetailPort);

        if (!pc->active)
        {
            title = "PORT OFF";
        }
        else if (pc->driverId != DRIVER_ID_NONE)
        {
            const char *sn = DriverCatalog_GetShortName(pc->driverId);
            title = (sn != NULL) ? sn : "SENSOR";
        }
        else
        {
            title = "NO SENSOR";
        }

        if (st != NULL)
        {
            if (st->commTimeout)
            {
                OledUi_AppendDetailLine(detailItems, &count, "COMM TIMEOUT");
            }
            if (st->sensorMask != 0U)
            {
                if (st->summary[0] != '\0')
                {
                    char tmp[OLED_UI_COLS + 1U];
                    (void)snprintf(tmp, sizeof(tmp), "SENS: %.15s", st->summary);
                    OledUi_AppendDetailLine(detailItems, &count, tmp);
                }
                else
                {
                    OledUi_AppendDetailLine(detailItems, &count, "SENSOR FAULT");
                }

                char codeBuf[OLED_UI_COLS + 1U];
                (void)snprintf(codeBuf, sizeof(codeBuf), "CODE: 0x%08lX",
                               (unsigned long)st->rawCode);
                OledUi_AppendDetailLine(detailItems, &count, codeBuf);
            }
        }
    }

    s_alarmDetailCount = count;
    if (count <= OLED_UI_ALARM_PAGE_ROWS)
    {
        s_alarmDetailScroll = 0U;
    }
    else if (s_alarmDetailScroll > (uint8_t)(count - OLED_UI_ALARM_PAGE_ROWS))
    {
        s_alarmDetailScroll = (uint8_t)(count - OLED_UI_ALARM_PAGE_ROWS);
    }

    OledUi_FormatCenteredTitle(lines[0], OLED_UI_COLS + 1U, title);
    *outInvMask = 0x01U;

    for (uint8_t r = 1U; r < OLED_UI_ROWS; r++)
    {
        lines[r][0] = '\0';
    }

    if (count == 0U)
    {
        (void)snprintf(lines[3], OLED_UI_COLS + 1U, "  NO ACTIVE ALARMS   ");
    }
    else
    {
        for (uint8_t r = 0U; r < OLED_UI_ALARM_PAGE_ROWS; r++)
        {
            const uint8_t idx = (uint8_t)(s_alarmDetailScroll + r);
            if (idx < count)
            {
                OledUi_CopyTruncated(lines[r + 1U], OLED_UI_COLS + 1U, detailItems[idx]);
            }
        }
    }

    if (count > OLED_UI_ALARM_PAGE_ROWS)
    {
        (void)snprintf(lines[7], OLED_UI_COLS + 1U, "NEXT:Scroll BACK:Exit");
    }
    else
    {
        (void)snprintf(lines[7], OLED_UI_COLS + 1U, "BACK:Back  HOME:Home ");
    }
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
        "WIRELESS",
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

static const char *OledUi_WifiModeLabel(uint8_t mode)
{
    switch (mode)
    {
        case WIFI_MODE_AP:     return "AP";
        case WIFI_MODE_STA:    return "STA";
        case WIFI_MODE_AP_STA: return "AP+S";
        default:               return "?";
    }
}

static void OledUi_BuildWirelessMenuScreen(char lines[OLED_UI_ROWS][OLED_UI_COLS + 1U],
                                           uint8_t *outInvMask)
{
    EspWirelessRuntime_t rt;
    EspLinkDispatch_GetWirelessRuntime(&rt);

    /* Keep row 0 title <= 16 chars so x=108..127 stays clear for US-04 icons */
    (void)snprintf(lines[0], OLED_UI_COLS + 1U, "WIRELESS");
    *outInvMask = 0x01U;

    char items[OLED_UI_WIRELESS_MENU_COUNT][OLED_UI_COLS + 1U];
    (void)snprintf(items[0], sizeof(items[0]), "WiFi: %s",
                   s_editCfg.wireless.wifiEnabled ? "ON" : "OFF");
    (void)snprintf(items[1], sizeof(items[1]), "BLE: %s",
                   s_editCfg.wireless.bleEnabled ? "ON" : "OFF");
    (void)snprintf(items[2], sizeof(items[2]), "WiFi Devices (%u)",
                   (unsigned)rt.wifiClients);
    (void)snprintf(items[3], sizeof(items[3]), "BLE Devices (%u)",
                   (unsigned)rt.bleClients);
    (void)snprintf(items[4], sizeof(items[4]), "Mode: %s",
                   OledUi_WifiModeLabel(s_editCfg.wireless.wifiMode));

    for (uint8_t i = 0U; i < OLED_UI_WIRELESS_MENU_COUNT; i++)
    {
        uint8_t row = (uint8_t)(i + 1U);
        bool selected = (i == s_wirelessMenuIdx);
        (void)snprintf(lines[row], OLED_UI_COLS + 1U, "%c %.19s",
                       selected ? '>' : ' ', items[i]);
        if (selected)
        {
            *outInvMask |= (uint8_t)(1U << row);
        }
    }

    if (rt.online)
    {
        (void)snprintf(lines[6], OLED_UI_COLS + 1U, "ESP:ON W:%s B:%s",
                       rt.wifiUp ? "UP" : "--",
                       rt.bleUp ? "UP" : "--");
    }
    else
    {
        (void)snprintf(lines[6], OLED_UI_COLS + 1U, "ESP:OFF");
    }

    (void)snprintf(lines[7], OLED_UI_COLS + 1U, "OK:Edit BACK:Back");
}

static void OledUi_BuildWirelessDevicesScreen(char lines[OLED_UI_ROWS][OLED_UI_COLS + 1U],
                                              uint8_t *outInvMask)
{
    EspWirelessRuntime_t rt;
    EspLinkDispatch_GetWirelessRuntime(&rt);

    s_wirelessDevCount = EspLinkDispatch_GetWirelessDevices(
        s_wirelessDevKind, s_wirelessDevBuf, ESP_WIRELESS_MAX_DEVICES);

    if (s_wirelessDevScroll >= s_wirelessDevCount)
    {
        s_wirelessDevScroll = 0U;
    }

    /* Keep row 0 title <= 16 chars so x=108..127 stays clear for US-04 icons */
    (void)snprintf(lines[0], OLED_UI_COLS + 1U, "%s DEV (%u)",
                   (s_wirelessDevKind == ESP_WIRELESS_KIND_WIFI) ? "WIFI" : "BLE",
                   (unsigned)s_wirelessDevCount);
    *outInvMask = 0x01U;

    for (uint8_t r = 1U; r < OLED_UI_ROWS; r++)
    {
        lines[r][0] = '\0';
    }

    if (s_wirelessDevCount == 0U)
    {
        (void)snprintf(lines[2], OLED_UI_COLS + 1U, "%s",
                       rt.online ? "  No devices found" : "  Link Offline");
        (void)snprintf(lines[7], OLED_UI_COLS + 1U, "BACK:Back  HOME:Home");
        return;
    }

    const uint8_t maxVisible = 6U; /* rows 1..6 */
    uint8_t windowStart = 0U;
    if (s_wirelessDevScroll >= maxVisible)
    {
        windowStart = (uint8_t)(s_wirelessDevScroll - (maxVisible - 1U));
    }

    for (uint8_t slot = 0U; slot < maxVisible; slot++)
    {
        uint8_t idx = (uint8_t)(windowStart + slot);
        if (idx >= s_wirelessDevCount)
        {
            break;
        }
        const EspWirelessDevice_t *dev = &s_wirelessDevBuf[idx];
        uint8_t row = (uint8_t)(1U + slot);
        bool selected = (idx == s_wirelessDevScroll);
        const char idxCh = (char)('1' + (idx % 9U));
        const char *name = (dev->name[0] != '\0') ? dev->name : "Device";

        (void)snprintf(lines[row], OLED_UI_COLS + 1U, "%c%c.%.17s",
                       selected ? '>' : ' ', idxCh, name);
        if (selected)
        {
            *outInvMask |= (uint8_t)(1U << row);
        }
    }

    (void)snprintf(lines[7], OLED_UI_COLS + 1U, "OK:Info BACK:Back");
}

static void OledUi_BuildWirelessDeviceDetailScreen(char lines[OLED_UI_ROWS][OLED_UI_COLS + 1U],
                                                   uint8_t *outInvMask)
{
    EspWirelessRuntime_t rt;
    EspLinkDispatch_GetWirelessRuntime(&rt);

    s_wirelessDevCount = EspLinkDispatch_GetWirelessDevices(
        s_wirelessDevKind, s_wirelessDevBuf, ESP_WIRELESS_MAX_DEVICES);

    /* Keep row 0 title <= 16 chars so x=108..127 stays clear for US-04 icons */
    (void)snprintf(lines[0], OLED_UI_COLS + 1U, "%s DEV %u",
                   (s_wirelessDevKind == ESP_WIRELESS_KIND_WIFI) ? "WIFI" : "BLE",
                   (unsigned)(s_wirelessDevScroll + 1U));
    *outInvMask = 0x01U;

    for (uint8_t r = 1U; r < OLED_UI_ROWS; r++)
    {
        lines[r][0] = '\0';
    }

    if ((s_wirelessDevCount == 0U) || (s_wirelessDevScroll >= s_wirelessDevCount))
    {
        (void)snprintf(lines[2], OLED_UI_COLS + 1U, "%s",
                       rt.online ? "  Device offline" : "  Link Offline");
    }
    else
    {
        const EspWirelessDevice_t *dev = &s_wirelessDevBuf[s_wirelessDevScroll];
        const char *name = (dev->name[0] != '\0') ? dev->name : "Device";

        (void)snprintf(lines[1], OLED_UI_COLS + 1U, "%.21s", name);

        if (s_wirelessDevKind == ESP_WIRELESS_KIND_WIFI)
        {
            (void)snprintf(lines[2], OLED_UI_COLS + 1U, "IP:%u.%u.%u.%u",
                           (unsigned)dev->ip[0], (unsigned)dev->ip[1],
                           (unsigned)dev->ip[2], (unsigned)dev->ip[3]);
            (void)snprintf(lines[3], OLED_UI_COLS + 1U,
                           "MC:%02X:%02X:%02X:%02X:%02X:%02X",
                           (unsigned)dev->mac[0], (unsigned)dev->mac[1],
                           (unsigned)dev->mac[2], (unsigned)dev->mac[3],
                           (unsigned)dev->mac[4], (unsigned)dev->mac[5]);
            (void)snprintf(lines[4], OLED_UI_COLS + 1U, "RSSI:%d dBm",
                           (int)dev->rssi);
        }
        else
        {
            (void)snprintf(lines[2], OLED_UI_COLS + 1U,
                           "MC:%02X:%02X:%02X:%02X:%02X:%02X",
                           (unsigned)dev->mac[0], (unsigned)dev->mac[1],
                           (unsigned)dev->mac[2], (unsigned)dev->mac[3],
                           (unsigned)dev->mac[4], (unsigned)dev->mac[5]);
            (void)snprintf(lines[3], OLED_UI_COLS + 1U, "RSSI:%d dBm",
                           (int)dev->rssi);
        }
    }

    (void)snprintf(lines[7], OLED_UI_COLS + 1U, "BACK:Back  HOME:Home");
}

static bool OledUi_BytesEqual(const uint8_t *a, const uint8_t *b, uint8_t len)
{
    for (uint8_t i = 0U; i < len; i++)
    {
        if (a[i] != b[i])
        {
            return false;
        }
    }
    return true;
}

static bool OledUi_PortConfigEqual(const AppPortConfig_t *a, const AppPortConfig_t *b)
{
    return (a->active == b->active) &&
           (a->driverId == b->driverId) &&
           (a->nodeId == b->nodeId) &&
           (a->useCustomNodeId == b->useCustomNodeId) &&
           (a->transportMode == b->transportMode) &&
           (a->ethEndpoint.remotePort == b->ethEndpoint.remotePort) &&
           (a->ethEndpoint.localPort == b->ethEndpoint.localPort) &&
           OledUi_BytesEqual(a->ethEndpoint.remoteIp,
                             b->ethEndpoint.remoteIp,
                             (uint8_t)sizeof(a->ethEndpoint.remoteIp));
}

static bool OledUi_WirelessConfigEqual(const WirelessConfig_t *a, const WirelessConfig_t *b)
{
    return (a->wifiEnabled == b->wifiEnabled) &&
           (a->wifiMode == b->wifiMode) &&
           (a->bleEnabled == b->bleEnabled) &&
           (strncmp(a->wifiSsid, b->wifiSsid, sizeof(a->wifiSsid)) == 0) &&
           (strncmp(a->wifiPass, b->wifiPass, sizeof(a->wifiPass)) == 0) &&
           (strncmp(a->bleName, b->bleName, sizeof(a->bleName)) == 0);
}

static bool OledUi_HasUnsavedChanges(void)
{
    const AppConfig_t *cur = AppConfig_Get();
    if (cur == NULL)
    {
        return false;
    }

    for (uint8_t i = 0U; i < (uint8_t)TOTAL_PORTS; i++)
    {
        if (!OledUi_PortConfigEqual(&s_editCfg.ports[i], &cur->ports[i]))
        {
            return true;
        }
    }

    if (!OledUi_BytesEqual(s_editCfg.ethNet.ip, cur->ethNet.ip, (uint8_t)sizeof(cur->ethNet.ip)) ||
        !OledUi_BytesEqual(s_editCfg.ethNet.netmask, cur->ethNet.netmask, (uint8_t)sizeof(cur->ethNet.netmask)) ||
        !OledUi_BytesEqual(s_editCfg.ethNet.gateway, cur->ethNet.gateway, (uint8_t)sizeof(cur->ethNet.gateway)) ||
        !OledUi_BytesEqual(s_editCfg.ethNet.mac, cur->ethNet.mac, (uint8_t)sizeof(cur->ethNet.mac)))
    {
        return true;
    }

    if (!OledUi_WirelessConfigEqual(&s_editCfg.wireless, &cur->wireless))
    {
        return true;
    }

    return false;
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
                s_alarmMenuIdx = 0U;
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
            s_alarmMenuIdx = (uint8_t)((s_alarmMenuIdx + 1U) % OLED_UI_ALARM_MENU_COUNT);
            s_uiDirty = true;
            break;

        case UI_BTN_OK:
            s_alarmGroupKind = (AlarmGroupKind_t)s_alarmMenuIdx;
            s_alarmDetailScroll = 0U;
            if ((s_alarmGroupKind == ALARM_GRP_RS232) || (s_alarmGroupKind == ALARM_GRP_RS485))
            {
                s_alarmPortCursor = 0U;
                OledUi_EnterScreen(OLED_SCREEN_ALARM_PORTS);
            }
            else
            {
                if (s_alarmGroupKind == ALARM_GRP_USB)
                {
                    s_alarmDetailPort = PORT_USB;
                }
                else if (s_alarmGroupKind == ALARM_GRP_ETH)
                {
                    s_alarmDetailPort = PORT_ETH;
                }
                OledUi_EnterScreen(OLED_SCREEN_ALARM_DETAIL);
            }
            break;

        case UI_BTN_BACK:
        case UI_BTN_HOME:
            OledUi_EnterScreen(OLED_SCREEN_HOME);
            break;

        default:
            break;
    }
}

static void OledUi_HandleAlarmPortsButton(UiButtonId_t btn)
{
    const uint8_t portCount = (s_alarmGroupKind == ALARM_GRP_RS485)
        ? OLED_UI_RS485_COUNT
        : OLED_UI_RS232_COUNT;
    const PortIndex_t *ports = (s_alarmGroupKind == ALARM_GRP_RS485)
        ? s_rs485Ports
        : s_rs232Ports;

    switch (btn)
    {
        case UI_BTN_NEXT:
            s_alarmPortCursor = (uint8_t)((s_alarmPortCursor + 1U) % portCount);
            s_uiDirty = true;
            break;

        case UI_BTN_OK:
            s_alarmDetailPort = ports[s_alarmPortCursor];
            s_alarmDetailScroll = 0U;
            OledUi_EnterScreen(OLED_SCREEN_ALARM_DETAIL);
            break;

        case UI_BTN_BACK:
            OledUi_EnterScreen(OLED_SCREEN_ALARMS);
            break;

        case UI_BTN_HOME:
            OledUi_EnterScreen(OLED_SCREEN_HOME);
            break;

        default:
            break;
    }
}

static void OledUi_HandleAlarmDetailButton(UiButtonId_t btn)
{
    switch (btn)
    {
        case UI_BTN_NEXT:
            if (s_alarmDetailCount > OLED_UI_ALARM_PAGE_ROWS)
            {
                if ((uint8_t)(s_alarmDetailScroll + OLED_UI_ALARM_PAGE_ROWS) >= s_alarmDetailCount)
                {
                    s_alarmDetailScroll = 0U;
                }
                else
                {
                    s_alarmDetailScroll++;
                }
                s_uiDirty = true;
            }
            break;

        case UI_BTN_BACK:
            if ((s_alarmGroupKind == ALARM_GRP_RS232) || (s_alarmGroupKind == ALARM_GRP_RS485))
            {
                OledUi_EnterScreen(OLED_SCREEN_ALARM_PORTS);
            }
            else
            {
                OledUi_EnterScreen(OLED_SCREEN_ALARMS);
            }
            break;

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
                case 4U: /* WIRELESS */
                    s_wirelessMenuIdx = 0U;
                    s_lastWirelessTick = HAL_GetTick() - OLED_UI_WIRELESS_REFRESH_MS;
                    OledUi_EnterScreen(OLED_SCREEN_WIRELESS_MENU);
                    break;
                case 5U: /* RTC */
                    OledUi_EnterRtcEdit();
                    break;
                case 6U: /* Reset Defaults */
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

static void OledUi_HandleWirelessMenuButton(UiButtonId_t btn)
{
    switch (btn)
    {
        case UI_BTN_NEXT:
            s_wirelessMenuIdx = (uint8_t)((s_wirelessMenuIdx + 1U) % OLED_UI_WIRELESS_MENU_COUNT);
            s_uiDirty = true;
            break;

        case UI_BTN_BACK:
            OledUi_EnterScreen(OLED_SCREEN_CONFIG_MENU);
            break;

        case UI_BTN_HOME:
            OledUi_RequestExitToHome();
            break;

        case UI_BTN_OK:
            switch (s_wirelessMenuIdx)
            {
                case 0U: /* WiFi ON/OFF */
                    s_editCfg.wireless.wifiEnabled = !s_editCfg.wireless.wifiEnabled;
                    s_uiDirty = true;
                    break;
                case 1U: /* BLE ON/OFF */
                    s_editCfg.wireless.bleEnabled = !s_editCfg.wireless.bleEnabled;
                    s_uiDirty = true;
                    break;
                case 2U: /* WiFi Devices */
                    s_wirelessDevKind = ESP_WIRELESS_KIND_WIFI;
                    s_wirelessDevScroll = 0U;
                    s_lastWirelessTick = HAL_GetTick() - OLED_UI_WIRELESS_REFRESH_MS;
                    OledUi_EnterScreen(OLED_SCREEN_WIRELESS_DEVICES);
                    break;
                case 3U: /* BLE Devices */
                    s_wirelessDevKind = ESP_WIRELESS_KIND_BLE;
                    s_wirelessDevScroll = 0U;
                    s_lastWirelessTick = HAL_GetTick() - OLED_UI_WIRELESS_REFRESH_MS;
                    OledUi_EnterScreen(OLED_SCREEN_WIRELESS_DEVICES);
                    break;
                case 4U: /* Mode: AP / STA / AP+S */
                    s_editCfg.wireless.wifiMode =
                        (uint8_t)((s_editCfg.wireless.wifiMode + 1U) % 3U);
                    s_uiDirty = true;
                    break;
                default:
                    break;
            }
            break;

        default:
            break;
    }
}

static void OledUi_HandleWirelessDevicesButton(UiButtonId_t btn)
{
    switch (btn)
    {
        case UI_BTN_NEXT:
            if (s_wirelessDevCount > 1U)
            {
                s_wirelessDevScroll =
                    (uint8_t)((s_wirelessDevScroll + 1U) % s_wirelessDevCount);
                s_uiDirty = true;
            }
            break;

        case UI_BTN_OK:
            if (s_wirelessDevCount > 0U)
            {
                s_lastWirelessTick = HAL_GetTick() - OLED_UI_WIRELESS_REFRESH_MS;
                OledUi_EnterScreen(OLED_SCREEN_WIRELESS_DEVICE_DETAIL);
            }
            break;

        case UI_BTN_BACK:
            OledUi_EnterScreen(OLED_SCREEN_WIRELESS_MENU);
            break;

        case UI_BTN_HOME:
            OledUi_RequestExitToHome();
            break;

        default:
            break;
    }
}

static void OledUi_HandleWirelessDeviceDetailButton(UiButtonId_t btn)
{
    switch (btn)
    {
        case UI_BTN_BACK:
            s_lastWirelessTick = HAL_GetTick() - OLED_UI_WIRELESS_REFRESH_MS;
            OledUi_EnterScreen(OLED_SCREEN_WIRELESS_DEVICES);
            break;

        case UI_BTN_HOME:
            OledUi_RequestExitToHome();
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
    if (s_screen == OLED_SCREEN_SPLASH)
    {
        OledUi_EnterScreen(OLED_SCREEN_HOME);
        return;
    }

    if (btn == UI_BTN_HOME)
    {
        if (s_screen == OLED_SCREEN_CONFIRM_SAVE)
        {
            return;
        }
        if ((s_screen == OLED_SCREEN_NOTICE) ||
            (s_screen == OLED_SCREEN_ALARMS) ||
            (s_screen == OLED_SCREEN_ALARM_PORTS) ||
            (s_screen == OLED_SCREEN_ALARM_DETAIL))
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
        case OLED_SCREEN_ALARM_PORTS:
            OledUi_HandleAlarmPortsButton(btn);
            break;
        case OLED_SCREEN_ALARM_DETAIL:
            OledUi_HandleAlarmDetailButton(btn);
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
        case OLED_SCREEN_WIRELESS_MENU:
            OledUi_HandleWirelessMenuButton(btn);
            break;
        case OLED_SCREEN_WIRELESS_DEVICES:
            OledUi_HandleWirelessDevicesButton(btn);
            break;
        case OLED_SCREEN_WIRELESS_DEVICE_DETAIL:
            OledUi_HandleWirelessDeviceDetailButton(btn);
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
 * Iconos de estado inalámbrico en barra de título (fila 0)
 * ========================================================= */

/* 7x7 WiFi icon (MSB = left pixel, x=119..125, y=0..6) */
static const uint8_t kWifiIcon7x7[7] =
{
    0x3EU, /* .#####. */
    0x41U, /* #.....# */
    0x1CU, /* ..###.. */
    0x22U, /* .#...#. */
    0x08U, /* ...#... */
    0x14U, /* ..#.#.. */
    0x08U, /* ...#... */
};

/* 5x7 Bluetooth rune icon (MSB = left pixel, x=111..115, y=0..6) */
static const uint8_t kBtIcon5x7[7] =
{
    0x04U, /* ..#.. */
    0x06U, /* ..##. */
    0x15U, /* #.#.# */
    0x0EU, /* .###. */
    0x15U, /* #.#.# */
    0x06U, /* ..##. */
    0x04U, /* ..#.. */
};

static uint8_t OledUi_ComputeWirelessSignature(void)
{
    const AppConfig_t *cfg = AppConfig_Get();
    EspWirelessRuntime_t rt;
    EspLinkDispatch_GetWirelessRuntime(&rt);

    uint8_t sig = 0U;
    if (cfg->wireless.wifiEnabled)                { sig |= (1U << 0); }
    if (cfg->wireless.bleEnabled)                 { sig |= (1U << 1); }
    if (rt.wifiUp)                                { sig |= (1U << 2); }
    if (rt.bleUp)                                 { sig |= (1U << 3); }
    if ((rt.wifiClients > 0U) || rt.staConnected) { sig |= (1U << 4); }
    if (rt.bleClients > 0U)                       { sig |= (1U << 5); }
    if (rt.online)                                { sig |= (1U << 6); }
    return sig;
}

static void OledUi_DrawWirelessIcons(bool inverted)
{
    const AppConfig_t *cfg = AppConfig_Get();
    EspWirelessRuntime_t rt;
    EspLinkDispatch_GetWirelessRuntime(&rt);

    const bool fgOn = !inverted;

    if (cfg->wireless.bleEnabled)
    {
        for (uint8_t y = 0U; y < 7U; y++)
        {
            const uint8_t rowBits = kBtIcon5x7[y];
            for (uint8_t x = 0U; x < 5U; x++)
            {
                if ((rowBits & (uint8_t)(1U << (4U - x))) != 0U)
                {
                    Ssd1315_DrawPixel((uint8_t)(111U + x), y, fgOn);
                }
            }
        }
    }

    if (cfg->wireless.wifiEnabled)
    {
        const bool wifiConnected = (rt.online && rt.wifiUp &&
                                    ((rt.wifiClients > 0U) || rt.staConnected));
        for (uint8_t y = 0U; y < 7U; y++)
        {
            const uint8_t rowBits = kWifiIcon7x7[y];
            for (uint8_t x = 0U; x < 7U; x++)
            {
                if ((rowBits & (uint8_t)(1U << (6U - x))) != 0U)
                {
                    Ssd1315_DrawPixel((uint8_t)(119U + x), y, fgOn);
                }
            }
        }
        if (wifiConnected)
        {
            Ssd1315_DrawPixel(122U, 5U, fgOn);
        }
    }
}

/* =========================================================
 * Renderizado diferencial (solo filas modificadas)
 * ========================================================= */

static void OledUi_RenderIfNeeded(bool force)
{
    if (s_screen == OLED_SCREEN_SPLASH)
    {
        return;
    }

    const uint32_t now = HAL_GetTick();
    const uint8_t wirelessSig = OledUi_ComputeWirelessSignature();
    const bool wirelessSigChanged = (wirelessSig != s_lastWirelessSig);
    bool needEvaluate = force || s_uiDirty || wirelessSigChanged;

    if (s_screen == OLED_SCREEN_HOME)
    {
        const bool acq = AppCore_IsAcquisitionActive();
        const uint8_t activePorts = PortManager_GetActivePortCount();
        const bool rtcValid = RTC_Service_IsTimeValid();
        const uint8_t alarmCount = AlarmManager_GetActiveCount();
        const uint32_t alarmSig = OledUi_ComputeAlarmSignature();

        const bool stateChanged =
            (acq != s_lastAcq) ||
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
        s_lastActivePorts = activePorts;
        s_lastRtcValid = rtcValid;
        s_lastAlarmCount = alarmCount;
        s_lastAlarmSig = alarmSig;
        s_lastClockTick = now;
    }
    else if ((s_screen == OLED_SCREEN_ALARMS) ||
             (s_screen == OLED_SCREEN_ALARM_PORTS) ||
             (s_screen == OLED_SCREEN_ALARM_DETAIL))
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
    else if ((s_screen == OLED_SCREEN_WIRELESS_MENU) ||
             (s_screen == OLED_SCREEN_WIRELESS_DEVICES) ||
             (s_screen == OLED_SCREEN_WIRELESS_DEVICE_DETAIL))
    {
        if ((uint32_t)(now - s_lastWirelessTick) >= OLED_UI_WIRELESS_REFRESH_MS)
        {
            s_lastWirelessTick = now;
            needEvaluate = true;
        }

        if (!needEvaluate)
        {
            return;
        }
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
        case OLED_SCREEN_ALARM_PORTS:
            OledUi_BuildAlarmPortsScreen(nextLines, &nextInvMask);
            break;
        case OLED_SCREEN_ALARM_DETAIL:
            OledUi_BuildAlarmDetailScreen(nextLines, &nextInvMask);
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
        case OLED_SCREEN_WIRELESS_MENU:
            OledUi_BuildWirelessMenuScreen(nextLines, &nextInvMask);
            break;
        case OLED_SCREEN_WIRELESS_DEVICES:
            OledUi_BuildWirelessDevicesScreen(nextLines, &nextInvMask);
            break;
        case OLED_SCREEN_WIRELESS_DEVICE_DETAIL:
            OledUi_BuildWirelessDeviceDetailScreen(nextLines, &nextInvMask);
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
        !wirelessSigChanged &&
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

    bool row0Redrawn = false;
    for (uint8_t row = 0U; row < OLED_UI_ROWS; row++)
    {
        const bool inv = ((nextInvMask & (uint8_t)(1U << row)) != 0U);
        const bool prevInv = ((s_renderedInvMask & (uint8_t)(1U << row)) != 0U);

        if (force ||
            (inv != prevInv) ||
            (strncmp(nextLines[row], s_renderedLines[row], OLED_UI_COLS + 1U) != 0))
        {
            if (row == 0U)
            {
                row0Redrawn = true;
            }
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

    if (force || row0Redrawn || wirelessSigChanged)
    {
        const bool row0Inv = ((nextInvMask & 1U) != 0U);
        if (!force && !row0Redrawn && wirelessSigChanged)
        {
            Ssd1315_FillRect(108U, 0U, (uint8_t)(SSD1315_WIDTH - 108U), 8U, row0Inv);
        }
        OledUi_DrawWirelessIcons(row0Inv);
    }

    memcpy(s_renderedLines, nextLines, sizeof(nextLines));
    s_renderedInvMask = nextInvMask;
    s_lastWirelessSig = wirelessSig;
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
    s_lastWirelessSig = 0U;
    s_alarmMenuIdx = 0U;
    s_alarmGroupKind = ALARM_GRP_SD;
    s_alarmPortCursor = 0U;
    s_alarmDetailPort = PORT_1;
    s_alarmDetailCount = 0U;
    s_alarmDetailScroll = 0U;
    s_splashStep = 0U;
    s_splashTick = HAL_GetTick();
    s_editCfg = *AppConfig_Get();
    memset(s_renderedLines, 0, sizeof(s_renderedLines));
    s_renderedInvMask = 0U;

    if (s_wasPresent)
    {
        s_screen = OLED_SCREEN_SPLASH;
        OledUi_RenderSplashFrame(0U);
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

    if (s_screen == OLED_SCREEN_SPLASH)
    {
        const uint32_t now = HAL_GetTick();
        if ((uint32_t)(now - s_splashTick) >= OLED_UI_SPLASH_STEP_MS)
        {
            s_splashTick = now;
            s_splashStep++;
            if (s_splashStep >= OLED_UI_SPLASH_STEPS)
            {
                OledUi_EnterScreen(OLED_SCREEN_HOME);
            }
            else
            {
                OledUi_RenderSplashFrame(s_splashStep);
            }
        }
        return;
    }

    if ((s_screen == OLED_SCREEN_NOTICE) &&
        ((uint32_t)(HAL_GetTick() - s_noticeStartTick) >= OLED_UI_NOTICE_DURATION_MS))
    {
        OledUi_EnterScreen(OLED_SCREEN_HOME);
    }

    OledUi_RenderIfNeeded(s_forceRedraw);
}
