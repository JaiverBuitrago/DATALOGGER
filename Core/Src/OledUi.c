#include "OledUi.h"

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

#define OLED_UI_COLS              21U
#define OLED_UI_ROWS              8U
#define OLED_UI_CLOCK_REFRESH_MS  500U
#define OLED_UI_NOTICE_DURATION_MS 1500U
#define OLED_UI_HOME_ITEM_COUNT   2U
#define OLED_UI_LIST_VISIBLE_ROWS 6U
#define OLED_UI_PORT_LIST_ACTIONS 3U
#define OLED_UI_PORT_LIST_COUNT   (TOTAL_PORTS + OLED_UI_PORT_LIST_ACTIONS)

typedef enum
{
    OLED_SCREEN_HOME = 0,
    OLED_SCREEN_PORT_LIST,
    OLED_SCREEN_PORT_EDIT,
    OLED_SCREEN_CONFIRM_RESET,
    OLED_SCREEN_NOTICE
} OledScreen_t;

/* =========================================================
 * Estado interno estático (cero asignación dinámica)
 * ========================================================= */

static OledScreen_t s_screen = OLED_SCREEN_HOME;
static uint8_t s_homeMenuIdx = 0U;
static bool s_forceRedraw = true;
static bool s_uiDirty = false;
static bool s_wasPresent = false;
static uint32_t s_lastClockTick = 0U;

static AppConfig_t s_editCfg;
static uint8_t s_portListCursor = 0U;
static uint8_t s_portListScroll = 0U;
static PortIndex_t s_selectedPort = PORT_1;
static uint8_t s_editField = 0U;
static bool s_editFieldActive = false;

static char s_noticeTitle[OLED_UI_COLS + 1U];
static char s_noticeMsg[OLED_UI_COLS + 1U];
static uint32_t s_noticeStartTick = 0U;

static char s_renderedLines[OLED_UI_ROWS][OLED_UI_COLS + 1U];
static uint8_t s_renderedInvMask = 0U;

static bool s_lastAcq = false;
static bool s_lastSdReady = false;
static bool s_lastSdAlarm = false;
static bool s_lastQueueEmpty = false;
static uint8_t s_lastActivePorts = 0U;
static bool s_lastRtcValid = false;

/* =========================================================
 * Helpers internos
 * ========================================================= */

static void OledUi_CopyTruncated(char *dst, const char *src)
{
    size_t i = 0U;
    while ((i < OLED_UI_COLS) && (src[i] != '\0'))
    {
        dst[i] = src[i];
        i++;
    }
    dst[i] = '\0';
}

