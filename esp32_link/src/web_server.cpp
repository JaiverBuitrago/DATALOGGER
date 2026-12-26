/**
 * @file web_server.cpp
 * @brief Embedded WiFi-gated HTTP Server & REST API on port 80 for ESP32-S3.
 *
 * Design notes:
 *   - Uses built-in Arduino WebServer.h (no extra dependencies in platformio.ini).
 *   - Single-threaded cooperative model: WebServer_Poll() runs in loop().
 *   - Strictly gated by WiFi lifecycle (started in ApplyWifi when s_wifiUp,
 *     stopped in StopWifi / factory reset).
 *   - Deferred actions (~300 ms non-blocking millis() timer) let HTTP 200 OK
 *     flush before WiFi teardown/reconfig or factory reset.
 *   - Fixed static buffers; zero ArduinoJson / malloc / calloc / free.
 *   - Never exposes plaintext wifiPass (returns hasPass only; ignores blank pass).
 */

#include "web_server.h"

#include <Arduino.h>
#include <WebServer.h>
#include <ctype.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "esp_client.h"
#include "web_ui.h"
#include "wireless_mgr.h"

#define WEB_HTTP_PORT              (80U)
#define WEB_DEFERRED_DELAY_MS      (300UL)
#define WEB_JSON_BUF_SIZE          (2048U)
#define WEB_BODY_BUF_SIZE          (1024U)
#define WEB_TOTAL_PORTS            (10L)
#define WEB_CMD_MAX_TIMEOUT_MS     (3000UL)
#define WEB_CMD_POLL_STEP_MS       (20UL)

typedef enum
{
    DEFERRED_NONE = 0,
    DEFERRED_CFG_RESET,
    DEFERRED_SET_WIRELESS
} DeferredAction_t;

static WebServer            s_server(WEB_HTTP_PORT);
static bool                 s_inited = false;
static bool                 s_running = false;

static DeferredAction_t     s_deferredAction = DEFERRED_NONE;
static uint32_t             s_deferredStartMs = 0UL;
static EspWirelessSetReq_t  s_pendingWlReq;

/* Static scratch storage for payloads & JSON rendering. */
static char                 s_jsonBuf[WEB_JSON_BUF_SIZE];
static char                 s_bodyBuf[WEB_BODY_BUF_SIZE];
static EspStatusPayload_t   s_status;
static EspAlarmsPayload_t   s_alarms;
static EspDriversPayload_t  s_drivers;
static EspConfigPayload_t   s_config;
static EspRtcDateTime_t     s_rtc;
static EspWirelessSyncReq_t s_wlReq;
static EspWirelessCfgRsp_t  s_wlCfg;
static EspWirelessDev_t     s_wlDevs[ESP_CLIENT_WIRELESS_MAX_DEVS];
static EspPortComm_t        s_portComm;
static char                 s_cmdRawBuf[384U];
static char                 s_initRawBuf[384U];
static uint8_t              s_cmdTxBuf[ESP_CLIENT_CUSTOM_CMD_MAX];
static uint8_t              s_cmdRspBuf[ESP_CLIENT_CUSTOM_RSP_MAX + 1U];

/* Embedded Web UI is served from web_ui.h (INDEX_HTML in PROGMEM). */

/* -------------------------------------------------------------------------- */
/* JSON rendering helpers                                                     */
/* -------------------------------------------------------------------------- */

static void JsonAppendChar(char *buf, size_t cap, size_t *pos, char c)
{
    if (*pos + 1U < cap)
    {
        buf[(*pos)++] = c;
        buf[*pos] = '\0';
    }
}

static void JsonAppendRaw(char *buf, size_t cap, size_t *pos, const char *s)
{
    if (s == NULL)
    {
        return;
    }
    while ((*s != '\0') && (*pos + 1U < cap))
    {
        buf[(*pos)++] = *s++;
    }
    if (cap > 0U)
    {
        buf[*pos] = '\0';
    }
}

static void JsonAppendf(char *buf, size_t cap, size_t *pos, const char *fmt, ...)
{
    if (*pos + 1U >= cap)
    {
        return;
    }
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf + *pos, cap - *pos, fmt, ap);
    va_end(ap);
    if (n > 0)
    {
        size_t avail = cap - *pos - 1U;
        *pos += ((size_t)n > avail) ? avail : (size_t)n;
        buf[*pos] = '\0';
    }
}

static void JsonAppendEscapedStr(char *buf, size_t cap, size_t *pos,
                                 const char *s, size_t maxLen)
{
    JsonAppendChar(buf, cap, pos, '"');
    if (s != NULL)
    {
        for (size_t i = 0U; (i < maxLen) && (s[i] != '\0'); i++)
        {
            unsigned char c = (unsigned char)s[i];
            switch (c)
            {
                case '"':  JsonAppendRaw(buf, cap, pos, "\\\""); break;
                case '\\': JsonAppendRaw(buf, cap, pos, "\\\\"); break;
                case '\b': JsonAppendRaw(buf, cap, pos, "\\b");  break;
                case '\f': JsonAppendRaw(buf, cap, pos, "\\f");  break;
                case '\n': JsonAppendRaw(buf, cap, pos, "\\n");  break;
                case '\r': JsonAppendRaw(buf, cap, pos, "\\r");  break;
                case '\t': JsonAppendRaw(buf, cap, pos, "\\t");  break;
                default:
                    if ((c < 0x20U) || (c >= 0x7FU))
                    {
                        JsonAppendf(buf, cap, pos, "\\u%04x", (unsigned)c);
                    }
                    else
                    {
                        JsonAppendChar(buf, cap, pos, (char)c);
                    }
                    break;
            }
        }
    }
    JsonAppendChar(buf, cap, pos, '"');
}

/* -------------------------------------------------------------------------- */
/* HTTP response helpers                                                      */
/* -------------------------------------------------------------------------- */

static const char *ResultToStr(EspClientResult_t res)
{
    switch (res)
    {
        case ESP_CLI_OK:         return "OK";
        case ESP_CLI_ERR_ARG:    return "ERR_ARG";
        case ESP_CLI_ERR_SPI:    return "ERR_SPI";
        case ESP_CLI_ERR_CRC:    return "ERR_CRC";
        case ESP_CLI_ERR_PROTO:  return "ERR_PROTO";
        case ESP_CLI_ERR_SEQ:    return "ERR_SEQ";
        case ESP_CLI_ERR_TYPE:   return "ERR_TYPE";
        case ESP_CLI_ERR_STATUS: return "ERR_STATUS";
        case ESP_CLI_ERR_LEN:    return "ERR_LEN";
        default:                 return "ERR_UNKNOWN";
    }
}

static void SendJson(int httpCode, const char *json)
{
    s_server.sendHeader("Cache-Control", "no-store");
    s_server.sendHeader("Access-Control-Allow-Origin", "*");
    s_server.send(httpCode, "application/json", json);
}

static void SendError(int httpCode, const char *msg, int code)
{
    size_t pos = 0U;
    s_jsonBuf[0] = '\0';
    JsonAppendRaw(s_jsonBuf, sizeof(s_jsonBuf), &pos, "{\"ok\":false,\"error\":");
    JsonAppendEscapedStr(s_jsonBuf, sizeof(s_jsonBuf), &pos, msg, 64U);
    JsonAppendf(s_jsonBuf, sizeof(s_jsonBuf), &pos, ",\"code\":%d}", code);
    SendJson(httpCode, s_jsonBuf);
}

static void SendSpiError(EspClientResult_t res)
{
    int httpCode = (res == ESP_CLI_ERR_SPI) ? 503 : 502;
    if (res == ESP_CLI_ERR_ARG)
    {
        httpCode = 400;
    }
    SendError(httpCode, ResultToStr(res), (int)res);
}

/* -------------------------------------------------------------------------- */
/* Fixed-size request body parsing (JSON or form-encoded, zero heap)          */
/* -------------------------------------------------------------------------- */

