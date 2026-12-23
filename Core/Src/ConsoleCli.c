#include "ConsoleCli.h"

#include "AlarmManager.h"
#include "AppConfig.h"
#include "AppCore.h"
#include "DriverCatalog.h"
#include "EspLink.h"
#include "EspLinkDispatch.h"
#include "PortManager.h"

#include <ctype.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* =========================================================
 * Buffers estaticos (cero asignacion dinamica)
 * ========================================================= */

#define CLI_RX_BUF_SIZE     128U
#define CLI_LINE_BUF_SIZE   96U
#define CLI_MAX_ARGS        6U

static UART_HandleTypeDef *s_cliUart = NULL;

static uint8_t           s_rxBuf[CLI_RX_BUF_SIZE];
static volatile uint16_t s_rxHead = 0U;
static volatile uint16_t s_rxTail = 0U;

static char     s_lineBuf[CLI_LINE_BUF_SIZE];
static uint16_t s_lineLen = 0U;
static bool     s_lineOverflow = false;

/* =========================================================
 * Helpers privados
 * ========================================================= */

static bool Cli_StrCaseEq(const char *a, const char *b)
{
    if ((a == NULL) || (b == NULL))
    {
        return false;
    }

    while ((*a != '\0') && (*b != '\0'))
    {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b))
        {
            return false;
        }
        a++;
        b++;
    }

    return (*a == '\0') && (*b == '\0');
}

static bool Cli_PopByte(uint8_t *out)
{
    if (s_rxHead == s_rxTail)
    {
        return false;
    }

    *out = s_rxBuf[s_rxTail];
    s_rxTail = (uint16_t)((s_rxTail + 1U) % CLI_RX_BUF_SIZE);
    return true;
}

static const char *Cli_PortName(PortIndex_t port)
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

static const char *Cli_ModeName(PortTransportMode_t mode)
{
    switch (mode)
    {
        case PORT_MODE_RS232:         return "RS232";
        case PORT_MODE_RS485_GPIO_DE: return "RS485_DE";
        case PORT_MODE_RS485_RX_ONLY: return "RS485_RX";
        case PORT_MODE_USB_CDC:       return "USB_CDC";
        case PORT_MODE_ETH_TCP:       return "ETH_TCP";
        case PORT_MODE_ETH_UDP:       return "ETH_UDP";
        default:                      return "?";
    }
}

static bool Cli_ParsePort(const char *arg, PortIndex_t *outPort)
{
    if ((arg == NULL) || (outPort == NULL))
    {
        return false;
    }

    if (Cli_StrCaseEq(arg, "p1") || Cli_StrCaseEq(arg, "0"))
    {
        *outPort = PORT_1;
        return true;
    }
    if (Cli_StrCaseEq(arg, "p2") || Cli_StrCaseEq(arg, "1"))
    {
        *outPort = PORT_2;
        return true;
    }
    if (Cli_StrCaseEq(arg, "p3") || Cli_StrCaseEq(arg, "2"))
    {
        *outPort = PORT_3;
        return true;
    }
    if (Cli_StrCaseEq(arg, "p4") || Cli_StrCaseEq(arg, "3"))
    {
        *outPort = PORT_4;
        return true;
    }
    if (Cli_StrCaseEq(arg, "p5") || Cli_StrCaseEq(arg, "4"))
    {
        *outPort = PORT_5;
        return true;
    }
    if (Cli_StrCaseEq(arg, "485") || Cli_StrCaseEq(arg, "485_1") || Cli_StrCaseEq(arg, "5"))
    {
        *outPort = PORT_485;
        return true;
    }
    if (Cli_StrCaseEq(arg, "485_2") || Cli_StrCaseEq(arg, "6"))
    {
        *outPort = PORT_485_2;
        return true;
    }
    if (Cli_StrCaseEq(arg, "485_3") || Cli_StrCaseEq(arg, "7"))
    {
        *outPort = PORT_485_3;
        return true;
    }
    if (Cli_StrCaseEq(arg, "usb") || Cli_StrCaseEq(arg, "8"))
    {
        *outPort = PORT_USB;
        return true;
    }
    if (Cli_StrCaseEq(arg, "eth") || Cli_StrCaseEq(arg, "9"))
    {
        *outPort = PORT_ETH;
        return true;
    }

    return false;
}