static void OledUi_BuildHomeScreen(
    char lines[OLED_UI_ROWS][OLED_UI_COLS + 1U],
    uint8_t *invMask,
    bool acq,
    bool sdReady,
    bool sdAlarm,
    bool queueEmpty,
    uint8_t activePorts,
    bool rtcValid)
{
    char tmp[36];
    char rtcBuf[24];

    memset(lines, 0, OLED_UI_ROWS * (OLED_UI_COLS + 1U));
    *invMask = 0U;

    /* Línea 0 (y=0, invertida): estado global */
    snprintf(tmp, sizeof(tmp), "%-21s", acq ? "DATALOGGER [RUN]" : "DATALOGGER [PAUSE]");
    OledUi_CopyTruncated(lines[0], tmp);
    *invMask |= (uint8_t)(1U << 0U);

    /* Línea 1 (y=8): fecha/hora DS3231 (19 chars + '*' si no válida) */
    RTC_Service_FormatISO(rtcBuf, (uint16_t)sizeof(rtcBuf));
    snprintf(tmp, sizeof(tmp), "%.19s%s", rtcBuf, rtcValid ? "" : "*");
    OledUi_CopyTruncated(lines[1], tmp);

    /* Línea 2 (y=16): estado SD y cola */
    const char *sdStr = sdAlarm ? "ALARM" : (sdReady ? "OK" : "NO");
    const char *qStr = queueEmpty ? "EMPTY" : "PEND";
    snprintf(tmp, sizeof(tmp), "SD:%-5s Q:%s", sdStr, qStr);
    OledUi_CopyTruncated(lines[2], tmp);

    /* Línea 3 (y=24): puertos activos */
    snprintf(tmp, sizeof(tmp), "Puertos act: %u/%u",
             (unsigned int)activePorts,
             (unsigned int)TOTAL_PORTS);
    OledUi_CopyTruncated(lines[3], tmp);

    /* Línea 4 (y=32): separador vacío */
    lines[4][0] = '\0';

    /* Línea 5 (y=40): opción 0 - Config Puertos */
    snprintf(tmp, sizeof(tmp), "%-21s",
             (s_homeMenuIdx == 0U) ? "> Config Puertos" : "  Config Puertos");
    OledUi_CopyTruncated(lines[5], tmp);
    if (s_homeMenuIdx == 0U)
    {
        *invMask |= (uint8_t)(1U << 5U);
    }

    /* Línea 6 (y=48): opción 1 - Iniciar/Pausar Adq */
    const char *acqLabel = acq ? "Pausar Adq" : "Iniciar Adq";
    snprintf(tmp, sizeof(tmp), "%s %-19s",
             (s_homeMenuIdx == 1U) ? ">" : " ",
             acqLabel);
    OledUi_CopyTruncated(lines[6], tmp);
    if (s_homeMenuIdx == 1U)
    {
        *invMask |= (uint8_t)(1U << 6U);
    }

    /* Línea 7 (y=56): ayuda de navegación */
    OledUi_CopyTruncated(lines[7], "OK:Sel  UP/DN:Mover");
}

static const char *OledUi_PortName(PortIndex_t port)
{
    switch (port)
    {
        case PORT_1:     return "P1";
        case PORT_2:     return "P2";
        case PORT_3:     return "P3";
        case PORT_4:     return "P4";
        case PORT_5:     return "P5";
        case PORT_485:   return "485_1";
        case PORT_485_2: return "485_2";
        case PORT_485_3: return "485_3";
        case PORT_USB:   return "USB";
        case PORT_ETH:   return "ETH";
        default:         return "?";
    }
}

static bool OledUi_PortHasNodeId(
    const AppPortConfig_t *pc,
    const DriverCatalogEntry_t **outEntry)
{
    const DriverCatalogEntry_t *entry = DriverCatalog_GetEntry(pc->driverId);
    if (outEntry != NULL)
    {
        *outEntry = entry;
    }
    return (entry != NULL) && ((entry->caps & DRV_CAP_CUSTOM_NODE_ID) != 0U);
}

static void OledUi_GetNodeIdRange(
    const DriverCatalogEntry_t *entry,
    uint16_t *minId,
    uint16_t *maxId)
{
    if ((entry != NULL) && (entry->driver != NULL) && (entry->driver->family != NULL))
    {
        if (strcmp(entry->driver->family, "Thermo") == 0)
        {
            *minId = 0U;
            *maxId = 127U;
            return;
        }
        if (strcmp(entry->driver->family, "API") == 0)
        {
            *minId = 1U;
            *maxId = 999U;
            return;
        }
    }

    *minId = 0U;
    *maxId = 255U;
}

static DriverId_t OledUi_FindFirstCompatibleDriver(
    PortIndex_t port,
    PortTransportMode_t mode)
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