static bool LoadPlainBody(void)
{
    s_bodyBuf[0] = '\0';
    if (!s_server.hasArg("plain"))
    {
        return false;
    }
    const String &plain = s_server.arg("plain");
    size_t len = plain.length();
    if (len >= sizeof(s_bodyBuf))
    {
        len = sizeof(s_bodyBuf) - 1U;
    }
    if (len > 0U)
    {
        memcpy(s_bodyBuf, plain.c_str(), len);
    }
    s_bodyBuf[len] = '\0';
    return (len > 0U) && (s_bodyBuf[0] == '{' || s_bodyBuf[0] == ' ' ||
                          s_bodyBuf[0] == '\t' || s_bodyBuf[0] == '\r' ||
                          s_bodyBuf[0] == '\n');
}

static const char *SkipWs(const char *p)
{
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')
    {
        p++;
    }
    return p;
}

static const char *JsonFindValue(const char *json, const char *key)
{
    if ((json == NULL) || (key == NULL))
    {
        return NULL;
    }
    size_t keyLen = strlen(key);
    const char *p = json;
    while ((p = strchr(p, '"')) != NULL)
    {
        p++;
        const char *start = p;
        while (*p != '\0' && *p != '"')
        {
            if (*p == '\\' && *(p + 1) != '\0')
            {
                p++;
            }
            p++;
        }
        if (*p != '"')
        {
            return NULL;
        }
        size_t len = (size_t)(p - start);
        p++; /* skip closing quote */
        const char *afterKey = SkipWs(p);
        if ((len == keyLen) && (strncmp(start, key, keyLen) == 0) && (*afterKey == ':'))
        {
            return SkipWs(afterKey + 1);
        }
    }
    return NULL;
}

static bool ParseJsonStrVal(const char *val, char *out, size_t outCap, bool *truncated = NULL)
{
    if ((val == NULL) || (*val != '"') || (out == NULL) || (outCap == 0U))
    {
        return false;
    }
    if (truncated != NULL)
    {
        *truncated = false;
    }
    val++;
    size_t pos = 0U;
    while (*val != '\0' && *val != '"')
    {
        char c = *val++;
        if (c == '\\' && *val != '\0')
        {
            char esc = *val++;
            switch (esc)
            {
                case '"':  c = '"';  break;
                case '\\': c = '\\'; break;
                case '/':  c = '/';  break;
                case 'b':  c = '\b'; break;
                case 'f':  c = '\f'; break;
                case 'n':  c = '\n'; break;
                case 'r':  c = '\r'; break;
                case 't':  c = '\t'; break;
                default:   c = esc;  break;
            }
        }
        if (pos + 1U < outCap)
        {
            out[pos++] = c;
        }
        else if (truncated != NULL)
        {
            *truncated = true;
        }
    }
    out[pos] = '\0';
    return (*val == '"');
}

static bool ParseBoolToken(const char *s, bool *out)
{
    if ((s == NULL) || (out == NULL))
    {
        return false;
    }
    s = SkipWs(s);
    if ((strncasecmp(s, "true", 4) == 0) || (strcmp(s, "1") == 0) ||
        (strcasecmp(s, "on") == 0) || (strcasecmp(s, "yes") == 0) ||
        (strcasecmp(s, "run") == 0))
    {
        *out = true;
        return true;
    }
    if ((strncasecmp(s, "false", 5) == 0) || (strcmp(s, "0") == 0) ||
        (strcasecmp(s, "off") == 0) || (strcasecmp(s, "no") == 0) ||
        (strcasecmp(s, "stop") == 0))
    {
        *out = false;
        return true;
    }
    return false;
}

static bool GetParamStr(bool isJson, const char *key, char *out, size_t outCap, bool *truncated = NULL)
{
    if ((out == NULL) || (outCap == 0U))
    {
        return false;
    }
    if (truncated != NULL)
    {
        *truncated = false;
    }
    out[0] = '\0';

    if (isJson)
    {
        const char *val = JsonFindValue(s_bodyBuf, key);
        if (val != NULL)
        {
            return ParseJsonStrVal(val, out, outCap, truncated);
        }
        return false;
    }

    if (s_server.hasArg(key))
    {
        const String &v = s_server.arg(key);
        size_t len = v.length();
        if (len >= outCap)
        {
            len = outCap - 1U;
            if (truncated != NULL)
            {
                *truncated = true;
            }
        }
        if (len > 0U)
        {
            memcpy(out, v.c_str(), len);
        }
        out[len] = '\0';
        return true;
    }
    return false;
}

static bool GetParamBool(bool isJson, const char *key, bool *out)
{
    if (isJson)
    {
        const char *val = JsonFindValue(s_bodyBuf, key);
        if (val == NULL)
        {
            return false;
        }
        if (strncmp(val, "true", 4) == 0 || *val == '1')
        {
            *out = true;
            return true;
        }
        if (strncmp(val, "false", 5) == 0 || *val == '0')
        {
            *out = false;
            return true;
        }
        if (*val == '"')
        {
            char tmp[16];
            if (ParseJsonStrVal(val, tmp, sizeof(tmp)))
            {
                return ParseBoolToken(tmp, out);
            }
        }
        return false;
    }

    char tmp[16];
    if (GetParamStr(false, key, tmp, sizeof(tmp)))
    {
        return ParseBoolToken(tmp, out);
    }
    return false;
}

static bool GetParamInt(bool isJson, const char *key, long *out)
{
    const char *p = NULL;
    char tmp[24];

    if (isJson)
    {
        p = JsonFindValue(s_bodyBuf, key);
        if (p == NULL)
        {
            return false;
        }
        if (*p == '"')
        {
            if (!ParseJsonStrVal(p, tmp, sizeof(tmp)))
            {
                return false;
            }
            p = tmp;
        }
    }
    else
    {
        if (!GetParamStr(false, key, tmp, sizeof(tmp)))
        {
            return false;
        }
        p = tmp;
    }

    char *endp = NULL;
    long v = strtol(p, &endp, 10);
    if (endp == p)
    {
        return false;
    }
    *out = v;
    return true;
}

/* -------------------------------------------------------------------------- */
/* Deferred actions (~300 ms flush window)                                    */
/* -------------------------------------------------------------------------- */

static void ScheduleDeferred(DeferredAction_t action)
{
    s_deferredAction = action;
    s_deferredStartMs = millis();
}

static void SyncAndApplyWirelessNow(void)
{
    WirelessMgr_GetStatus(&s_wlReq);
    if (EspClient_WirelessSync(&s_wlReq, &s_wlCfg) == ESP_CLI_OK)
    {
        WirelessMgr_ApplyConfig(&s_wlCfg);
    }
}

static void ExecuteDeferredIfDue(void)
{
    if (s_deferredAction == DEFERRED_NONE)
    {
        return;
    }
    if ((uint32_t)(millis() - s_deferredStartMs) < WEB_DEFERRED_DELAY_MS)
    {
        return;
    }

    DeferredAction_t act = s_deferredAction;
    s_deferredAction = DEFERRED_NONE;

    if (act == DEFERRED_CFG_RESET)
    {
        EspClientResult_t res = EspClient_CfgReset();
        Serial.printf("[WEB] Deferred CfgReset -> %s\r\n", ResultToStr(res));
        if (res == ESP_CLI_OK)
        {
            SyncAndApplyWirelessNow();
        }
    }
    else if (act == DEFERRED_SET_WIRELESS)
    {
        uint32_t seq = 0U;
        EspClientResult_t res = EspClient_SetWirelessConfig(&s_pendingWlReq, &seq);
        Serial.printf("[WEB] Deferred SetWirelessConfig -> %s (seq=%lu)\r\n",
                      ResultToStr(res), (unsigned long)seq);
        if (res == ESP_CLI_OK)
        {
            SyncAndApplyWirelessNow();
        }
    }
}

/* -------------------------------------------------------------------------- */
/* Route handlers                                                             */
/* -------------------------------------------------------------------------- */

static void HandleRoot(void)
{
    s_server.sendHeader("Cache-Control", "no-store");
    s_server.send_P(200, "text/html; charset=utf-8", INDEX_HTML);
}