static void Cli_CmdHelp(void)
{
    printf("[CLI] Commands:\r\n");
    printf("  help                          - Show this help\r\n");
    printf("  status                        - Show RUN/PAUSE, SD, active ports\r\n");
    printf("  alarms                        - Show active system and port alarms\r\n");
    printf("  drivers                       - List available sensor drivers\r\n");
    printf("  port list                     - List all port assignments (0..9)\r\n");
    printf("  port set <p> <drv|off> [id]   - Assign driver (e.g. P1 th42c 42) or disable\r\n");
    printf("  cfg save                      - Save current config to NVM\r\n");
    printf("  cfg load                      - Reload config from NVM and apply\r\n");
    printf("  cfg reset                     - Reset defaults, save to NVM and apply\r\n");
    printf("  acq run | acq pause           - Start or pause acquisition\r\n");
    printf("  wifi <status|on|off|mode|ssid|pass|devices> - WiFi config\r\n");
    printf("  ble <status|on|off|name|devices>            - BLE config\r\n");
    printf("  esplink status|reset|selftest - ESP32 SPI4 link diagnostics\r\n");
}

static const char *Cli_WifiModeName(uint8_t mode)
{
    switch (mode)
    {
        case WIFI_MODE_AP:     return "ap";
        case WIFI_MODE_STA:    return "sta";
        case WIFI_MODE_AP_STA: return "apsta";
        default:               return "?";
    }
}