static DriverId_t OledUi_CycleCompatibleDriver(
    DriverId_t currentId,
    PortIndex_t port,
    PortTransportMode_t mode,
    int8_t dir)
{
    uint16_t count = DriverCatalog_GetCount();
    if (count == 0U)
    {
        return currentId;
    }

    int32_t startIdx = -1;
    for (uint16_t i = 0U; i < count; i++)
    {
        const DriverCatalogEntry_t *entry = DriverCatalog_GetByIndex(i);
        if ((entry != NULL) && (entry->id == currentId))
        {
            startIdx = (int32_t)i;
            break;
        }
    }

    if (startIdx < 0)
    {
        startIdx = (dir >= 0) ? -1 : 0;
    }

    for (uint16_t step = 1U; step <= count; step++)
    {
        int32_t idx = startIdx + ((dir >= 0) ? (int32_t)step : -(int32_t)step);
        idx = ((idx % (int32_t)count) + (int32_t)count) % (int32_t)count;

        const DriverCatalogEntry_t *entry = DriverCatalog_GetByIndex((uint16_t)idx);
        if ((entry != NULL) && DriverCatalog_IsCompatible(entry->id, port, mode))
        {
            return entry->id;
        }
    }

    return currentId;
}

static void OledUi_AdjustPortListScroll(void)
{
    if (s_portListCursor < s_portListScroll)
    {
        s_portListScroll = s_portListCursor;
    }
    else if (s_portListCursor >= (uint8_t)(s_portListScroll + OLED_UI_LIST_VISIBLE_ROWS))
    {
        s_portListScroll = (uint8_t)(s_portListCursor - OLED_UI_LIST_VISIBLE_ROWS + 1U);
    }
}

static void OledUi_BuildPortListScreen(
    char lines[OLED_UI_ROWS][OLED_UI_COLS + 1U],
    uint8_t *invMask)
{
    char tmp[36];

    memset(lines, 0, OLED_UI_ROWS * (OLED_UI_COLS + 1U));
    *invMask = 0U;

    snprintf(tmp, sizeof(tmp), "%-21s", "CONFIG PUERTOS");
    OledUi_CopyTruncated(lines[0], tmp);
    *invMask |= (uint8_t)(1U << 0U);

    for (uint8_t i = 0U; i < OLED_UI_LIST_VISIBLE_ROWS; i++)
    {
        uint8_t itemIdx = (uint8_t)(s_portListScroll + i);
        if (itemIdx >= OLED_UI_PORT_LIST_COUNT)
        {
            break;
        }

        bool selected = (itemIdx == s_portListCursor);
        char prefix = selected ? '>' : ' ';

        if (itemIdx < TOTAL_PORTS)
        {
            const AppPortConfig_t *pc = &s_editCfg.ports[itemIdx];
            const char *pName = OledUi_PortName((PortIndex_t)itemIdx);
            const char *val = "OFF";
            if (pc->active)
            {
                const char *dName = DriverCatalog_GetShortName(pc->driverId);
                val = (dName != NULL) ? dName : "NONE";
            }
            snprintf(tmp, sizeof(tmp), "%c%-5s:%-14.14s", prefix, pName, val);
        }
        else
        {
            const char *actionLabel = "[Reset Defaults]";
            uint8_t actionIdx = (uint8_t)(itemIdx - TOTAL_PORTS);
            if (actionIdx == 0U)
            {
                actionLabel = "[Save & Apply]";
            }
            else if (actionIdx == 1U)
            {
                actionLabel = "[Discard]";
            }
            snprintf(tmp, sizeof(tmp), "%c%-20s", prefix, actionLabel);
        }

        OledUi_CopyTruncated(lines[1U + i], tmp);
        if (selected)
        {
            *invMask |= (uint8_t)(1U << (1U + i));
        }
    }

    OledUi_CopyTruncated(lines[7], "OK:Ed  BACK:Sal");
}