static void HandleGetState(void)
{
    EspClientResult_t res = EspClient_GetStatus(&s_status);
    if (res != ESP_CLI_OK)
    {
        SendSpiError(res);
        return;
    }

    size_t pos = 0U;
    s_jsonBuf[0] = '\0';
    JsonAppendf(s_jsonBuf, sizeof(s_jsonBuf), &pos,
                "{\"acqActive\":%s,\"sdFlags\":%u,"
                "\"sdReady\":%s,\"sdSafeToRemove\":%s,\"sdAlarm\":%s,"
                "\"queueEmpty\":%s,\"queueFull\":%s,\"queueHigh\":%s,"
                "\"activePorts\":%u,\"activeAlarms\":%u,"
                "\"uptimeMs\":%lu,\"generalMask\":%lu,"
                "\"rxFrames\":%lu,\"txFrames\":%lu,\"errSum\":%lu,"
                "\"linkState\":%u}",
                (s_status.acqActive != 0U) ? "true" : "false",
                (unsigned)s_status.sdFlags,
                ((s_status.sdFlags & ESP_SD_FLAG_READY) != 0U) ? "true" : "false",
                ((s_status.sdFlags & ESP_SD_FLAG_SAFE_TO_REMOVE) != 0U) ? "true" : "false",
                ((s_status.sdFlags & ESP_SD_FLAG_STORAGE_ALARM) != 0U) ? "true" : "false",
                ((s_status.sdFlags & ESP_SD_FLAG_QUEUE_EMPTY) != 0U) ? "true" : "false",
                ((s_status.sdFlags & ESP_SD_FLAG_QUEUE_FULL) != 0U) ? "true" : "false",
                ((s_status.sdFlags & ESP_SD_FLAG_QUEUE_HIGH) != 0U) ? "true" : "false",
                (unsigned)s_status.activePorts,
                (unsigned)s_status.activeAlarms,
                (unsigned long)s_status.uptimeMs,
                (unsigned long)s_status.generalMask,
                (unsigned long)s_status.rxFrames,
                (unsigned long)s_status.txFrames,
                (unsigned long)s_status.errSum,
                (unsigned)s_status.linkState);
    SendJson(200, s_jsonBuf);
}

static void HandleGetAlarms(void)
{
    EspClientResult_t res = EspClient_GetAlarms(&s_alarms);
    if (res != ESP_CLI_OK)
    {
        SendSpiError(res);
        return;
    }

    size_t pos = 0U;
    s_jsonBuf[0] = '\0';
    JsonAppendf(s_jsonBuf, sizeof(s_jsonBuf), &pos,
                "{\"generalMask\":%lu,\"activeCount\":%u,\"packedCount\":%u,\"items\":[",
                (unsigned long)s_alarms.generalMask,
                (unsigned)s_alarms.activeCount,
                (unsigned)s_alarms.packedCount);

    for (uint8_t i = 0U; i < s_alarms.packedCount && i < ESP_CLIENT_MAX_ALARMS; i++)
    {
        if (i > 0U)
        {
            JsonAppendChar(s_jsonBuf, sizeof(s_jsonBuf), &pos, ',');
        }
        JsonAppendf(s_jsonBuf, sizeof(s_jsonBuf), &pos,
                    "{\"isGeneral\":%s,\"port\":%u,\"label\":",
                    (s_alarms.items[i].isGeneral != 0U) ? "true" : "false",
                    (unsigned)s_alarms.items[i].port);
        JsonAppendEscapedStr(s_jsonBuf, sizeof(s_jsonBuf), &pos,
                             s_alarms.items[i].label,
                             sizeof(s_alarms.items[i].label));
        JsonAppendChar(s_jsonBuf, sizeof(s_jsonBuf), &pos, '}');
    }
    JsonAppendRaw(s_jsonBuf, sizeof(s_jsonBuf), &pos, "]}");
    SendJson(200, s_jsonBuf);
}

static void HandleGetConfig(void)
{
    EspClientResult_t res = EspClient_GetConfig(&s_config);
    if (res != ESP_CLI_OK)
    {
        SendSpiError(res);
        return;
    }

    size_t pos = 0U;
    s_jsonBuf[0] = '\0';
    JsonAppendf(s_jsonBuf, sizeof(s_jsonBuf), &pos,
                "{\"totalPorts\":%u,\"ports\":[",
                (unsigned)s_config.totalPorts);

    for (uint8_t i = 0U; i < s_config.totalPorts && i < ESP_CLIENT_MAX_PORTS; i++)
    {
        const EspPortCfgEntry_t *p = &s_config.ports[i];
        if (i > 0U)
        {
            JsonAppendChar(s_jsonBuf, sizeof(s_jsonBuf), &pos, ',');
        }
        JsonAppendf(s_jsonBuf, sizeof(s_jsonBuf), &pos,
                    "{\"port\":%u,\"active\":%s,\"driverId\":%u,"
                    "\"transportMode\":%u,\"nodeId\":%u,\"flags\":%u,"
                    "\"customNodeId\":%s,\"ethEndpoint\":%s}",
                    (unsigned)p->portIdx,
                    (p->active != 0U) ? "true" : "false",
                    (unsigned)p->driverId,
                    (unsigned)p->transportMode,
                    (unsigned)p->nodeId,
                    (unsigned)p->flags,
                    ((p->flags & ESP_CFG_FLAG_CUSTOM_NODE_ID) != 0U) ? "true" : "false",
                    ((p->flags & ESP_CFG_FLAG_ETH_ENDPOINT) != 0U) ? "true" : "false");
    }
    JsonAppendRaw(s_jsonBuf, sizeof(s_jsonBuf), &pos, "]}");
    SendJson(200, s_jsonBuf);
}

static void HandleGetDrivers(void)
{
    EspClientResult_t res = EspClient_ListDrivers(&s_drivers);
    if (res != ESP_CLI_OK)
    {
        SendSpiError(res);
        return;
    }

    size_t pos = 0U;
    s_jsonBuf[0] = '\0';
    JsonAppendf(s_jsonBuf, sizeof(s_jsonBuf), &pos,
                "{\"count\":%u,\"items\":[",
                (unsigned)s_drivers.packedCount);

    for (uint8_t i = 0U; i < s_drivers.packedCount && i < ESP_CLIENT_MAX_DRIVERS; i++)
    {
        if (i > 0U)
        {
            JsonAppendChar(s_jsonBuf, sizeof(s_jsonBuf), &pos, ',');
        }
        JsonAppendf(s_jsonBuf, sizeof(s_jsonBuf), &pos,
                    "{\"id\":%u,\"name\":",
                    (unsigned)s_drivers.items[i].id);
        JsonAppendEscapedStr(s_jsonBuf, sizeof(s_jsonBuf), &pos,
                             s_drivers.items[i].shortName,
                             sizeof(s_drivers.items[i].shortName));
        JsonAppendChar(s_jsonBuf, sizeof(s_jsonBuf), &pos, '}');
    }
    JsonAppendRaw(s_jsonBuf, sizeof(s_jsonBuf), &pos, "]}");
    SendJson(200, s_jsonBuf);
}

static void AppendDeviceArray(char *buf, size_t cap, size_t *pos,
                              const EspWirelessDev_t *devs, uint8_t count)
{
    JsonAppendChar(buf, cap, pos, '[');
    for (uint8_t i = 0U; i < count; i++)
    {
        if (i > 0U)
        {
            JsonAppendChar(buf, cap, pos, ',');
        }
        JsonAppendf(buf, cap, pos,
                    "{\"mac\":\"%02X:%02X:%02X:%02X:%02X:%02X\","
                    "\"ip\":\"%u.%u.%u.%u\",\"rssi\":%d,\"flags\":%u,\"name\":",
                    devs[i].mac[0], devs[i].mac[1], devs[i].mac[2],
                    devs[i].mac[3], devs[i].mac[4], devs[i].mac[5],
                    (unsigned)devs[i].ip[0], (unsigned)devs[i].ip[1],
                    (unsigned)devs[i].ip[2], (unsigned)devs[i].ip[3],
                    (int)devs[i].rssi,
                    (unsigned)devs[i].flags);
        JsonAppendEscapedStr(buf, cap, pos, devs[i].name, sizeof(devs[i].name));
        JsonAppendChar(buf, cap, pos, '}');
    }
    JsonAppendChar(buf, cap, pos, ']');
}