static void Cli_CmdWifi(int argc, char **argv)
{
    WirelessConfig_t w;
    if (!AppConfig_GetWireless(&w))
    {
        printf("[CLI] ERR cannot read wireless config\r\n");
        return;
    }

    if (argc < 2)
    {
        printf("[CLI] ERR usage: wifi <status|on|off|mode ap|sta|apsta|ssid <s>|pass <p>|devices>\r\n");
        return;
    }

    if (Cli_StrCaseEq(argv[1], "status"))
    {
        EspWirelessRuntime_t rt;
        size_t passLen = strlen(w.wifiPass);
        EspLinkDispatch_GetWirelessRuntime(&rt);
        printf("[CLI] wifi=%s mode=%s ssid=%s passLen=%u link=%s up=%s sta=%s clients=%u ip=%u.%u.%u.%u mac=%02X:%02X:%02X:%02X:%02X:%02X seq=%lu/%lu err=%u\r\n",
               w.wifiEnabled ? "ON" : "OFF",
               Cli_WifiModeName(w.wifiMode),
               w.wifiSsid,
               (unsigned int)passLen,
               rt.online ? "ONLINE" : "OFFLINE",
               rt.wifiUp ? "YES" : "NO",
               rt.staConnected ? "YES" : "NO",
               (unsigned int)rt.wifiClients,
               (unsigned int)rt.ownIp[0], (unsigned int)rt.ownIp[1],
               (unsigned int)rt.ownIp[2], (unsigned int)rt.ownIp[3],
               (unsigned int)rt.ownMac[0], (unsigned int)rt.ownMac[1],
               (unsigned int)rt.ownMac[2], (unsigned int)rt.ownMac[3],
               (unsigned int)rt.ownMac[4], (unsigned int)rt.ownMac[5],
               (unsigned long)rt.appliedCfgSeq,
               (unsigned long)rt.desiredCfgSeq,
               (unsigned int)rt.lastErr);
        return;
    }

    if (Cli_StrCaseEq(argv[1], "devices"))
    {
        EspWirelessDevice_t devs[ESP_WIRELESS_MAX_DEVICES];
        EspWirelessRuntime_t rt;
        uint8_t n;
        EspLinkDispatch_GetWirelessRuntime(&rt);
        if (!rt.online)
        {
            printf("[CLI] wifi devices: ESP link offline\r\n");
            return;
        }
        n = EspLinkDispatch_GetWirelessDevices(ESP_WIRELESS_KIND_WIFI, devs, ESP_WIRELESS_MAX_DEVICES);
        printf("[CLI] wifi devices (%u):\r\n", (unsigned int)n);
        for (uint8_t i = 0U; i < n; i++)
        {
            printf("  [%u] mac=%02X:%02X:%02X:%02X:%02X:%02X ip=%u.%u.%u.%u rssi=%d name=%s\r\n",
                   (unsigned int)i,
                   (unsigned int)devs[i].mac[0], (unsigned int)devs[i].mac[1],
                   (unsigned int)devs[i].mac[2], (unsigned int)devs[i].mac[3],
                   (unsigned int)devs[i].mac[4], (unsigned int)devs[i].mac[5],
                   (unsigned int)devs[i].ip[0], (unsigned int)devs[i].ip[1],
                   (unsigned int)devs[i].ip[2], (unsigned int)devs[i].ip[3],
                   (int)devs[i].rssi,
                   devs[i].name);
        }
        return;
    }

    if (Cli_StrCaseEq(argv[1], "on") || Cli_StrCaseEq(argv[1], "off"))
    {
        w.wifiEnabled = Cli_StrCaseEq(argv[1], "on");
    }
    else if (Cli_StrCaseEq(argv[1], "mode"))
    {
        if (argc < 3)
        {
            printf("[CLI] ERR usage: wifi mode <ap|sta|apsta>\r\n");
            return;
        }
        if (Cli_StrCaseEq(argv[2], "ap"))
        {
            w.wifiMode = (uint8_t)WIFI_MODE_AP;
        }
        else if (Cli_StrCaseEq(argv[2], "sta"))
        {
            w.wifiMode = (uint8_t)WIFI_MODE_STA;
        }
        else if (Cli_StrCaseEq(argv[2], "apsta"))
        {
            w.wifiMode = (uint8_t)WIFI_MODE_AP_STA;
        }
        else
        {
            printf("[CLI] ERR invalid wifi mode '%s' (use ap|sta|apsta)\r\n", argv[2]);
            return;
        }
    }
    else if (Cli_StrCaseEq(argv[1], "ssid"))
    {
        if (argc < 3)
        {
            printf("[CLI] ERR usage: wifi ssid <s>\r\n");
            return;
        }
        size_t len = strlen(argv[2]);
        if ((len == 0U) || (len >= sizeof(w.wifiSsid)))
        {
            printf("[CLI] ERR ssid length must be 1..%u\r\n", (unsigned int)(sizeof(w.wifiSsid) - 1U));
            return;
        }
        memset(w.wifiSsid, 0, sizeof(w.wifiSsid));
        memcpy(w.wifiSsid, argv[2], len);
    }
    else if (Cli_StrCaseEq(argv[1], "pass"))
    {
        if (argc < 3)
        {
            printf("[CLI] ERR usage: wifi pass <p>\r\n");
            return;
        }
        size_t len = strlen(argv[2]);
        if (((len > 0U) && (len < 8U)) || (len >= sizeof(w.wifiPass)))
        {
            printf("[CLI] ERR pass length must be 0 or 8..%u\r\n", (unsigned int)(sizeof(w.wifiPass) - 1U));
            return;
        }
        memset(w.wifiPass, 0, sizeof(w.wifiPass));
        memcpy(w.wifiPass, argv[2], len);
    }
    else
    {
        printf("[CLI] ERR unknown wifi subcommand '%s'\r\n", argv[1]);
        return;
    }

    if (!AppConfig_SetWireless(&w))
    {
        printf("[CLI] ERR invalid wireless config\r\n");
        return;
    }

    AppCore_ApplyConfig();
    printf("[CLI] OK wifi=%s mode=%s ssid=%s\r\n",
           w.wifiEnabled ? "ON" : "OFF",
           Cli_WifiModeName(w.wifiMode),
           w.wifiSsid);
}