static void OledUi_BuildPortEditScreen(
    char lines[OLED_UI_ROWS][OLED_UI_COLS + 1U],
    uint8_t *invMask)
{
    char tmp[36];
    const AppPortConfig_t *pc = &s_editCfg.ports[s_selectedPort];
    const DriverCatalogEntry_t *entry = NULL;
    bool hasNodeId = OledUi_PortHasNodeId(pc, &entry);

    memset(lines, 0, OLED_UI_ROWS * (OLED_UI_COLS + 1U));
    *invMask = 0U;

    snprintf(tmp, sizeof(tmp), "EDITAR PUERTO: %-6s", OledUi_PortName(s_selectedPort));
    OledUi_CopyTruncated(lines[0], tmp);
    *invMask |= (uint8_t)(1U << 0U);

    /* Fila 1 (campo 0): Estado */
    {
        bool sel = (s_editField == 0U);
        snprintf(tmp, sizeof(tmp), "%cEstado: %-12s",
                 sel ? '>' : ' ',
                 pc->active ? "[ON]" : "[OFF]");
        OledUi_CopyTruncated(lines[1], tmp);
        if (sel)
        {
            *invMask |= (uint8_t)(1U << 1U);
        }
    }

    /* Fila 2 (campo 1): Sensor */
    {
        bool sel = (s_editField == 1U);
        bool editing = sel && s_editFieldActive;
        const char *dName = DriverCatalog_GetShortName(pc->driverId);
        const char *sName = (dName != NULL) ? dName : "NONE";
        snprintf(tmp, sizeof(tmp), "%cSensor:%c%-12.12s",
                 sel ? '>' : ' ',
                 editing ? '*' : ' ',
                 sName);
        OledUi_CopyTruncated(lines[2], tmp);
        if (sel)
        {
            *invMask |= (uint8_t)(1U << 2U);
        }
    }

    /* Fila 3/4: NodeID (si aplica) y [Volver] */
    if (hasNodeId)
    {
        bool selNode = (s_editField == 2U);
        bool editingNode = selNode && s_editFieldActive;
        uint16_t effId = pc->useCustomNodeId ? pc->nodeId : entry->defaultNodeId;
        snprintf(tmp, sizeof(tmp), "%cNodeID:%c%-12u",
                 selNode ? '>' : ' ',
                 editingNode ? '*' : ' ',
                 (unsigned int)effId);
        OledUi_CopyTruncated(lines[3], tmp);
        if (selNode)
        {
            *invMask |= (uint8_t)(1U << 3U);
        }

        bool selBack = (s_editField == 3U);
        snprintf(tmp, sizeof(tmp), "%c%-20s", selBack ? '>' : ' ', "[Volver]");
        OledUi_CopyTruncated(lines[4], tmp);
        if (selBack)
        {
            *invMask |= (uint8_t)(1U << 4U);
        }
    }
    else
    {
        bool selBack = (s_editField == 2U);
        snprintf(tmp, sizeof(tmp), "%c%-20s", selBack ? '>' : ' ', "[Volver]");
        OledUi_CopyTruncated(lines[3], tmp);
        if (selBack)
        {
            *invMask |= (uint8_t)(1U << 3U);
        }
    }

    OledUi_CopyTruncated(lines[7],
                         s_editFieldActive ? "UP/DN:Aj OK/BK:Listo" : "OK:Ed  BACK:Lista");
}

static void OledUi_BuildConfirmResetScreen(
    char lines[OLED_UI_ROWS][OLED_UI_COLS + 1U],
    uint8_t *invMask)
{
    char tmp[36];

    memset(lines, 0, OLED_UI_ROWS * (OLED_UI_COLS + 1U));
    *invMask = 0U;

    snprintf(tmp, sizeof(tmp), "%-21s", "RESET DEFAULTS?");
    OledUi_CopyTruncated(lines[0], tmp);
    *invMask |= (uint8_t)(1U << 0U);

    OledUi_CopyTruncated(lines[2], "Restaurar fabrica en");
    OledUi_CopyTruncated(lines[3], "NVM y configuracion?");

    snprintf(tmp, sizeof(tmp), "%-21s", "> Confirmar (OK)");
    OledUi_CopyTruncated(lines[5], tmp);
    *invMask |= (uint8_t)(1U << 5U);

    OledUi_CopyTruncated(lines[6], "  Cancelar (BACK)");
    OledUi_CopyTruncated(lines[7], "OK:Si    BACK:No");
}