static void HandleGetWireless(void)
{
    WirelessMgr_GetStatus(&s_wlReq);
    EspClientResult_t res = EspClient_WirelessSync(&s_wlReq, &s_wlCfg);
    if (res != ESP_CLI_OK)
    {
        SendSpiError(res);
        return;
    }

    size_t pos = 0U;
    s_jsonBuf[0] = '\0';
    JsonAppendf(s_jsonBuf, sizeof(s_jsonBuf), &pos,
                "{\"wifiEnabled\":%s,\"bleEnabled\":%s,\"wifiMode\":%u,\"ssid\":",
                ((s_wlCfg.flags & ESP_CLIENT_WL_CFG_WIFI_EN) != 0U) ? "true" : "false",
                ((s_wlCfg.flags & ESP_CLIENT_WL_CFG_BLE_EN) != 0U) ? "true" : "false",
                (unsigned)s_wlCfg.wifiMode);
    JsonAppendEscapedStr(s_jsonBuf, sizeof(s_jsonBuf), &pos,
                         s_wlCfg.ssid, sizeof(s_wlCfg.ssid));
    JsonAppendf(s_jsonBuf, sizeof(s_jsonBuf), &pos,
                ",\"hasPass\":%s,\"bleName\":",
                (s_wlCfg.passLen > 0U) ? "true" : "false");
    JsonAppendEscapedStr(s_jsonBuf, sizeof(s_jsonBuf), &pos,
                         s_wlCfg.bleName, sizeof(s_wlCfg.bleName));
    JsonAppendf(s_jsonBuf, sizeof(s_jsonBuf), &pos,
                ",\"wifiUp\":%s,\"bleUp\":%s,\"staConnected\":%s,"
                "\"lastErr\":%u,\"desiredCfgSeq\":%lu,\"appliedCfgSeq\":%lu,"
                "\"ip\":\"%u.%u.%u.%u\","
                "\"mac\":\"%02X:%02X:%02X:%02X:%02X:%02X\","
                "\"wifiClients\":%u,\"bleClients\":%u,\"wifiDevices\":",
                ((s_wlReq.flags & ESP_CLIENT_WL_FLAG_WIFI_UP) != 0U) ? "true" : "false",
                ((s_wlReq.flags & ESP_CLIENT_WL_FLAG_BLE_UP) != 0U) ? "true" : "false",
                ((s_wlReq.flags & ESP_CLIENT_WL_FLAG_STA_CONN) != 0U) ? "true" : "false",
                (unsigned)s_wlReq.lastErr,
                (unsigned long)s_wlCfg.desiredCfgSeq,
                (unsigned long)s_wlReq.appliedCfgSeq,
                (unsigned)s_wlReq.ownIp[0], (unsigned)s_wlReq.ownIp[1],
                (unsigned)s_wlReq.ownIp[2], (unsigned)s_wlReq.ownIp[3],
                s_wlReq.ownMac[0], s_wlReq.ownMac[1], s_wlReq.ownMac[2],
                s_wlReq.ownMac[3], s_wlReq.ownMac[4], s_wlReq.ownMac[5],
                (unsigned)s_wlReq.wifiClients,
                (unsigned)s_wlReq.bleClients);

    uint8_t wn = WirelessMgr_GetWifiDevices(s_wlDevs, ESP_CLIENT_WIRELESS_MAX_DEVS);
    AppendDeviceArray(s_jsonBuf, sizeof(s_jsonBuf), &pos, s_wlDevs, wn);

    JsonAppendRaw(s_jsonBuf, sizeof(s_jsonBuf), &pos, ",\"bleDevices\":");
    uint8_t bn = WirelessMgr_GetBleDevices(s_wlDevs, ESP_CLIENT_WIRELESS_MAX_DEVS);
    AppendDeviceArray(s_jsonBuf, sizeof(s_jsonBuf), &pos, s_wlDevs, bn);

    JsonAppendChar(s_jsonBuf, sizeof(s_jsonBuf), &pos, '}');
    SendJson(200, s_jsonBuf);
}

static void HandleGetRtc(void)
{
    EspClientResult_t res = EspClient_GetRtc(&s_rtc);
    if (res != ESP_CLI_OK)
    {
        SendSpiError(res);
        return;
    }

    size_t pos = 0U;
    s_jsonBuf[0] = '\0';
    JsonAppendf(s_jsonBuf, sizeof(s_jsonBuf), &pos,
                "{\"year\":%u,\"month\":%u,\"day\":%u,"
                "\"hours\":%u,\"minutes\":%u,\"seconds\":%u,"
                "\"dayOfWeek\":%u,\"valid\":%s}",
                (unsigned)s_rtc.year,
                (unsigned)s_rtc.month,
                (unsigned)s_rtc.day,
                (unsigned)s_rtc.hours,
                (unsigned)s_rtc.minutes,
                (unsigned)s_rtc.seconds,
                (unsigned)s_rtc.dayOfWeek,
                (s_rtc.valid != 0U) ? "true" : "false");
    SendJson(200, s_jsonBuf);
}

static void HandlePostAcq(void)
{
    bool isJson = LoadPlainBody();
    bool run = false;
    bool got = GetParamBool(isJson, "run", &run);
    if (!got)
    {
        got = GetParamBool(isJson, "state", &run);
    }
    if (!got)
    {
        SendError(400, "missing run/state", 1);
        return;
    }

    uint8_t outState = 0U;
    EspClientResult_t res = EspClient_AcqSet(run, &outState);
    if (res != ESP_CLI_OK)
    {
        SendSpiError(res);
        return;
    }

    size_t pos = 0U;
    s_jsonBuf[0] = '\0';
    JsonAppendf(s_jsonBuf, sizeof(s_jsonBuf), &pos,
                "{\"ok\":true,\"acqActive\":%s}",
                (outState != 0U) ? "true" : "false");
    SendJson(200, s_jsonBuf);
}

static void HandlePostPort(void)
{
    bool isJson = LoadPlainBody();
    long portIdx = -1;
    if (!GetParamInt(isJson, "port", &portIdx) &&
        !GetParamInt(isJson, "portIdx", &portIdx))
    {
        SendError(400, "missing port", 1);
        return;
    }
    if (portIdx < 0 || portIdx >= (long)ESP_CLIENT_MAX_PORTS)
    {
        SendError(400, "invalid port", 2);
        return;
    }

    bool active = false;
    if (!GetParamBool(isJson, "active", &active))
    {
        SendError(400, "missing active", 3);
        return;
    }

    long driverId = 0;
    long transportMode = 0;
    long nodeId = 0;
    long flags = 0;
    (void)GetParamInt(isJson, "driverId", &driverId);
    (void)GetParamInt(isJson, "transportMode", &transportMode);
    (void)GetParamInt(isJson, "nodeId", &nodeId);
    (void)GetParamInt(isJson, "flags", &flags);

    if (driverId < 0 || driverId > 255 ||
        transportMode < 0 || transportMode > 255 ||
        nodeId < 0 || nodeId > 65535 ||
        flags < 0 || flags > 255)
    {
        SendError(400, "out of range field", 4);
        return;
    }

    EspPortCfgEntry_t entry;
    memset(&entry, 0, sizeof(entry));
    entry.portIdx       = (uint8_t)portIdx;
    entry.active        = active ? 1U : 0U;
    entry.driverId      = (uint8_t)driverId;
    entry.transportMode = (uint8_t)transportMode;
    entry.nodeId        = (uint16_t)nodeId;
    entry.flags         = (uint8_t)flags;

    EspClientResult_t res = EspClient_SetPortConfig(&entry);
    if (res != ESP_CLI_OK)
    {
        SendSpiError(res);
        return;
    }

    size_t pos = 0U;
    s_jsonBuf[0] = '\0';
    JsonAppendf(s_jsonBuf, sizeof(s_jsonBuf), &pos,
                "{\"ok\":true,\"port\":%u,\"active\":%s,\"driverId\":%u}",
                (unsigned)entry.portIdx,
                (entry.active != 0U) ? "true" : "false",
                (unsigned)entry.driverId);
    SendJson(200, s_jsonBuf);
}