static void Cli_CmdBle(int argc, char **argv)
{
    WirelessConfig_t w;
    if (!AppConfig_GetWireless(&w))
    {
        printf("[CLI] ERR cannot read wireless config\r\n");
        return;
    }

    if (argc < 2)
    {
        printf("[CLI] ERR usage: ble <status|on|off|name <n>|devices>\r\n");
        return;
    }

    if (Cli_StrCaseEq(argv[1], "status"))
    {
        EspWirelessRuntime_t rt;
        EspLinkDispatch_GetWirelessRuntime(&rt);
        printf("[CLI] ble=%s name=%s link=%s up=%s clients=%u seq=%lu/%lu err=%u\r\n",
               w.bleEnabled ? "ON" : "OFF",
               w.bleName,
               rt.online ? "ONLINE" : "OFFLINE",
               rt.bleUp ? "YES" : "NO",
               (unsigned int)rt.bleClients,
               (unsigned long)rt.appliedCfgSeq,
               (unsigned long)rt.desiredCfgSeq,
               (unsigned int)rt.lastErr);
        return;
    }

    if (Cli_StrCaseEq(argv[1], "devices"))
    {
        EspWirelessDevice_t devs[ESP_WIRELESS_MAX_DEVICES];
        EspWirelessRuntime_t rt;
        uint8_t n;
        EspLinkDispatch_GetWirelessRuntime(&rt);
        if (!rt.online)
        {
            printf("[CLI] ble devices: ESP link offline\r\n");
            return;
        }
        n = EspLinkDispatch_GetWirelessDevices(ESP_WIRELESS_KIND_BLE, devs, ESP_WIRELESS_MAX_DEVICES);
        printf("[CLI] ble devices (%u):\r\n", (unsigned int)n);
        for (uint8_t i = 0U; i < n; i++)
        {
            printf("  [%u] mac=%02X:%02X:%02X:%02X:%02X:%02X rssi=%d flags=0x%02X name=%s\r\n",
                   (unsigned int)i,
                   (unsigned int)devs[i].mac[0], (unsigned int)devs[i].mac[1],
                   (unsigned int)devs[i].mac[2], (unsigned int)devs[i].mac[3],
                   (unsigned int)devs[i].mac[4], (unsigned int)devs[i].mac[5],
                   (int)devs[i].rssi,
                   (unsigned int)devs[i].flags,
                   devs[i].name);
        }
        return;
    }

    if (Cli_StrCaseEq(argv[1], "on") || Cli_StrCaseEq(argv[1], "off"))
    {
        w.bleEnabled = Cli_StrCaseEq(argv[1], "on");
    }
    else if (Cli_StrCaseEq(argv[1], "name"))
    {
        if (argc < 3)
        {
            printf("[CLI] ERR usage: ble name <n>\r\n");
            return;
        }
        size_t len = strlen(argv[2]);
        if ((len == 0U) || (len >= sizeof(w.bleName)))
        {
            printf("[CLI] ERR ble name length must be 1..%u\r\n", (unsigned int)(sizeof(w.bleName) - 1U));
            return;
        }
        memset(w.bleName, 0, sizeof(w.bleName));
        memcpy(w.bleName, argv[2], len);
    }
    else
    {
        printf("[CLI] ERR unknown ble subcommand '%s'\r\n", argv[1]);
        return;
    }

    if (!AppConfig_SetWireless(&w))
    {
        printf("[CLI] ERR invalid wireless config\r\n");
        return;
    }

    AppCore_ApplyConfig();
    printf("[CLI] OK ble=%s name=%s\r\n",
           w.bleEnabled ? "ON" : "OFF",
           w.bleName);
}

static void Cli_CmdStatus(void)
{
    printf("[CLI] state=%s sd=%s activePorts=%u\r\n",
           AppCore_IsAcquisitionActive() ? "RUN" : "PAUSE",
           AppCore_IsSdReady() ? "READY" : "NOT_READY",
           (unsigned int)PortManager_GetActivePortCount());
}

static const char *Cli_AlarmFlagsName(const PortAlarmState_t *st)
{
    if (st == NULL)
    {
        return "-";
    }

    bool hasComm = st->commTimeout;
    bool hasSens = (st->sensorMask != 0U);

    if (hasComm && hasSens)
    {
        return "COMM_TIMEOUT+SENS";
    }
    if (hasComm)
    {
        return "COMM_TIMEOUT";
    }
    if (hasSens)
    {
        return "SENS";
    }

    return "NONE";
}

static const char *Cli_GetPortModelName(uint8_t port)
{
    const AppConfig_t *cfg = AppConfig_Get();
    if ((cfg != NULL) && ((uint32_t)port < TOTAL_PORTS))
    {
        const AppPortConfig_t *pc = &cfg->ports[port];
        if (pc->active && (pc->driverId != DRIVER_ID_NONE))
        {
            const char *shortName = DriverCatalog_GetShortName(pc->driverId);
            if (shortName != NULL)
            {
                return shortName;
            }
        }
    }

    PortStatusSnapshot_t snap;
    if (PortManager_GetPortSnapshot((PortIndex_t)port, &snap) && (snap.driver != NULL))
    {
        DriverId_t drvId = DriverCatalog_FindByDriver(snap.driver);
        if (drvId != DRIVER_ID_NONE)
        {
            const char *shortName = DriverCatalog_GetShortName(drvId);
            if (shortName != NULL)
            {
                return shortName;
            }
        }
        if (snap.driver->model != NULL)
        {
            return snap.driver->model;
        }
    }

    return "-";
}