static void OledUi_BuildNoticeScreen(
    char lines[OLED_UI_ROWS][OLED_UI_COLS + 1U],
    uint8_t *invMask)
{
    char tmp[36];

    memset(lines, 0, OLED_UI_ROWS * (OLED_UI_COLS + 1U));
    *invMask = 0U;

    snprintf(tmp, sizeof(tmp), "%-21s", s_noticeTitle);
    OledUi_CopyTruncated(lines[0], tmp);
    *invMask |= (uint8_t)(1U << 0U);

    OledUi_CopyTruncated(lines[3], s_noticeMsg);
    OledUi_CopyTruncated(lines[5], "OK: Volver");
    OledUi_CopyTruncated(lines[7], "OK/BACK: Continuar");
}

static void OledUi_ShowNotice(const char *title, const char *msg)
{
    OledUi_CopyTruncated(s_noticeTitle, title);
    OledUi_CopyTruncated(s_noticeMsg, msg);
    s_noticeStartTick = HAL_GetTick();
    s_screen = OLED_SCREEN_NOTICE;
    s_forceRedraw = true;
}

static void OledUi_ExecuteSaveAndApply(void)
{
    if (AppCore_IsAcquisitionActive())
    {
        AppCore_RequestRunState(false);
    }

    AppConfig_t prevCfg = *AppConfig_Get();
    bool allOk = true;
    for (uint8_t i = 0U; i < TOTAL_PORTS; i++)
    {
        if (!AppConfig_SetPort((PortIndex_t)i, &s_editCfg.ports[i]))
        {
            allOk = false;
            break;
        }
    }

    if (!allOk || !AppConfig_SaveToNvm())
    {
        *AppConfig_GetMutable() = prevCfg;
        OledUi_ShowNotice("CONFIGURACION", "ERROR: NVM / CFG");
        return;
    }

    AppCore_ApplyConfig();
    s_editCfg = *AppConfig_Get();
    OledUi_ShowNotice("CONFIGURACION", "SAVED & APPLIED");
}

static void OledUi_HandlePortListButton(UiButtonId_t btn)
{
    switch (btn)
    {
        case UI_BTN_UP:
            s_portListCursor = (s_portListCursor == 0U)
                ? (uint8_t)(OLED_UI_PORT_LIST_COUNT - 1U)
                : (uint8_t)(s_portListCursor - 1U);
            OledUi_AdjustPortListScroll();
            s_uiDirty = true;
            break;

        case UI_BTN_DOWN:
            s_portListCursor = (uint8_t)((s_portListCursor + 1U) % OLED_UI_PORT_LIST_COUNT);
            OledUi_AdjustPortListScroll();
            s_uiDirty = true;
            break;

        case UI_BTN_OK:
            if (s_portListCursor < TOTAL_PORTS)
            {
                s_selectedPort = (PortIndex_t)s_portListCursor;
                s_editField = 0U;
                s_editFieldActive = false;
                s_screen = OLED_SCREEN_PORT_EDIT;
                s_forceRedraw = true;
            }
            else if (s_portListCursor == TOTAL_PORTS)
            {
                /* [Save & Apply] */
                OledUi_ExecuteSaveAndApply();
            }
            else if (s_portListCursor == (uint8_t)(TOTAL_PORTS + 1U))
            {
                /* [Discard] */
                s_editCfg = *AppConfig_Get();
                s_screen = OLED_SCREEN_HOME;
                s_forceRedraw = true;
            }
            else
            {
                /* [Reset Defaults] */
                s_screen = OLED_SCREEN_CONFIRM_RESET;
                s_forceRedraw = true;
            }
            break;

        case UI_BTN_BACK:
            s_screen = OLED_SCREEN_HOME;
            s_forceRedraw = true;
            break;

        case UI_BTN_NONE:
        default:
            break;
    }
}