static const char *ParityToStr(uint8_t parity)
{
    if (parity == 1U)
    {
        return "E";
    }
    if (parity == 2U)
    {
        return "O";
    }
    return "N";
}

static bool ParseParityStr(const char *s, uint8_t *out)
{
    if ((s == NULL) || (out == NULL))
    {
        return false;
    }
    if ((strcasecmp(s, "N") == 0) || (strcasecmp(s, "NONE") == 0))
    {
        *out = 0U;
        return true;
    }
    if ((strcasecmp(s, "E") == 0) || (strcasecmp(s, "EVEN") == 0))
    {
        *out = 1U;
        return true;
    }
    if ((strcasecmp(s, "O") == 0) || (strcasecmp(s, "ODD") == 0))
    {
        *out = 2U;
        return true;
    }
    return false;
}

static bool ParseEthModeStr(const char *s, uint8_t *out)
{
    if ((s == NULL) || (out == NULL))
    {
        return false;
    }
    if (strcasecmp(s, "TCP") == 0)
    {
        *out = 0U;
        return true;
    }
    if (strcasecmp(s, "UDP") == 0)
    {
        *out = 1U;
        return true;
    }
    return false;
}

static bool ParseIpv4(const char *s, uint8_t out[4])
{
    if ((s == NULL) || (out == NULL))
    {
        return false;
    }

    const char *p = s;
    for (int i = 0; i < 4; i++)
    {
        if (!isdigit((unsigned char)*p))
        {
            return false;
        }
        unsigned long val = 0UL;
        int digits = 0;
        while (isdigit((unsigned char)*p))
        {
            val = val * 10UL + (unsigned long)(*p - '0');
            if ((++digits > 3) || (val > 255UL))
            {
                return false;
            }
            p++;
        }
        out[i] = (uint8_t)val;
        if (i < 3)
        {
            if (*p != '.')
            {
                return false;
            }
            p++;
        }
    }
    return (*p == '\0');
}

static void JsonAppendEscapedBytes(char *buf, size_t cap, size_t *pos,
                                   const uint8_t *data, size_t len)
{
    JsonAppendChar(buf, cap, pos, '"');
    if (data != NULL)
    {
        for (size_t i = 0U; i < len; i++)
        {
            unsigned char c = data[i];
            switch (c)
            {
                case '"':  JsonAppendRaw(buf, cap, pos, "\\\""); break;
                case '\\': JsonAppendRaw(buf, cap, pos, "\\\\"); break;
                case '\b': JsonAppendRaw(buf, cap, pos, "\\b");  break;
                case '\f': JsonAppendRaw(buf, cap, pos, "\\f");  break;
                case '\n': JsonAppendRaw(buf, cap, pos, "\\n");  break;
                case '\r': JsonAppendRaw(buf, cap, pos, "\\r");  break;
                case '\t': JsonAppendRaw(buf, cap, pos, "\\t");  break;
                default:
                    if ((c < 0x20U) || (c >= 0x7FU))
                    {
                        JsonAppendf(buf, cap, pos, "\\u%04x", (unsigned)c);
                    }
                    else
                    {
                        JsonAppendChar(buf, cap, pos, (char)c);
                    }
                    break;
            }
        }
    }
    JsonAppendChar(buf, cap, pos, '"');
}

static void HandleGetPortComm(void)
{
    if (!s_server.hasArg("port"))
    {
        SendError(400, "missing port", 1);
        return;
    }
    const String &portArg = s_server.arg("port");
    char *endp = NULL;
    long portIdx = strtol(portArg.c_str(), &endp, 10);
    if ((endp == portArg.c_str()) || (*endp != '\0') ||
        (portIdx < 0) || (portIdx >= WEB_TOTAL_PORTS))
    {
        SendError(400, "invalid port", 2);
        return;
    }

    EspClientResult_t res = EspClient_GetPortComm((uint8_t)portIdx, &s_portComm);
    if (res != ESP_CLI_OK)
    {
        SendSpiError(res);
        return;
    }

    size_t pos = 0U;
    s_jsonBuf[0] = '\0';
    JsonAppendf(s_jsonBuf, sizeof(s_jsonBuf), &pos,
                "{\"port\":%u,\"transportMode\":%u,\"baud\":%lu,\"dataBits\":%u,"
                "\"parity\":\"%s\",\"stopBits\":%u,\"nodeId\":%u,"
                "\"ip\":\"%u.%u.%u.%u\",\"remotePort\":%u,\"localPort\":%u,"
                "\"ethMode\":\"%s\"}",
                (unsigned)s_portComm.portIdx,
                (unsigned)s_portComm.transportMode,
                (unsigned long)s_portComm.baud,
                (unsigned)s_portComm.dataBits,
                ParityToStr(s_portComm.parity),
                (unsigned)s_portComm.stopBits,
                (unsigned)s_portComm.nodeId,
                (unsigned)s_portComm.ip[0],
                (unsigned)s_portComm.ip[1],
                (unsigned)s_portComm.ip[2],
                (unsigned)s_portComm.ip[3],
                (unsigned)s_portComm.remotePort,
                (unsigned)s_portComm.localPort,
                (s_portComm.ethMode == 1U) ? "UDP" : "TCP");
    SendJson(200, s_jsonBuf);
}

static void HandlePostPortComm(void)
{
    bool isJson = LoadPlainBody();
    long portIdx = -1;
    if (!GetParamInt(isJson, "port", &portIdx) ||
        (portIdx < 0) || (portIdx >= WEB_TOTAL_PORTS))
    {
        SendError(400, "invalid port", 1);
        return;
    }

    EspClientResult_t res = EspClient_GetPortComm((uint8_t)portIdx, &s_portComm);
    if (res != ESP_CLI_OK)
    {
        SendSpiError(res);
        return;
    }

    long val = 0;
    if (GetParamInt(isJson, "baud", &val))
    {
        if (val < 1200 || val > 921600)
        {
            SendError(400, "invalid baud", 2);
            return;
        }
        s_portComm.baud = (uint32_t)val;
    }

    if (GetParamInt(isJson, "dataBits", &val))
    {
        if (val != 7 && val != 8)
        {
            SendError(400, "invalid dataBits", 3);
            return;
        }
        s_portComm.dataBits = (uint8_t)val;
    }

    char tok[24];
    if (GetParamStr(isJson, "parity", tok, sizeof(tok)))
    {
        uint8_t p = 0U;
        if (!ParseParityStr(tok, &p))
        {
            SendError(400, "invalid parity", 4);
            return;
        }
        s_portComm.parity = p;
    }

    if (GetParamInt(isJson, "stopBits", &val))
    {
        if (val != 1 && val != 2)
        {
            SendError(400, "invalid stopBits", 5);
            return;
        }
        s_portComm.stopBits = (uint8_t)val;
    }

    if (GetParamInt(isJson, "nodeId", &val))
    {
        if (val < 0 || val > 65535)
        {
            SendError(400, "invalid nodeId", 6);
            return;
        }
        s_portComm.nodeId = (uint16_t)val;
    }

    if (GetParamStr(isJson, "ip", tok, sizeof(tok)) && (tok[0] != '\0'))
    {
        uint8_t parsedIp[4];
        if (!ParseIpv4(tok, parsedIp))
        {
            SendError(400, "invalid ip", 7);
            return;
        }
        memcpy(s_portComm.ip, parsedIp, 4U);
    }

    if (GetParamInt(isJson, "remotePort", &val))
    {
        if (val < 0 || val > 65535)
        {
            SendError(400, "invalid remotePort", 8);
            return;
        }
        s_portComm.remotePort = (uint16_t)val;
    }

    if (GetParamInt(isJson, "localPort", &val))
    {
        if (val < 0 || val > 65535)
        {
            SendError(400, "invalid localPort", 9);
            return;
        }
        s_portComm.localPort = (uint16_t)val;
    }

    if (GetParamStr(isJson, "ethMode", tok, sizeof(tok)))
    {
        uint8_t em = 0U;
        if (!ParseEthModeStr(tok, &em))
        {
            SendError(400, "invalid ethMode", 10);
            return;
        }
        s_portComm.ethMode = em;
    }

    res = EspClient_SetPortComm(&s_portComm);
    if (res != ESP_CLI_OK)
    {
        if ((res == ESP_CLI_ERR_STATUS) &&
            (EspClient_GetLastMcuStatus() == ESP_ST_ERR_ARG))
        {
            SendError(400, "rejected by STM32", (int)ESP_ST_ERR_ARG);
            return;
        }
        SendSpiError(res);
        return;
    }

    size_t pos = 0U;
    s_jsonBuf[0] = '\0';
    JsonAppendf(s_jsonBuf, sizeof(s_jsonBuf), &pos,
                "{\"ok\":true,\"port\":%u,\"savedToRam\":true}",
                (unsigned)portIdx);
    SendJson(200, s_jsonBuf);
}