static void Cli_CmdAlarms(void)
{
    AlarmListItem_t items[16];
    uint8_t activeCount = AlarmManager_GetActiveCount();
    uint32_t genMask    = AlarmManager_GetGeneralMask();
    uint8_t listCount   = AlarmManager_BuildList(items, (uint8_t)(sizeof(items) / sizeof(items[0])));

    if ((activeCount == 0U) && (genMask == 0U) && (listCount == 0U))
    {
        printf("[CLI] alarms=0 OK\r\n");
        return;
    }

    printf("[CLI] alarms=%u\r\n", (unsigned int)activeCount);

    for (uint8_t i = 0U; i < listCount; i++)
    {
        if (items[i].isGeneral)
        {
            printf("  [GEN] %s\r\n", items[i].label);
        }
        else
        {
            const PortAlarmState_t *st = AlarmManager_GetPortState(items[i].port);
            if (st != NULL)
            {
                const char *model   = Cli_GetPortModelName(items[i].port);
                const char *flags   = Cli_AlarmFlagsName(st);
                const char *summary = (st->summary[0] != '\0') ? st->summary : "-";

                printf("  [P%u] %s %s code=0x%08lX %s\r\n",
                       (unsigned int)items[i].port + 1U,
                       model,
                       flags,
                       (unsigned long)st->rawCode,
                       summary);
            }
            else
            {
                printf("  %s\r\n", items[i].label);
            }
        }
    }
}

static void Cli_CmdDrivers(void)
{
    uint16_t count = DriverCatalog_GetCount();
    printf("[CLI] Drivers (%u):\r\n", (unsigned int)count);

    for (uint16_t i = 0U; i < count; i++)
    {
        const DriverCatalogEntry_t *entry = DriverCatalog_GetByIndex(i);
        if (entry != NULL)
        {
            printf("  %-8s | %-13s | defaultId=%u\r\n",
                   entry->cliKey,
                   entry->shortName,
                   (unsigned int)entry->defaultNodeId);
        }
    }
}

static void Cli_CmdPortList(void)
{
    const AppConfig_t *cfg = AppConfig_Get();
    if (cfg == NULL)
    {
        printf("[CLI] ERR config unavailable\r\n");
        return;
    }

    printf("[CLI] Ports (0..%u):\r\n", (unsigned int)(TOTAL_PORTS - 1U));

    for (uint8_t i = 0U; i < TOTAL_PORTS; i++)
    {
        const AppPortConfig_t *pc = &cfg->ports[i];
        PortStatusSnapshot_t snap;
        bool hasSnap = PortManager_GetPortSnapshot((PortIndex_t)i, &snap);

        const DriverCatalogEntry_t *entry = DriverCatalog_GetEntry(pc->driverId);
        const char *drvName = (pc->active && (entry != NULL)) ? entry->shortName : "-";

        uint16_t effectiveId = 0U;
        if (pc->active && (entry != NULL))
        {
            effectiveId = pc->useCustomNodeId ? pc->nodeId : entry->defaultNodeId;
        }

        bool activeNow = pc->active && (!hasSnap || snap.active);

        printf("  [%u] %-5s | %-3s | %-13s | %-8s | id=%u\r\n",
               (unsigned int)i,
               Cli_PortName((PortIndex_t)i),
               activeNow ? "ON" : "OFF",
               drvName,
               Cli_ModeName(pc->transportMode),
               (unsigned int)effectiveId);
    }
}