static void OledUi_HandlePortEditButton(UiButtonId_t btn)
{
    AppPortConfig_t *pc = &s_editCfg.ports[s_selectedPort];
    const DriverCatalogEntry_t *entry = NULL;
    bool hasNodeId = OledUi_PortHasNodeId(pc, &entry);
    uint8_t fieldCount = hasNodeId ? 4U : 3U;

    if (s_editField >= fieldCount)
    {
        s_editField = 0U;
        s_editFieldActive = false;
    }

    if (s_editFieldActive)
    {
        if ((btn == UI_BTN_OK) || (btn == UI_BTN_BACK))
        {
            s_editFieldActive = false;
            s_uiDirty = true;
            return;
        }

        if ((btn == UI_BTN_UP) || (btn == UI_BTN_DOWN))
        {
            int8_t dir = (btn == UI_BTN_UP) ? 1 : -1;

            if (s_editField == 1U)
            {
                DriverId_t nextId = OledUi_CycleCompatibleDriver(
                    pc->driverId, s_selectedPort, pc->transportMode, dir);
                if (nextId != pc->driverId)
                {
                    const DriverCatalogEntry_t *nextEntry = DriverCatalog_GetEntry(nextId);
                    pc->driverId = nextId;
                    pc->nodeId = (nextEntry != NULL) ? nextEntry->defaultNodeId : 0U;
                    pc->useCustomNodeId = false;
                }
                s_uiDirty = true;
            }
            else if ((s_editField == 2U) && hasNodeId)
            {
                uint16_t minId = 0U;
                uint16_t maxId = 0U;
                OledUi_GetNodeIdRange(entry, &minId, &maxId);

                uint16_t curId = pc->useCustomNodeId ? pc->nodeId : entry->defaultNodeId;
                if (curId < minId)
                {
                    curId = minId;
                }
                else if (curId > maxId)
                {
                    curId = maxId;
                }

                if (dir > 0)
                {
                    curId = (curId >= maxId) ? minId : (uint16_t)(curId + 1U);
                }
                else
                {
                    curId = (curId <= minId) ? maxId : (uint16_t)(curId - 1U);
                }

                pc->nodeId = curId;
                pc->useCustomNodeId = (curId != entry->defaultNodeId);
                s_uiDirty = true;
            }
        }
        return;
    }

    switch (btn)
    {
        case UI_BTN_UP:
            s_editField = (s_editField == 0U)
                ? (uint8_t)(fieldCount - 1U)
                : (uint8_t)(s_editField - 1U);
            s_uiDirty = true;
            break;

        case UI_BTN_DOWN:
            s_editField = (uint8_t)((s_editField + 1U) % fieldCount);
            s_uiDirty = true;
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
                    if (firstId != DRIVER_ID_NONE)
                    {
                        const DriverCatalogEntry_t *firstEntry = DriverCatalog_GetEntry(firstId);
                        pc->driverId = firstId;
                        pc->nodeId = (firstEntry != NULL) ? firstEntry->defaultNodeId : 0U;
                        pc->useCustomNodeId = false;
                    }
                }
                s_uiDirty = true;
            }
            else if (s_editField == 1U)
            {
                s_editFieldActive = true;
                s_uiDirty = true;
            }
            else if ((s_editField == 2U) && hasNodeId)
            {
                if (!pc->useCustomNodeId)
                {
                    pc->nodeId = entry->defaultNodeId;
                }
                s_editFieldActive = true;
                s_uiDirty = true;
            }
            else
            {
                /* [Volver] */
                s_screen = OLED_SCREEN_PORT_LIST;
                s_forceRedraw = true;
            }
            break;

        case UI_BTN_BACK:
            s_screen = OLED_SCREEN_PORT_LIST;
            s_forceRedraw = true;
            break;

        case UI_BTN_NONE:
        default:
            break;
    }
}