static int HexNibbleVal(char c)
{
    if ((c >= '0') && (c <= '9'))
    {
        return (int)(c - '0');
    }
    if ((c >= 'a') && (c <= 'f'))
    {
        return (int)(c - 'a' + 10);
    }
    if ((c >= 'A') && (c <= 'F'))
    {
        return (int)(c - 'A' + 10);
    }
    return -1;
}

static bool IsHexDelim(char c)
{
    return (c == ' ') || (c == '\t') || (c == '\r') ||
           (c == '\n') || (c == ',') || (c == ':');
}

/* Returns 0 on OK, -1 on invalid syntax, -2 on overflow (> maxOut). */
static int ParseHexBytes(const char *src, uint8_t *out, size_t maxOut, size_t *outLen)
{
    if ((src == NULL) || (out == NULL) || (outLen == NULL))
    {
        return -1;
    }

    size_t len = 0U;
    const char *p = src;
    while (*p != '\0')
    {
        while (IsHexDelim(*p))
        {
            p++;
        }
        if (*p == '\0')
        {
            break;
        }

        const char *tokStart = p;
        if ((p[0] == '0') && ((p[1] == 'x') || (p[1] == 'X')))
        {
            p += 2;
            if (IsHexDelim(*p) || (*p == '\0'))
            {
                return -1;
            }
            tokStart = p;
        }

        size_t nibbles = 0U;
        while ((*p != '\0') && !IsHexDelim(*p))
        {
            if (HexNibbleVal(*p) < 0)
            {
                return -1;
            }
            nibbles++;
            p++;
        }

        if ((nibbles == 0U) || ((nibbles & 1U) != 0U))
        {
            return -1;
        }

        for (size_t i = 0U; i < nibbles; i += 2U)
        {
            if (len >= maxOut)
            {
                return -2;
            }
            int hi = HexNibbleVal(tokStart[i]);
            int lo = HexNibbleVal(tokStart[i + 1U]);
            out[len++] = (uint8_t)(((unsigned)hi << 4) | (unsigned)lo);
        }
    }

    *outLen = len;
    return 0;
}

static void HandlePostPortCmd(void)
{
    bool isJson = LoadPlainBody();
    long portIdx = -1;
    if (!GetParamInt(isJson, "port", &portIdx) ||
        (portIdx < 0) || (portIdx >= WEB_TOTAL_PORTS))
    {
        SendError(400, "invalid port", 1);
        return;
    }

    char modeStr[12];
    bool cmdModeHex = false;
    if (GetParamStr(isJson, "mode", modeStr, sizeof(modeStr)) && (modeStr[0] != '\0'))
    {
        if (strcasecmp(modeStr, "HEX") == 0)
        {
            cmdModeHex = true;
        }
        else if (strcasecmp(modeStr, "ASCII") != 0)
        {
            SendError(400, "invalid mode", 4);
            return;
        }
    }

    char initModeStr[12];
    bool initModeHex = true;
    if (GetParamStr(isJson, "initMode", initModeStr, sizeof(initModeStr)) && (initModeStr[0] != '\0'))
    {
        if (strcasecmp(initModeStr, "ASCII") == 0)
        {
            initModeHex = false;
        }
        else if (strcasecmp(initModeStr, "HEX") != 0)
        {
            SendError(400, "invalid initMode", 5);
            return;
        }
    }

    bool initTrunc = false;
    s_initRawBuf[0] = '\0';
    (void)GetParamStr(isJson, "initCmd", s_initRawBuf, sizeof(s_initRawBuf), &initTrunc);
    if (initTrunc)
    {
        SendError(400, "initCmd too long", 9);
        return;
    }

    bool cmdTrunc = false;
    s_cmdRawBuf[0] = '\0';
    (void)GetParamStr(isJson, "cmd", s_cmdRawBuf, sizeof(s_cmdRawBuf), &cmdTrunc);
    if (cmdTrunc)
    {
        SendError(400, "cmd too long", 10);
        return;
    }

    char leStr[12];
    const char *suffix = "\r\n";
    if (GetParamStr(isJson, "lineEnding", leStr, sizeof(leStr)))
    {
        if (strcasecmp(leStr, "CR") == 0)
        {
            suffix = "\r";
        }
        else if (strcasecmp(leStr, "LF") == 0)
        {
            suffix = "\n";
        }
        else if (strcasecmp(leStr, "CRLF") == 0)
        {
            suffix = "\r\n";
        }
        else if (strcasecmp(leStr, "NONE") == 0)
        {
            suffix = "";
        }
        else
        {
            SendError(400, "invalid lineEnding", 3);
            return;
        }
    }

    size_t txLen = 0U;
    if (initModeHex)
    {
        size_t initLen = 0U;
        int rc = ParseHexBytes(s_initRawBuf, s_cmdTxBuf, sizeof(s_cmdTxBuf), &initLen);
        if (rc == -2)
        {
            SendError(400, "tx payload exceeds 64 bytes", 6);
            return;
        }
        if (rc != 0)
        {
            SendError(400, "invalid initCmd hex", 7);
            return;
        }
        txLen = initLen;
    }
    else
    {
        size_t initLen = strlen(s_initRawBuf);
        if (initLen > sizeof(s_cmdTxBuf))
        {
            SendError(400, "tx payload exceeds 64 bytes", 6);
            return;
        }
        if (initLen > 0U)
        {
            memcpy(s_cmdTxBuf, s_initRawBuf, initLen);
            txLen = initLen;
        }
    }

    if (cmdModeHex)
    {
        size_t cmdLen = 0U;
        int rc = ParseHexBytes(s_cmdRawBuf, s_cmdTxBuf + txLen,
                               sizeof(s_cmdTxBuf) - txLen, &cmdLen);
        if (rc == -2)
        {
            SendError(400, "tx payload exceeds 64 bytes", 6);
            return;
        }
        if (rc != 0)
        {
            SendError(400, "invalid cmd hex", 8);
            return;
        }
        txLen += cmdLen;
    }
    else
    {
        size_t cmdLen = strlen(s_cmdRawBuf);
        if (cmdLen > (sizeof(s_cmdTxBuf) - txLen))
        {
            SendError(400, "tx payload exceeds 64 bytes", 6);
            return;
        }
        if (cmdLen > 0U)
        {
            memcpy(s_cmdTxBuf + txLen, s_cmdRawBuf, cmdLen);
            txLen += cmdLen;
        }
    }

    size_t sufLen = strlen(suffix);
    if (sufLen > (sizeof(s_cmdTxBuf) - txLen))
    {
        SendError(400, "tx payload exceeds 64 bytes", 6);
        return;
    }
    if (sufLen > 0U)
    {
        memcpy(s_cmdTxBuf + txLen, suffix, sufLen);
        txLen += sufLen;
    }

    if (txLen == 0U)
    {
        SendError(400, "empty command payload", 2);
        return;
    }

    long timeoutArg = 500;
    (void)GetParamInt(isJson, "timeoutMs", &timeoutArg);
    if (timeoutArg <= 0)
    {
        timeoutArg = 500;
    }
    uint32_t timeoutMs = (uint32_t)timeoutArg;
    if (timeoutMs > WEB_CMD_MAX_TIMEOUT_MS)
    {
        timeoutMs = WEB_CMD_MAX_TIMEOUT_MS;
    }

    uint32_t startMs = millis();
    EspClientResult_t res = EspClient_PortCustomCmd((uint8_t)portIdx,
                                                    s_cmdTxBuf,
                                                    (uint16_t)txLen,
                                                    (uint16_t)timeoutMs);
    if (res != ESP_CLI_OK)
    {
        if ((res == ESP_CLI_ERR_STATUS) &&
            (EspClient_GetLastMcuStatus() == ESP_ST_ERR_BUSY))
        {
            SendError(409, "PORT_BUSY", (int)ESP_ST_ERR_BUSY);
            return;
        }
        SendSpiError(res);
        return;
    }

    uint8_t cmdStatus = ESP_CUSTOM_ST_PENDING;
    uint16_t rspLen = 0U;
    while ((uint32_t)(millis() - startMs) < timeoutMs)
    {
        delay(WEB_CMD_POLL_STEP_MS);
        yield();
        res = EspClient_GetLastCustomRsp((uint8_t)portIdx,
                                         &cmdStatus,
                                         s_cmdRspBuf,
                                         ESP_CLIENT_CUSTOM_RSP_MAX,
                                         &rspLen);
        if (res != ESP_CLI_OK)
        {
            SendSpiError(res);
            return;
        }
        if (cmdStatus != ESP_CUSTOM_ST_PENDING)
        {
            break;
        }
    }

    uint32_t elapsedMs = (uint32_t)(millis() - startMs);
    const char *stStr = "ERR";
    if (cmdStatus == ESP_CUSTOM_ST_OK)
    {
        stStr = "OK";
    }
    else if ((cmdStatus == ESP_CUSTOM_ST_TIMEOUT) || (cmdStatus == ESP_CUSTOM_ST_PENDING))
    {
        stStr = "TIMEOUT";
    }

    size_t pos = 0U;
    s_jsonBuf[0] = '\0';
    JsonAppendf(s_jsonBuf, sizeof(s_jsonBuf), &pos,
                "{\"ok\":true,\"status\":\"%s\",\"rx\":", stStr);
    JsonAppendEscapedBytes(s_jsonBuf, sizeof(s_jsonBuf), &pos, s_cmdRspBuf, rspLen);
    JsonAppendRaw(s_jsonBuf, sizeof(s_jsonBuf), &pos, ",\"txHex\":\"");
    for (size_t i = 0U; i < txLen; i++)
    {
        if (i > 0U)
        {
            JsonAppendChar(s_jsonBuf, sizeof(s_jsonBuf), &pos, ' ');
        }
        JsonAppendf(s_jsonBuf, sizeof(s_jsonBuf), &pos, "%02X", (unsigned)s_cmdTxBuf[i]);
    }
    JsonAppendf(s_jsonBuf, sizeof(s_jsonBuf), &pos,
                "\",\"txLen\":%lu,\"elapsedMs\":%lu,\"savedToSd\":false}",
                (unsigned long)txLen, (unsigned long)elapsedMs);
    SendJson(200, s_jsonBuf);
}