static void Cli_CmdPortSet(int argc, char *argv[])
{
    if (argc < 4)
    {
        printf("[CLI] ERR usage: port set <p> <drv|off> [id]\r\n");
        return;
    }

    PortIndex_t portIdx = PORT_1;
    if (!Cli_ParsePort(argv[2], &portIdx))
    {
        printf("[CLI] ERR invalid port '%s' (use 0..9, P1..P5, 485, 485_2, 485_3, USB, ETH)\r\n",
               argv[2]);
        return;
    }

    AppPortConfig_t cfg;
    if (!AppConfig_GetPort(portIdx, &cfg))
    {
        printf("[CLI] ERR cannot read port %u\r\n", (unsigned int)portIdx);
        return;
    }

    if (Cli_StrCaseEq(argv[3], "off") || Cli_StrCaseEq(argv[3], "none"))
    {
        cfg.active          = false;
        cfg.driverId        = DRIVER_ID_NONE;
        cfg.nodeId          = 0U;
        cfg.useCustomNodeId = false;
    }
    else
    {
        DriverId_t drvId = DriverCatalog_FindByName(argv[3]);
        if (drvId == DRIVER_ID_NONE)
        {
            printf("[CLI] ERR unknown driver '%s' (type 'drivers')\r\n", argv[3]);
            return;
        }

        cfg.active   = true;
        cfg.driverId = drvId;

        if (argc >= 5)
        {
            char *endPtr = NULL;
            unsigned long parsedId = strtoul(argv[4], &endPtr, 10);
            if ((argv[4][0] == '\0') || (endPtr == argv[4]) || (*endPtr != '\0') || (parsedId > 0xFFFFUL))
            {
                printf("[CLI] ERR invalid nodeId '%s'\r\n", argv[4]);
                return;
            }

            cfg.nodeId          = (uint16_t)parsedId;
            cfg.useCustomNodeId = true;
        }
        else
        {
            cfg.nodeId          = 0U;
            cfg.useCustomNodeId = false;
        }
    }

    if (!AppConfig_SetPort(portIdx, &cfg))
    {
        printf("[CLI] ERR incompatible driver/mode for port %s\r\n", Cli_PortName(portIdx));
        return;
    }

    AppCore_ApplyConfig();

    if (cfg.active)
    {
        printf("[CLI] OK port=%s driver=%s\r\n",
               Cli_PortName(portIdx),
               DriverCatalog_GetShortName(cfg.driverId));
    }
    else
    {
        printf("[CLI] OK port=%s OFF\r\n", Cli_PortName(portIdx));
    }
}

static void Cli_CmdEspLink(int argc, char *argv[])
{
    if (argc < 2)
    {
        printf("[CLI] ERR usage: esplink <status|reset|selftest>\r\n");
        return;
    }

    if (Cli_StrCaseEq(argv[1], "status"))
    {
        const EspLinkStats_t *st = EspLink_GetStats();
        printf("[ESPLINK] state=%s rx=%lu tx=%lu crcErr=%lu protoErr=%lu spiErr=%lu to=%lu reqIrq=%lu lastSt=%u\r\n",
               EspLink_GetStateName(),
               (unsigned long)st->rxFrames,
               (unsigned long)st->txFrames,
               (unsigned long)st->crcErrors,
               (unsigned long)st->protoErrors,
               (unsigned long)st->spiErrors,
               (unsigned long)st->timeouts,
               (unsigned long)st->reqIrqCount,
               (unsigned int)st->lastStatus);
    }
    else if (Cli_StrCaseEq(argv[1], "reset"))
    {
        EspLink_Reset();
        printf("[ESPLINK] OK reset state=%s\r\n", EspLink_GetStateName());
    }
    else if (Cli_StrCaseEq(argv[1], "selftest"))
    {
        static uint8_t frame[ESP_FRAME_SIZE];
        uint8_t decPayload[4];
        const uint8_t pingPayload[4] = { 0x11U, 0x22U, 0x33U, 0x44U };
        EspFrameHdr_t txHdr;
        EspFrameHdr_t rxHdr;
        EspStatus_t st;
        uint32_t fails = 0U;

        memset(&txHdr, 0, sizeof(txHdr));
        txHdr.type = (uint8_t)ESP_FRAME_CMD;
        txHdr.cmdId = (uint8_t)ESP_CMD_PING;
        txHdr.seq = 0x5AU;
        txHdr.status = (uint8_t)ESP_ST_OK;
        txHdr.flags = 0U;
        txHdr.payloadLen = (uint16_t)sizeof(pingPayload);

        /* 1. Valid ESP_CMD_PING encode/decode round-trip */
        st = EspProto_EncodeFrame(frame, sizeof(frame), &txHdr, pingPayload);
        if (st != ESP_ST_OK)
        {
            fails++;
        }
        else
        {
            memset(&rxHdr, 0, sizeof(rxHdr));
            memset(decPayload, 0, sizeof(decPayload));
            st = EspProto_DecodeFrame(frame, sizeof(frame), &rxHdr, decPayload, sizeof(decPayload));
            if ((st != ESP_ST_OK) ||
                (rxHdr.type != (uint8_t)ESP_FRAME_CMD) ||
                (rxHdr.cmdId != (uint8_t)ESP_CMD_PING) ||
                (rxHdr.seq != 0x5AU) ||
                (rxHdr.payloadLen != (uint16_t)sizeof(pingPayload)) ||
                (memcmp(decPayload, pingPayload, sizeof(pingPayload)) != 0))
            {
                fails++;
            }
        }

        /* 2. Corrupted CRC must return ESP_ST_ERR_CRC */
        if (EspProto_EncodeFrame(frame, sizeof(frame), &txHdr, pingPayload) == ESP_ST_OK)
        {
            frame[ESP_OFF_CRC] ^= 0xFFU;
            st = EspProto_DecodeFrame(frame, sizeof(frame), &rxHdr, NULL, 0U);
            if (st != ESP_ST_ERR_CRC)
            {
                fails++;
            }
        }
        else
        {
            fails++;
        }

        /* 3. Bad magic must return ESP_ST_ERR_MAGIC */
        if (EspProto_EncodeFrame(frame, sizeof(frame), &txHdr, pingPayload) == ESP_ST_OK)
        {
            frame[ESP_OFF_MAGIC_0] ^= 0xFFU;
            st = EspProto_DecodeFrame(frame, sizeof(frame), &rxHdr, NULL, 0U);
            if (st != ESP_ST_ERR_MAGIC)
            {
                fails++;
            }
        }
        else
        {
            fails++;
        }

        printf("[ESPLINK] selftest=%s fails=%lu\r\n",
               (fails == 0U) ? "PASS" : "FAIL",
               (unsigned long)fails);
    }
    else
    {
        printf("[CLI] ERR unknown esplink subcommand '%s'\r\n", argv[1]);
    }
}