static void OledUi_HandleButton(UiButtonId_t btn)
{
    if (s_screen == OLED_SCREEN_HOME)
    {
        switch (btn)
        {
            case UI_BTN_UP:
                s_homeMenuIdx = (s_homeMenuIdx == 0U)
                    ? (uint8_t)(OLED_UI_HOME_ITEM_COUNT - 1U)
                    : (uint8_t)(s_homeMenuIdx - 1U);
                s_uiDirty = true;
                break;

            case UI_BTN_DOWN:
                s_homeMenuIdx = (uint8_t)((s_homeMenuIdx + 1U) % OLED_UI_HOME_ITEM_COUNT);
                s_uiDirty = true;
                break;

            case UI_BTN_OK:
                if (s_homeMenuIdx == 0U)
                {
                    s_editCfg = *AppConfig_Get();
                    s_portListCursor = 0U;
                    s_portListScroll = 0U;
                    s_editField = 0U;
                    s_editFieldActive = false;
                    s_screen = OLED_SCREEN_PORT_LIST;
                    s_forceRedraw = true;
                }
                else
                {
                    AppCore_RequestRunState(!AppCore_IsAcquisitionActive());
                    s_uiDirty = true;
                }
                break;

            case UI_BTN_BACK:
            case UI_BTN_NONE:
            default:
                /* BACK nunca alterna RUN/PAUSE en Home */
                break;
        }
    }
    else if (s_screen == OLED_SCREEN_PORT_LIST)
    {
        OledUi_HandlePortListButton(btn);
    }
    else if (s_screen == OLED_SCREEN_PORT_EDIT)
    {
        OledUi_HandlePortEditButton(btn);
    }
    else if (s_screen == OLED_SCREEN_CONFIRM_RESET)
    {
        if (btn == UI_BTN_OK)
        {
            if (AppCore_IsAcquisitionActive())
            {
                AppCore_RequestRunState(false);
            }
            AppConfig_t prevCfg = *AppConfig_Get();
            if (!AppConfig_ResetToDefaultsAndSave())
            {
                *AppConfig_GetMutable() = prevCfg;
                OledUi_ShowNotice("RESET DEFAULTS", "RESET ERROR");
            }
            else
            {
                AppCore_ApplyConfig();
                s_editCfg = *AppConfig_Get();
                OledUi_ShowNotice("RESET DEFAULTS", "DEFAULTS RESTORED");
            }
        }
        else if (btn == UI_BTN_BACK)
        {
            s_screen = OLED_SCREEN_PORT_LIST;
            s_forceRedraw = true;
        }
    }
    else if (s_screen == OLED_SCREEN_NOTICE)
    {
        if ((btn == UI_BTN_OK) || (btn == UI_BTN_BACK))
        {
            s_screen = OLED_SCREEN_HOME;
            s_forceRedraw = true;
        }
    }
}