static void HandlePostWireless(void)
{
    bool isJson = LoadPlainBody();

    /* Load current config so omitted fields & blank pass are preserved. */
    WirelessMgr_GetStatus(&s_wlReq);
    EspClientResult_t syncRes = EspClient_WirelessSync(&s_wlReq, &s_wlCfg);
    if (syncRes != ESP_CLI_OK)
    {
        SendSpiError(syncRes);
        return;
    }

    bool prevWifiEn = ((s_wlCfg.flags & ESP_CLIENT_WL_CFG_WIFI_EN) != 0U);
    bool prevBleEn  = ((s_wlCfg.flags & ESP_CLIENT_WL_CFG_BLE_EN) != 0U);

    EspWirelessSetReq_t req;
    memset(&req, 0, sizeof(req));
    req.flags    = s_wlCfg.flags;
    req.wifiMode = s_wlCfg.wifiMode;
    req.ssidLen  = s_wlCfg.ssidLen;
    req.passLen  = s_wlCfg.passLen;
    req.bleNameLen = s_wlCfg.bleNameLen;
    memcpy(req.ssid, s_wlCfg.ssid, sizeof(req.ssid));
    memcpy(req.pass, s_wlCfg.pass, sizeof(req.pass));
    memcpy(req.bleName, s_wlCfg.bleName, sizeof(req.bleName));
    req.saveFlag = 1U;

    bool wifiEn = prevWifiEn;
    if (GetParamBool(isJson, "wifiEnabled", &wifiEn) ||
        GetParamBool(isJson, "wifi", &wifiEn))
    {
        if (wifiEn)
        {
            req.flags |= ESP_CLIENT_WL_CFG_WIFI_EN;
        }
        else
        {
            req.flags &= (uint8_t)~ESP_CLIENT_WL_CFG_WIFI_EN;
        }
    }

    bool bleEn = prevBleEn;
    if (GetParamBool(isJson, "bleEnabled", &bleEn) ||
        GetParamBool(isJson, "ble", &bleEn))
    {
        if (bleEn)
        {
            req.flags |= ESP_CLIENT_WL_CFG_BLE_EN;
        }
        else
        {
            req.flags &= (uint8_t)~ESP_CLIENT_WL_CFG_BLE_EN;
        }
    }

    long modeInt = -1;
    char modeStr[16];
    if (GetParamInt(isJson, "wifiMode", &modeInt) ||
        GetParamInt(isJson, "mode", &modeInt))
    {
        if (modeInt < 0 || modeInt > 2)
        {
            SendError(400, "invalid wifiMode", 1);
            return;
        }
        req.wifiMode = (uint8_t)modeInt;
    }
    else if (GetParamStr(isJson, "wifiMode", modeStr, sizeof(modeStr)) ||
             GetParamStr(isJson, "mode", modeStr, sizeof(modeStr)))
    {
        if (strcasecmp(modeStr, "AP") == 0)          req.wifiMode = 0U;
        else if (strcasecmp(modeStr, "STA") == 0)    req.wifiMode = 1U;
        else if (strcasecmp(modeStr, "AP_STA") == 0 ||
                 strcasecmp(modeStr, "AP+STA") == 0) req.wifiMode = 2U;
        else
        {
            SendError(400, "invalid wifiMode", 1);
            return;
        }
    }

    char ssidBuf[33];
    if (GetParamStr(isJson, "ssid", ssidBuf, sizeof(ssidBuf)))
    {
        memset(req.ssid, 0, sizeof(req.ssid));
        req.ssidLen = (uint8_t)strlen(ssidBuf);
        if (req.ssidLen > 32U)
        {
            req.ssidLen = 32U;
        }
        memcpy(req.ssid, ssidBuf, req.ssidLen);
    }

    /* Ignore blank pass so existing WiFi password is never wiped accidentally. */
    char passBuf[65];
    if (GetParamStr(isJson, "pass", passBuf, sizeof(passBuf)))
    {
        size_t pLen = strlen(passBuf);
        if (pLen > 0U)
        {
            if (pLen > 64U)
            {
                SendError(400, "pass too long", 2);
                return;
            }
            memset(req.pass, 0, sizeof(req.pass));
            req.passLen = (uint8_t)pLen;
            memcpy(req.pass, passBuf, pLen);
        }
    }

    char bleBuf[21];
    if (GetParamStr(isJson, "bleName", bleBuf, sizeof(bleBuf)))
    {
        memset(req.bleName, 0, sizeof(req.bleName));
        req.bleNameLen = (uint8_t)strlen(bleBuf);
        if (req.bleNameLen > 20U)
        {
            req.bleNameLen = 20U;
        }
        memcpy(req.bleName, bleBuf, req.bleNameLen);
    }

    bool save = true;
    if (GetParamBool(isJson, "save", &save))
    {
        req.saveFlag = save ? 1U : 0U;
    }

    bool newWifiEn = ((req.flags & ESP_CLIENT_WL_CFG_WIFI_EN) != 0U);
    bool wifiChanged = (newWifiEn != prevWifiEn) ||
                       (req.wifiMode != s_wlCfg.wifiMode) ||
                       (req.ssidLen != s_wlCfg.ssidLen) ||
                       (memcmp(req.ssid, s_wlCfg.ssid, req.ssidLen) != 0) ||
                       (req.passLen != s_wlCfg.passLen) ||
                       (memcmp(req.pass, s_wlCfg.pass, req.passLen) != 0);

    if (wifiChanged)
    {
        s_pendingWlReq = req;
        ScheduleDeferred(DEFERRED_SET_WIRELESS);
        SendJson(200, "{\"ok\":true,\"deferred\":true,\"delayMs\":300}");
        return;
    }

    uint32_t desiredSeq = 0U;
    EspClientResult_t res = EspClient_SetWirelessConfig(&req, &desiredSeq);
    if (res != ESP_CLI_OK)
    {
        SendSpiError(res);
        return;
    }

    size_t pos = 0U;
    s_jsonBuf[0] = '\0';
    JsonAppendf(s_jsonBuf, sizeof(s_jsonBuf), &pos,
                "{\"ok\":true,\"deferred\":false,\"desiredCfgSeq\":%lu}",
                (unsigned long)desiredSeq);
    SendJson(200, s_jsonBuf);
}