static void Cli_ExecuteLine(char *line)
{
    char *argv[CLI_MAX_ARGS];
    int argc = 0;
    char *savePtr = NULL;

    char *tok = strtok_r(line, " \t", &savePtr);
    while ((tok != NULL) && (argc < (int)CLI_MAX_ARGS))
    {
        argv[argc++] = tok;
        tok = strtok_r(NULL, " \t", &savePtr);
    }

    if (tok != NULL)
    {
        printf("[CLI] ERR too many arguments (max %u)\r\n", (unsigned int)CLI_MAX_ARGS);
        return;
    }

    if (argc == 0)
    {
        return;
    }

    if (Cli_StrCaseEq(argv[0], "help") || Cli_StrCaseEq(argv[0], "?"))
    {
        Cli_CmdHelp();
    }
    else if (Cli_StrCaseEq(argv[0], "status"))
    {
        Cli_CmdStatus();
    }
    else if (Cli_StrCaseEq(argv[0], "alarms"))
    {
        Cli_CmdAlarms();
    }
    else if (Cli_StrCaseEq(argv[0], "drivers"))
    {
        Cli_CmdDrivers();
    }
    else if (Cli_StrCaseEq(argv[0], "port"))
    {
        if (argc < 2)
        {
            printf("[CLI] ERR usage: port <list|set ...>\r\n");
        }
        else if (Cli_StrCaseEq(argv[1], "list"))
        {
            Cli_CmdPortList();
        }
        else if (Cli_StrCaseEq(argv[1], "set"))
        {
            Cli_CmdPortSet(argc, argv);
        }
        else
        {
            printf("[CLI] ERR unknown port subcommand '%s'\r\n", argv[1]);
        }
    }
    else if (Cli_StrCaseEq(argv[0], "cfg"))
    {
        if (argc < 2)
        {
            printf("[CLI] ERR usage: cfg <save|load|reset>\r\n");
        }
        else if (Cli_StrCaseEq(argv[1], "save"))
        {
            printf("[CLI] %s\r\n", AppConfig_SaveToNvm() ? "OK config saved" : "ERR save failed");
        }
        else if (Cli_StrCaseEq(argv[1], "load"))
        {
            AppConfig_Init();
            AppCore_ApplyConfig();
            printf("[CLI] OK config loaded\r\n");
        }
        else if (Cli_StrCaseEq(argv[1], "reset"))
        {
            AppConfig_t prevCfg = *AppConfig_Get();
            if (AppConfig_ResetToDefaultsAndSave())
            {
                AppCore_ApplyConfig();
                printf("[CLI] OK defaults restored and saved\r\n");
            }
            else
            {
                *AppConfig_GetMutable() = prevCfg;
                printf("[CLI] ERR reset failed, previous config retained\r\n");
            }
        }
        else
        {
            printf("[CLI] ERR unknown cfg subcommand '%s'\r\n", argv[1]);
        }
    }
    else if (Cli_StrCaseEq(argv[0], "acq"))
    {
        if (argc < 2)
        {
            printf("[CLI] ERR usage: acq <run|pause>\r\n");
        }
        else if (Cli_StrCaseEq(argv[1], "run"))
        {
            AppCore_RequestRunState(true);
            printf("[CLI] OK acq=RUN\r\n");
        }
        else if (Cli_StrCaseEq(argv[1], "pause"))
        {
            AppCore_RequestRunState(false);
            printf("[CLI] OK acq=PAUSE\r\n");
        }
        else
        {
            printf("[CLI] ERR unknown acq subcommand '%s'\r\n", argv[1]);
        }
    }
    else if (Cli_StrCaseEq(argv[0], "wifi"))
    {
        Cli_CmdWifi(argc, argv);
    }
    else if (Cli_StrCaseEq(argv[0], "ble"))
    {
        Cli_CmdBle(argc, argv);
    }
    else if (Cli_StrCaseEq(argv[0], "esplink"))
    {
        Cli_CmdEspLink(argc, argv);
    }
    else
    {
        printf("[CLI] ERR unknown command '%s' (type 'help')\r\n", argv[0]);
    }
}