static void OledUi_RenderIfNeeded(bool force)
{
    bool acq = AppCore_IsAcquisitionActive();
    bool sdReady = AppCore_IsSdReady();
    bool sdAlarm = DataSecurity_HasStorageAlarm();
    bool queueEmpty = DataSecurity_IsQueueEmpty();
    uint8_t activePorts = PortManager_GetActivePortCount();
    bool rtcValid = RTC_Service_IsTimeValid();

    bool stateChanged = (acq != s_lastAcq) ||
                        (sdReady != s_lastSdReady) ||
                        (sdAlarm != s_lastSdAlarm) ||
                        (queueEmpty != s_lastQueueEmpty) ||
                        (activePorts != s_lastActivePorts) ||
                        (rtcValid != s_lastRtcValid);

    uint32_t now = HAL_GetTick();
    bool clockDue = (s_screen == OLED_SCREEN_HOME) &&
                    ((uint32_t)(now - s_lastClockTick) >= OLED_UI_CLOCK_REFRESH_MS);

    if (!force && !s_uiDirty && !stateChanged && !clockDue)
    {
        return;
    }

    s_uiDirty = false;
    s_lastAcq = acq;
    s_lastSdReady = sdReady;
    s_lastSdAlarm = sdAlarm;
    s_lastQueueEmpty = queueEmpty;
    s_lastActivePorts = activePorts;
    s_lastRtcValid = rtcValid;
    if (s_screen == OLED_SCREEN_HOME)
    {
        s_lastClockTick = now;
    }

    char nextLines[OLED_UI_ROWS][OLED_UI_COLS + 1U];
    uint8_t nextInvMask = 0U;

    if (s_screen == OLED_SCREEN_HOME)
    {
        OledUi_BuildHomeScreen(nextLines, &nextInvMask,
                               acq, sdReady, sdAlarm, queueEmpty,
                               activePorts, rtcValid);
    }
    else if (s_screen == OLED_SCREEN_PORT_LIST)
    {
        OledUi_BuildPortListScreen(nextLines, &nextInvMask);
    }
    else if (s_screen == OLED_SCREEN_PORT_EDIT)
    {
        OledUi_BuildPortEditScreen(nextLines, &nextInvMask);
    }
    else if (s_screen == OLED_SCREEN_CONFIRM_RESET)
    {
        OledUi_BuildConfirmResetScreen(nextLines, &nextInvMask);
    }
    else
    {
        OledUi_BuildNoticeScreen(nextLines, &nextInvMask);
    }

    if (!force &&
        (nextInvMask == s_renderedInvMask) &&
        (memcmp(nextLines, s_renderedLines, sizeof(nextLines)) == 0))
    {
        return;
    }

    if (force)
    {
        Ssd1315_Clear();
    }

    for (uint8_t row = 0U; row < OLED_UI_ROWS; row++)
    {
        uint8_t rowBit = (uint8_t)(1U << row);
        bool inv = (nextInvMask & rowBit) != 0U;
        bool prevInv = (s_renderedInvMask & rowBit) != 0U;
        bool rowChanged = force ||
                          (inv != prevInv) ||
                          (strncmp(nextLines[row], s_renderedLines[row], OLED_UI_COLS + 1U) != 0);

        if (!rowChanged)
        {
            continue;
        }

        if (!force)
        {
            Ssd1315_FillRect(0U, (uint8_t)(row * 8U), SSD1315_WIDTH, 8U, false);
        }

        if ((nextLines[row][0] != '\0') || inv)
        {
            Ssd1315_DrawText(0U, (uint8_t)(row * 8U), nextLines[row], inv);
        }
    }

    memcpy(s_renderedLines, nextLines, sizeof(s_renderedLines));
    s_renderedInvMask = nextInvMask;
}

/* =========================================================
 * API pública
 * ========================================================= */

void OledUi_Init(void)
{
    s_screen = OLED_SCREEN_HOME;
    s_homeMenuIdx = 0U;
    s_forceRedraw = true;
    s_uiDirty = false;
    s_portListCursor = 0U;
    s_portListScroll = 0U;
    s_selectedPort = PORT_1;
    s_editField = 0U;
    s_editFieldActive = false;
    s_noticeTitle[0] = '\0';
    s_noticeMsg[0] = '\0';
    s_noticeStartTick = 0U;
    s_lastClockTick = HAL_GetTick();
    memset(s_renderedLines, 0, sizeof(s_renderedLines));
    s_renderedInvMask = 0U;

    s_wasPresent = Ssd1315_IsPresent();
    if (s_wasPresent)
    {
        OledUi_RenderIfNeeded(true);
        s_forceRedraw = false;
    }
}

void OledUi_Process(void)
{
    bool present = Ssd1315_IsPresent();

    /* Drenar siempre la cola de botones aunque la OLED no esté presente */
    UiButtonId_t btnEv;
    while ((btnEv = UiButtons_PollEvent()) != UI_BTN_NONE)
    {
        if (present)
        {
            OledUi_HandleButton(btnEv);
        }
    }

    if ((s_screen == OLED_SCREEN_NOTICE) &&
        ((uint32_t)(HAL_GetTick() - s_noticeStartTick) >= OLED_UI_NOTICE_DURATION_MS))
    {
        s_screen = OLED_SCREEN_HOME;
        s_forceRedraw = true;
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

    OledUi_RenderIfNeeded(s_forceRedraw);
    s_forceRedraw = false;
}