static void HandlePostRtc(void)
{
    bool isJson = LoadPlainBody();
    long year = 0, month = 0, day = 0, hours = 0, minutes = 0, seconds = 0, dow = 1;

    if (!GetParamInt(isJson, "year", &year) ||
        !GetParamInt(isJson, "month", &month) ||
        !GetParamInt(isJson, "day", &day) ||
        (!GetParamInt(isJson, "hours", &hours) && !GetParamInt(isJson, "hour", &hours)) ||
        (!GetParamInt(isJson, "minutes", &minutes) && !GetParamInt(isJson, "minute", &minutes)))
    {
        SendError(400, "missing rtc fields", 1);
        return;
    }
    if (!GetParamInt(isJson, "seconds", &seconds))
    {
        (void)GetParamInt(isJson, "second", &seconds);
    }
    if (!GetParamInt(isJson, "dayOfWeek", &dow))
    {
        (void)GetParamInt(isJson, "dow", &dow);
    }

    if (year < 2000 || year > 2099 ||
        month < 1 || month > 12 ||
        day < 1 || day > 31 ||
        hours < 0 || hours > 23 ||
        minutes < 0 || minutes > 59 ||
        seconds < 0 || seconds > 59 ||
        dow < 1 || dow > 7)
    {
        SendError(400, "invalid rtc range", 2);
        return;
    }

    EspRtcDateTime_t dt;
    memset(&dt, 0, sizeof(dt));
    dt.year      = (uint16_t)year;
    dt.month     = (uint8_t)month;
    dt.day       = (uint8_t)day;
    dt.hours     = (uint8_t)hours;
    dt.minutes   = (uint8_t)minutes;
    dt.seconds   = (uint8_t)seconds;
    dt.dayOfWeek = (uint8_t)dow;

    uint8_t outValid = 0U;
    EspClientResult_t res = EspClient_SetRtc(&dt, &outValid);
    if (res != ESP_CLI_OK)
    {
        SendSpiError(res);
        return;
    }

    size_t pos = 0U;
    s_jsonBuf[0] = '\0';
    JsonAppendf(s_jsonBuf, sizeof(s_jsonBuf), &pos,
                "{\"ok\":true,\"valid\":%s}",
                (outValid != 0U) ? "true" : "false");
    SendJson(200, s_jsonBuf);
}

static void HandlePostClearAlarms(void)
{
    EspClientResult_t res = EspClient_ClearAlarms();
    if (res != ESP_CLI_OK)
    {
        SendSpiError(res);
        return;
    }
    SendJson(200, "{\"ok\":true}");
}

static void HandlePostConfigSave(void)
{
    EspClientResult_t res = EspClient_CfgSave();
    if (res != ESP_CLI_OK)
    {
        SendSpiError(res);
        return;
    }
    SendJson(200, "{\"ok\":true}");
}

static void HandlePostConfigDiscard(void)
{
    EspClientResult_t res = EspClient_CfgLoad();
    if (res != ESP_CLI_OK)
    {
        SendSpiError(res);
        return;
    }
    SendJson(200, "{\"ok\":true}");
}

static void HandlePostConfigReset(void)
{
    ScheduleDeferred(DEFERRED_CFG_RESET);
    SendJson(200, "{\"ok\":true,\"deferred\":true,\"delayMs\":300}");
}

static void HandleNotFound(void)
{
    if (s_server.method() == HTTP_OPTIONS)
    {
        s_server.sendHeader("Access-Control-Allow-Origin", "*");
        s_server.sendHeader("Access-Control-Allow-Methods", "GET, POST, OPTIONS");
        s_server.sendHeader("Access-Control-Allow-Headers", "Content-Type");
        s_server.send(204);
        return;
    }
    SendError(404, "not found", 404);
}

/* -------------------------------------------------------------------------- */
/* Public lifecycle API                                                       */
/* -------------------------------------------------------------------------- */

void WebServer_Init(void)
{
    if (s_inited)
    {
        return;
    }
    s_inited = true;
    s_running = false;
    s_deferredAction = DEFERRED_NONE;
    s_deferredStartMs = 0UL;
    memset(&s_pendingWlReq, 0, sizeof(s_pendingWlReq));

    s_server.on("/", HTTP_GET, HandleRoot);
    s_server.on("/api/state", HTTP_GET, HandleGetState);
    s_server.on("/api/alarms", HTTP_GET, HandleGetAlarms);
    s_server.on("/api/config", HTTP_GET, HandleGetConfig);
    s_server.on("/api/drivers", HTTP_GET, HandleGetDrivers);
    s_server.on("/api/wireless", HTTP_GET, HandleGetWireless);
    s_server.on("/api/rtc", HTTP_GET, HandleGetRtc);

    s_server.on("/api/acq", HTTP_POST, HandlePostAcq);
    s_server.on("/api/port", HTTP_POST, HandlePostPort);
    s_server.on("/api/port/comm", HTTP_GET, HandleGetPortComm);
    s_server.on("/api/port/comm", HTTP_POST, HandlePostPortComm);
    s_server.on("/api/port/cmd", HTTP_POST, HandlePostPortCmd);
    s_server.on("/api/wireless", HTTP_POST, HandlePostWireless);
    s_server.on("/api/rtc", HTTP_POST, HandlePostRtc);
    s_server.on("/api/alarms/clear", HTTP_POST, HandlePostClearAlarms);
    s_server.on("/api/config/save", HTTP_POST, HandlePostConfigSave);
    s_server.on("/api/config/discard", HTTP_POST, HandlePostConfigDiscard);
    s_server.on("/api/config/reset", HTTP_POST, HandlePostConfigReset);

    s_server.onNotFound(HandleNotFound);
}

void WebServer_Start(void)
{
    if (!s_inited)
    {
        WebServer_Init();
    }
    if (s_running)
    {
        return;
    }
    s_server.begin();
    s_running = true;
    Serial.println("[WEB] HTTP server started on port 80");
}

void WebServer_Stop(void)
{
    if (!s_running)
    {
        return;
    }
    s_server.stop();
    s_running = false;
    Serial.println("[WEB] HTTP server stopped");
}

bool WebServer_IsRunning(void)
{
    return s_running;
}

void WebServer_Poll(void)
{
    if (s_running)
    {
        s_server.handleClient();
    }
    ExecuteDeferredIfDue();
}