/* =========================================================
 * API publica
 * ========================================================= */

void ConsoleCli_Init(UART_HandleTypeDef *huart)
{
    if ((huart == NULL) || (huart->Instance == NULL))
    {
        return;
    }

    s_cliUart      = huart;
    s_rxHead       = 0U;
    s_rxTail       = 0U;
    s_lineLen      = 0U;
    s_lineOverflow = false;

    WRITE_REG(huart->Instance->ICR,
              USART_ICR_ORECF | USART_ICR_FECF | USART_ICR_NECF | USART_ICR_PECF);

    __HAL_UART_ENABLE_IT(huart, UART_IT_RXNE);

    if (huart->Instance == USART3)
    {
        HAL_NVIC_SetPriority(USART3_IRQn, 5U, 0U);
        HAL_NVIC_EnableIRQ(USART3_IRQn);
    }

    printf("[CLI] Ready (type 'help')\r\n");
}

void ConsoleCli_UartIrqHandler(void)
{
    if ((s_cliUart == NULL) || (s_cliUart->Instance == NULL))
    {
        return;
    }

    USART_TypeDef *usart = s_cliUart->Instance;
    uint32_t isr = READ_REG(usart->ISR);

    while ((isr & USART_ISR_RXNE_RXFNE) != 0U)
    {
        uint8_t ch = (uint8_t)(READ_REG(usart->RDR) & 0xFFU);
        uint16_t next = (uint16_t)((s_rxHead + 1U) % CLI_RX_BUF_SIZE);

        if (next != s_rxTail)
        {
            s_rxBuf[s_rxHead] = ch;
            s_rxHead = next;
        }

        isr = READ_REG(usart->ISR);
    }

    if ((isr & (USART_ISR_ORE | USART_ISR_FE | USART_ISR_NE | USART_ISR_PE)) != 0U)
    {
        WRITE_REG(usart->ICR,
                  USART_ICR_ORECF | USART_ICR_FECF | USART_ICR_NECF | USART_ICR_PECF);
    }
}

void ConsoleCli_Process(void)
{
    uint8_t ch = 0U;

    while (Cli_PopByte(&ch))
    {
        if ((ch == (uint8_t)'\r') || (ch == (uint8_t)'\n'))
        {
            if (s_lineOverflow)
            {
                s_lineLen      = 0U;
                s_lineOverflow = false;
                printf("[CLI] ERR line too long\r\n");
            }
            else if (s_lineLen > 0U)
            {
                s_lineBuf[s_lineLen] = '\0';
                Cli_ExecuteLine(s_lineBuf);
                s_lineLen = 0U;
            }
        }
        else if ((ch == 0x08U) || (ch == 0x7FU))
        {
            if (!s_lineOverflow && (s_lineLen > 0U))
            {
                s_lineLen--;
            }
        }
        else if ((ch >= 0x20U) && (ch <= 0x7EU))
        {
            if (s_lineLen < (CLI_LINE_BUF_SIZE - 1U))
            {
                s_lineBuf[s_lineLen++] = (char)ch;
            }
            else
            {
                s_lineOverflow = true;
            }
        }
    }
}
