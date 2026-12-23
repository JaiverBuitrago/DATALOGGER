/**
 * @file main.cpp
 * @brief ESP32-S3 Interactive Serial CLI & Automated Test Loop for STM32 SPI4 link.
 *
 * Serial configuration:
 *   UART0 @ 115200 8N1 (configured via build flag -DARDUINO_USB_CDC_ON_BOOT=0
 *   in platformio.ini so the CP210x/CH343 USB-to-UART bridge on COM11 is used).
 *
 * Design notes:
 *   - Zero dynamic allocation: NO Arduino String, NO malloc/calloc/free.
 *   - Non-blocking line parser over a fixed static char buffer.
 *   - All protocol payloads live in static storage to keep loop() stack tiny.
 */

#include <Arduino.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_client.h"
#include "spi_link.h"
#include "web_server.h"
#include "wireless_mgr.h"

#define WIRELESS_SYNC_INTERVAL_MS     (1000UL)
#define WIRELESS_DEV_PUSH_INTERVAL_MS (2000UL)

#define CLI_BAUD_RATE       (115200UL)
#define CLI_LINE_MAX        (128U)
#define CLI_DEFAULT_STRESS  (10UL)
#define CLI_DEFAULT_PING    "HELLO_STM32"

static char                s_lineBuf[CLI_LINE_MAX];
static size_t              s_lineLen = 0U;
static bool                s_lineOverflow = false;
static bool                s_prevWasCr = false;

static EspStatusPayload_t  s_status;
static EspAlarmsPayload_t  s_alarms;
static EspDriversPayload_t s_drivers;
static EspConfigPayload_t  s_config;
static uint8_t             s_pingRx[ESP_MAX_PAYLOAD + 1U];

static EspWirelessSyncReq_t s_wlReq;
static EspWirelessCfgRsp_t  s_wlCfg;
static EspWirelessDev_t     s_wlDevs[ESP_CLIENT_WIRELESS_MAX_DEVS];
static bool                 s_inCliCmd = false;
static uint32_t             s_lastWlSyncMs = 0UL;
static uint32_t             s_lastWlDevPushMs = 0UL;
static uint8_t              s_lastWifiClients = 0xFFU;
static uint8_t              s_lastBleClients = 0xFFU;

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

static const char *McuStatusToStr(EspStatus_t st)
{
    switch (st)
    {
        case ESP_ST_OK:              return "ESP_ST_OK";
        case ESP_ST_ERR_CRC:         return "ERR_CRC";
        case ESP_ST_ERR_MAGIC:       return "ERR_MAGIC";
        case ESP_ST_ERR_VERSION:     return "ERR_VERSION";
        case ESP_ST_ERR_ARG:         return "ERR_ARG";
        case ESP_ST_ERR_LEN:         return "ERR_LEN";
        case ESP_ST_ERR_BUSY:        return "ERR_BUSY";
        case ESP_ST_ERR_UNSUPPORTED: return "ERR_UNSUPPORTED";
        case ESP_ST_ERR_INTERNAL:    return "ERR_INTERNAL";
        case ESP_ST_ERR_NOT_FOUND:   return "ERR_NOT_FOUND";
        default:                     return "ERR_UNKNOWN";
    }
}

static void PrintPrompt(void)
{
    Serial.print("> ");
}

static bool IsPrintableAscii(const uint8_t *buf, uint16_t len)
{
    for (uint16_t i = 0U; i < len; ++i)
    {
        if (buf[i] < 0x20U || buf[i] > 0x7EU)
        {
            return false;
        }
    }
    return true;
}

static void CmdHelp(void)
{
    Serial.println("Commands:");
    Serial.println("  help | ?    - Show this help");
    Serial.println("  ping [msg]  - Send PING with optional payload and print RTT");
    Serial.println("  status      - Query GET_STATUS (25 B telemetry)");
    Serial.println("  alarms      - Query GET_ALARMS (active alarms)");
    Serial.println("  drivers     - Query LIST_DRIVERS (driver catalog)");
    Serial.println("  config      - Query GET_CONFIG (port configurations)");
    Serial.println("  selftest    - Run PING, STATUS, ALARMS, DRIVERS, CONFIG check");
    Serial.println("  stress [N]  - Run N PING+GET_STATUS cycles (default 10)");
    Serial.println("  stats       - Show SpiLink and EspClient statistics");
    Serial.println("  wireless    - Show local WiFi/BLE status and connected devices");
    Serial.println("  reset       - Reset SPI bus and client statistics");
}

static void CmdPing(const char *arg)
{
    const char *msg = (arg != NULL && arg[0] != '\0') ? arg : CLI_DEFAULT_PING;
    size_t msgLen = strlen(msg);
    if (msgLen > ESP_MAX_PAYLOAD)
    {
        msgLen = ESP_MAX_PAYLOAD;
    }

    uint16_t rxLen = 0U;
    uint32_t t0 = micros();
    EspClientResult_t res = EspClient_Ping((const uint8_t *)msg,
                                           (uint16_t)msgLen,
                                           s_pingRx,
                                           ESP_MAX_PAYLOAD,
                                           &rxLen);
    uint32_t rttUs = micros() - t0;

    if (res != ESP_CLI_OK)
    {
        Serial.printf("[PING] FAIL res=%s mcu=%s(%u) rtt=%.3f ms\r\n",
                      ResultToStr(res),
                      McuStatusToStr(EspClient_GetLastMcuStatus()),
                      (unsigned)EspClient_GetLastMcuStatus(),
                      (double)rttUs / 1000.0);
        return;
    }

    bool match = (rxLen == (uint16_t)msgLen) && (memcmp(msg, s_pingRx, msgLen) == 0);
    s_pingRx[rxLen] = '\0';

    if (IsPrintableAscii(s_pingRx, rxLen))
    {
        Serial.printf("[PING] %s len=%u rtt=%.3f ms mcu=%s echo=\"%s\"\r\n",
                      match ? "OK" : "MISMATCH",
                      (unsigned)rxLen,
                      (double)rttUs / 1000.0,
                      McuStatusToStr(EspClient_GetLastMcuStatus()),
                      (const char *)s_pingRx);
    }
    else
    {
        Serial.printf("[PING] %s len=%u rtt=%.3f ms mcu=%s (binary payload)\r\n",
                      match ? "OK" : "MISMATCH",
                      (unsigned)rxLen,
                      (double)rttUs / 1000.0,
                      McuStatusToStr(EspClient_GetLastMcuStatus()));
    }
}

static void CmdStatus(void)
{
    uint32_t t0 = micros();
    EspClientResult_t res = EspClient_GetStatus(&s_status);
    uint32_t rttUs = micros() - t0;

    if (res != ESP_CLI_OK)
    {
        Serial.printf("[STATUS] FAIL res=%s mcu=%s(%u) rtt=%.3f ms\r\n",
                      ResultToStr(res),
                      McuStatusToStr(EspClient_GetLastMcuStatus()),
                      (unsigned)EspClient_GetLastMcuStatus(),
                      (double)rttUs / 1000.0);
        return;
    }

    Serial.printf("[STATUS] OK rtt=%.3f ms\r\n", (double)rttUs / 1000.0);
    Serial.printf("  acqActive   = %u\r\n", (unsigned)s_status.acqActive);
    Serial.printf("  sdFlags     = 0x%02X [RDY=%u SAFE=%u ALM=%u QEMP=%u QFUL=%u QHI=%u]\r\n",
                  (unsigned)s_status.sdFlags,
                  (unsigned)((s_status.sdFlags & ESP_SD_FLAG_READY) ? 1U : 0U),
                  (unsigned)((s_status.sdFlags & ESP_SD_FLAG_SAFE_TO_REMOVE) ? 1U : 0U),
                  (unsigned)((s_status.sdFlags & ESP_SD_FLAG_STORAGE_ALARM) ? 1U : 0U),
                  (unsigned)((s_status.sdFlags & ESP_SD_FLAG_QUEUE_EMPTY) ? 1U : 0U),
                  (unsigned)((s_status.sdFlags & ESP_SD_FLAG_QUEUE_FULL) ? 1U : 0U),
                  (unsigned)((s_status.sdFlags & ESP_SD_FLAG_QUEUE_HIGH) ? 1U : 0U));
    Serial.printf("  activePorts = %u\r\n", (unsigned)s_status.activePorts);
    Serial.printf("  activeAlarms= %u\r\n", (unsigned)s_status.activeAlarms);
    Serial.printf("  uptimeMs    = %lu\r\n", (unsigned long)s_status.uptimeMs);
    Serial.printf("  generalMask = 0x%08lX\r\n", (unsigned long)s_status.generalMask);
    Serial.printf("  rxFrames    = %lu\r\n", (unsigned long)s_status.rxFrames);
    Serial.printf("  txFrames    = %lu\r\n", (unsigned long)s_status.txFrames);
    Serial.printf("  errSum      = %lu\r\n", (unsigned long)s_status.errSum);
    Serial.printf("  linkState   = %u\r\n", (unsigned)s_status.linkState);
}

static void CmdAlarms(void)
{
    uint32_t t0 = micros();
    EspClientResult_t res = EspClient_GetAlarms(&s_alarms);
    uint32_t rttUs = micros() - t0;

    if (res != ESP_CLI_OK)
    {
        Serial.printf("[ALARMS] FAIL res=%s mcu=%s(%u) rtt=%.3f ms\r\n",
                      ResultToStr(res),
                      McuStatusToStr(EspClient_GetLastMcuStatus()),
                      (unsigned)EspClient_GetLastMcuStatus(),
                      (double)rttUs / 1000.0);
        return;
    }

    Serial.printf("[ALARMS] OK generalMask=0x%08lX active=%u packed=%u rtt=%.3f ms\r\n",
                  (unsigned long)s_alarms.generalMask,
                  (unsigned)s_alarms.activeCount,
                  (unsigned)s_alarms.packedCount,
                  (double)rttUs / 1000.0);

    for (uint8_t i = 0U; i < s_alarms.packedCount && i < ESP_CLIENT_MAX_ALARMS; ++i)
    {
        const EspAlarmEntry_t *e = &s_alarms.items[i];
        Serial.printf("  [%u] %s port=%u label=\"%s\"\r\n",
                      (unsigned)i,
                      e->isGeneral ? "GEN " : "PORT",
                      (unsigned)e->port,
                      e->label);
    }
}

static void CmdDrivers(void)
{
    uint32_t t0 = micros();
    EspClientResult_t res = EspClient_ListDrivers(&s_drivers);
    uint32_t rttUs = micros() - t0;

    if (res != ESP_CLI_OK)
    {
        Serial.printf("[DRIVERS] FAIL res=%s mcu=%s(%u) rtt=%.3f ms\r\n",
                      ResultToStr(res),
                      McuStatusToStr(EspClient_GetLastMcuStatus()),
                      (unsigned)EspClient_GetLastMcuStatus(),
                      (double)rttUs / 1000.0);
        return;
    }

    Serial.printf("[DRIVERS] OK count=%u rtt=%.3f ms\r\n",
                  (unsigned)s_drivers.packedCount,
                  (double)rttUs / 1000.0);

    for (uint8_t i = 0U; i < s_drivers.packedCount && i < ESP_CLIENT_MAX_DRIVERS; ++i)
    {
        const EspDriverEntry_t *d = &s_drivers.items[i];
        Serial.printf("  id=%2u name=\"%s\"\r\n", (unsigned)d->id, d->shortName);
    }
}

static void CmdConfig(void)
{
    uint32_t t0 = micros();
    EspClientResult_t res = EspClient_GetConfig(&s_config);
    uint32_t rttUs = micros() - t0;

    if (res != ESP_CLI_OK)
    {
        Serial.printf("[CONFIG] FAIL res=%s mcu=%s(%u) rtt=%.3f ms\r\n",
                      ResultToStr(res),
                      McuStatusToStr(EspClient_GetLastMcuStatus()),
                      (unsigned)EspClient_GetLastMcuStatus(),
                      (double)rttUs / 1000.0);
        return;
    }

    Serial.printf("[CONFIG] OK totalPorts=%u rtt=%.3f ms\r\n",
                  (unsigned)s_config.totalPorts,
                  (double)rttUs / 1000.0);

    for (uint8_t i = 0U; i < s_config.totalPorts && i < ESP_CLIENT_MAX_PORTS; ++i)
    {
        const EspPortCfgEntry_t *p = &s_config.ports[i];
        Serial.printf("  port=%2u active=%u drv=%2u mode=%u nodeId=%u flags=0x%02X\r\n",
                      (unsigned)p->portIdx,
                      (unsigned)p->active,
                      (unsigned)p->driverId,
                      (unsigned)p->transportMode,
                      (unsigned)p->nodeId,
                      (unsigned)p->flags);
    }
}

static void PrintStepResult(const char *name, EspClientResult_t res, bool extraOk, uint32_t rttUs)
{
    EspStatus_t mcu = EspClient_GetLastMcuStatus();
    bool ok = (res == ESP_CLI_OK) && (mcu == ESP_ST_OK) && extraOk;
    Serial.printf("  %-13s %s (res=%s mcu=%s rtt=%.3f ms)\r\n",
                  name,
                  ok ? "PASS" : "FAIL",
                  ResultToStr(res),
                  McuStatusToStr(mcu),
                  (double)rttUs / 1000.0);
}

static void CmdSelftest(void)
{
    uint32_t passCount = 0U;
    uint32_t totalSteps = 5U;

    Serial.println("[SELFTEST] Starting (verifying ESP_ST_OK and seq echo)...");

    /* 1. PING */
    {
        const char *msg = CLI_DEFAULT_PING;
        uint16_t msgLen = (uint16_t)strlen(msg);
        uint16_t rxLen = 0U;
        uint32_t t0 = micros();
        EspClientResult_t res = EspClient_Ping((const uint8_t *)msg, msgLen, s_pingRx, ESP_MAX_PAYLOAD, &rxLen);
        uint32_t rttUs = micros() - t0;
        bool echoOk = (rxLen == msgLen) && (memcmp(msg, s_pingRx, msgLen) == 0);
        PrintStepResult("PING", res, echoOk, rttUs);
        if (res == ESP_CLI_OK && EspClient_GetLastMcuStatus() == ESP_ST_OK && echoOk)
        {
            passCount++;
        }
    }

    /* 2. GET_STATUS */
    {
        uint32_t t0 = micros();
        EspClientResult_t res = EspClient_GetStatus(&s_status);
        uint32_t rttUs = micros() - t0;
        PrintStepResult("GET_STATUS", res, true, rttUs);
        if (res == ESP_CLI_OK && EspClient_GetLastMcuStatus() == ESP_ST_OK)
        {
            passCount++;
        }
    }

    /* 3. GET_ALARMS */
    {
        uint32_t t0 = micros();
        EspClientResult_t res = EspClient_GetAlarms(&s_alarms);
        uint32_t rttUs = micros() - t0;
        PrintStepResult("GET_ALARMS", res, true, rttUs);
        if (res == ESP_CLI_OK && EspClient_GetLastMcuStatus() == ESP_ST_OK)
        {
            passCount++;
        }
    }

    /* 4. LIST_DRIVERS */
    {
        uint32_t t0 = micros();
        EspClientResult_t res = EspClient_ListDrivers(&s_drivers);
        uint32_t rttUs = micros() - t0;
        PrintStepResult("LIST_DRIVERS", res, true, rttUs);
        if (res == ESP_CLI_OK && EspClient_GetLastMcuStatus() == ESP_ST_OK)
        {
            passCount++;
        }
    }

    /* 5. GET_CONFIG */
    {
        uint32_t t0 = micros();
        EspClientResult_t res = EspClient_GetConfig(&s_config);
        uint32_t rttUs = micros() - t0;
        PrintStepResult("GET_CONFIG", res, true, rttUs);
        if (res == ESP_CLI_OK && EspClient_GetLastMcuStatus() == ESP_ST_OK)
        {
            passCount++;
        }
    }

    Serial.printf("[SELFTEST] Summary: %lu/%lu PASS (%s)\r\n",
                  (unsigned long)passCount,
                  (unsigned long)totalSteps,
                  (passCount == totalSteps) ? "PASS" : "FAIL");
}

static bool ParsePositiveUint32(const char *s, uint32_t *out)
{
    if (s == NULL || s[0] == '\0' || s[0] == '-' || s[0] == '+')
    {
        return false;
    }

    char *endPtr = NULL;
    unsigned long val = strtoul(s, &endPtr, 10);
    if (endPtr == s || *endPtr != '\0' || val == 0UL)
    {
        return false;
    }

    *out = (uint32_t)val;
    return true;
}

static void CmdStress(const char *arg)
{
    uint32_t cycles = CLI_DEFAULT_STRESS;
    if (arg != NULL && arg[0] != '\0')
    {
        if (!ParsePositiveUint32(arg, &cycles))
        {
            Serial.println("[STRESS] Invalid count. Usage: stress [N] (N >= 1)");
            return;
        }
    }

    const char *msg = "STRESS_PING";
    const uint16_t msgLen = (uint16_t)strlen(msg);

    uint32_t passCycles = 0U;
    uint32_t failCycles = 0U;
    uint32_t minRttUs = UINT32_MAX;
    uint32_t maxRttUs = 0U;
    uint64_t sumRttUs = 0ULL;
    uint32_t rttSamples = 0U;

    Serial.printf("[STRESS] Running %lu PING+GET_STATUS cycles...\r\n", (unsigned long)cycles);

    for (uint32_t i = 0U; i < cycles; ++i)
    {
        uint16_t rxLen = 0U;
        uint32_t t0 = micros();
        EspClientResult_t rPing = EspClient_Ping((const uint8_t *)msg, msgLen, s_pingRx, ESP_MAX_PAYLOAD, &rxLen);
        uint32_t dPing = micros() - t0;
        bool pingOk = (rPing == ESP_CLI_OK) &&
                      (EspClient_GetLastMcuStatus() == ESP_ST_OK) &&
                      (rxLen == msgLen) &&
                      (memcmp(msg, s_pingRx, msgLen) == 0);

        uint32_t t1 = micros();
        EspClientResult_t rStat = EspClient_GetStatus(&s_status);
        uint32_t dStat = micros() - t1;
        bool statOk = (rStat == ESP_CLI_OK) && (EspClient_GetLastMcuStatus() == ESP_ST_OK);

        if (pingOk)
        {
            if (dPing < minRttUs) minRttUs = dPing;
            if (dPing > maxRttUs) maxRttUs = dPing;
            sumRttUs += dPing;
            rttSamples++;
        }
        if (statOk)
        {
            if (dStat < minRttUs) minRttUs = dStat;
            if (dStat > maxRttUs) maxRttUs = dStat;
            sumRttUs += dStat;
            rttSamples++;
        }

        if (pingOk && statOk)
        {
            passCycles++;
        }
        else
        {
            failCycles++;
            Serial.printf("  cycle %lu FAIL: ping=%s stat=%s\r\n",
                          (unsigned long)(i + 1U),
                          pingOk ? "OK" : ResultToStr(rPing),
                          statOk ? "OK" : ResultToStr(rStat));
        }

        /* Keep watchdog/background tasks happy on large counts. */
        yield();
    }

    if (rttSamples > 0U)
    {
        double avgMs = ((double)sumRttUs / (double)rttSamples) / 1000.0;
        Serial.printf("[STRESS] Done: pass=%lu fail=%lu | RTT min=%.3f ms max=%.3f ms avg=%.3f ms (%lu tx)\r\n",
                      (unsigned long)passCycles,
                      (unsigned long)failCycles,
                      (double)minRttUs / 1000.0,
                      (double)maxRttUs / 1000.0,
                      avgMs,
                      (unsigned long)rttSamples);
    }
    else
    {
        Serial.printf("[STRESS] Done: pass=%lu fail=%lu | RTT n/a (no successful frames)\r\n",
                      (unsigned long)passCycles,
                      (unsigned long)failCycles);
    }
}

static void CmdStats(void)
{
    SpiLinkStats_t spi;
    EspClientStats_t cli;
    SpiLink_GetStats(&spi);
    EspClient_GetStats(&cli);

    Serial.println("[STATS] SpiLink:");
    Serial.printf("  tx_ok=%lu tx_err=%lu to_cmd=%lu to_rsp=%lu spi_err=%lu resets=%lu last_us=%lu\r\n",
                  (unsigned long)spi.tx_ok,
                  (unsigned long)spi.tx_err,
                  (unsigned long)spi.timeouts_cmd_rdy,
                  (unsigned long)spi.timeouts_rsp_rdy,
                  (unsigned long)spi.spi_errors,
                  (unsigned long)spi.bus_resets,
                  (unsigned long)spi.last_latency_us);

    Serial.println("[STATS] EspClient:");
    Serial.printf("  tx=%lu rx_ok=%lu crc=%lu seq=%lu type=%lu proto=%lu spi=%lu status=%lu\r\n",
                  (unsigned long)cli.tx,
                  (unsigned long)cli.rx_ok,
                  (unsigned long)cli.crc_err,
                  (unsigned long)cli.seq_err,
                  (unsigned long)cli.type_err,
                  (unsigned long)cli.proto_err,
                  (unsigned long)cli.spi_err,
                  (unsigned long)cli.status_err);
}

static void CmdReset(void)
{
    esp_err_t err = SpiLink_ResetBus();
    EspClient_ResetStats();
    Serial.printf("[RESET] SpiLink_ResetBus=%s (%d), client stats cleared\r\n",
                  (err == ESP_OK) ? "OK" : esp_err_to_name(err),
                  (int)err);
}

static void CmdWireless(void)
{
    WirelessMgr_GetStatus(&s_wlReq);
    Serial.printf("[WIRELESS] wifi=%s ble=%s sta=%s wifiCli=%u bleCli=%u seq=%lu err=%u ip=%u.%u.%u.%u mac=%02X:%02X:%02X:%02X:%02X:%02X\r\n",
                  ((s_wlReq.flags & ESP_CLIENT_WL_FLAG_WIFI_UP) != 0U) ? "UP" : "OFF",
                  ((s_wlReq.flags & ESP_CLIENT_WL_FLAG_BLE_UP) != 0U) ? "UP" : "OFF",
                  ((s_wlReq.flags & ESP_CLIENT_WL_FLAG_STA_CONN) != 0U) ? "YES" : "NO",
                  (unsigned int)s_wlReq.wifiClients,
                  (unsigned int)s_wlReq.bleClients,
                  (unsigned long)s_wlReq.appliedCfgSeq,
                  (unsigned int)s_wlReq.lastErr,
                  (unsigned int)s_wlReq.ownIp[0], (unsigned int)s_wlReq.ownIp[1],
                  (unsigned int)s_wlReq.ownIp[2], (unsigned int)s_wlReq.ownIp[3],
                  (unsigned int)s_wlReq.ownMac[0], (unsigned int)s_wlReq.ownMac[1],
                  (unsigned int)s_wlReq.ownMac[2], (unsigned int)s_wlReq.ownMac[3],
                  (unsigned int)s_wlReq.ownMac[4], (unsigned int)s_wlReq.ownMac[5]);

    uint8_t wn = WirelessMgr_GetWifiDevices(s_wlDevs, ESP_CLIENT_WIRELESS_MAX_DEVS);
    Serial.printf("  WiFi devices (%u):\r\n", (unsigned int)wn);
    for (uint8_t i = 0U; i < wn; i++)
    {
        Serial.printf("    [%u] mac=%02X:%02X:%02X:%02X:%02X:%02X ip=%u.%u.%u.%u rssi=%d name=%s\r\n",
                      (unsigned int)i,
                      (unsigned int)s_wlDevs[i].mac[0], (unsigned int)s_wlDevs[i].mac[1],
                      (unsigned int)s_wlDevs[i].mac[2], (unsigned int)s_wlDevs[i].mac[3],
                      (unsigned int)s_wlDevs[i].mac[4], (unsigned int)s_wlDevs[i].mac[5],
                      (unsigned int)s_wlDevs[i].ip[0], (unsigned int)s_wlDevs[i].ip[1],
                      (unsigned int)s_wlDevs[i].ip[2], (unsigned int)s_wlDevs[i].ip[3],
                      (int)s_wlDevs[i].rssi,
                      s_wlDevs[i].name);
    }

    uint8_t bn = WirelessMgr_GetBleDevices(s_wlDevs, ESP_CLIENT_WIRELESS_MAX_DEVS);
    Serial.printf("  BLE devices (%u):\r\n", (unsigned int)bn);
    for (uint8_t i = 0U; i < bn; i++)
    {
        Serial.printf("    [%u] mac=%02X:%02X:%02X:%02X:%02X:%02X rssi=%d flags=0x%02X name=%s\r\n",
                      (unsigned int)i,
                      (unsigned int)s_wlDevs[i].mac[0], (unsigned int)s_wlDevs[i].mac[1],
                      (unsigned int)s_wlDevs[i].mac[2], (unsigned int)s_wlDevs[i].mac[3],
                      (unsigned int)s_wlDevs[i].mac[4], (unsigned int)s_wlDevs[i].mac[5],
                      (int)s_wlDevs[i].rssi,
                      (unsigned int)s_wlDevs[i].flags,
                      s_wlDevs[i].name);
    }
}

static void PollWirelessSync(void)
{
    if (s_inCliCmd)
    {
        return;
    }

    WirelessMgr_Tick();

    uint32_t now = millis();
    bool doSync = ((now - s_lastWlSyncMs) >= WIRELESS_SYNC_INTERVAL_MS);

    WirelessMgr_GetStatus(&s_wlReq);
    bool countChanged = (s_wlReq.wifiClients != s_lastWifiClients) ||
                        (s_wlReq.bleClients != s_lastBleClients);
    bool doPush = countChanged || ((now - s_lastWlDevPushMs) >= WIRELESS_DEV_PUSH_INTERVAL_MS);

    if (doSync)
    {
        s_lastWlSyncMs = now;
        EspClientResult_t res = EspClient_WirelessSync(&s_wlReq, &s_wlCfg);
        if (res == ESP_CLI_OK)
        {
            WirelessMgr_ApplyConfig(&s_wlCfg);
            WirelessMgr_GetStatus(&s_wlReq);
        }
    }

    if (doPush)
    {
        s_lastWlDevPushMs = now;
        uint8_t wn = WirelessMgr_GetWifiDevices(s_wlDevs, ESP_CLIENT_WIRELESS_MAX_DEVS);
        if (EspClient_PushWirelessDevices(ESP_CLIENT_WL_KIND_WIFI, s_wlDevs, wn) == ESP_CLI_OK)
        {
            s_lastWifiClients = s_wlReq.wifiClients;
        }

        uint8_t bn = WirelessMgr_GetBleDevices(s_wlDevs, ESP_CLIENT_WIRELESS_MAX_DEVS);
        if (EspClient_PushWirelessDevices(ESP_CLIENT_WL_KIND_BLE, s_wlDevs, bn) == ESP_CLI_OK)
        {
            s_lastBleClients = s_wlReq.bleClients;
        }
    }
}

static void DispatchLine(char *line)
{
    /* Trim leading spaces/tabs */
    while (*line == ' ' || *line == '\t')
    {
        line++;
    }

    /* Trim trailing spaces/tabs */
    size_t len = strlen(line);
    while (len > 0U && (line[len - 1U] == ' ' || line[len - 1U] == '\t'))
    {
        line[--len] = '\0';
    }

    if (len == 0U)
    {
        return;
    }

    /* Split into command token and optional argument string */
    char *arg = line;
    while (*arg != '\0' && *arg != ' ' && *arg != '\t')
    {
        arg++;
    }
    if (*arg != '\0')
    {
        *arg++ = '\0';
        while (*arg == ' ' || *arg == '\t')
        {
            arg++;
        }
    }

    if (strcasecmp(line, "help") == 0 || strcmp(line, "?") == 0)
    {
        CmdHelp();
    }
    else if (strcasecmp(line, "ping") == 0)
    {
        CmdPing(arg);
    }
    else if (strcasecmp(line, "status") == 0)
    {
        CmdStatus();
    }
    else if (strcasecmp(line, "alarms") == 0)
    {
        CmdAlarms();
    }
    else if (strcasecmp(line, "drivers") == 0)
    {
        CmdDrivers();
    }
    else if (strcasecmp(line, "config") == 0)
    {
        CmdConfig();
    }
    else if (strcasecmp(line, "selftest") == 0)
    {
        CmdSelftest();
    }
    else if (strcasecmp(line, "stress") == 0)
    {
        CmdStress(arg);
    }
    else if (strcasecmp(line, "stats") == 0)
    {
        CmdStats();
    }
    else if (strcasecmp(line, "wireless") == 0)
    {
        CmdWireless();
    }
    else if (strcasecmp(line, "reset") == 0)
    {
        CmdReset();
    }
    else
    {
        Serial.printf("Unknown command: '%s'. Type 'help' for list.\r\n", line);
    }
}

static void PollSerialCli(void)
{
    while (Serial.available() > 0)
    {
        int raw = Serial.read();
        if (raw < 0)
        {
            break;
        }
        char c = (char)raw;

        /* Collapse CRLF into a single command terminator. */
        if (c == '\n' && s_prevWasCr)
        {
            s_prevWasCr = false;
            continue;
        }
        s_prevWasCr = (c == '\r');

        if (c == '\r' || c == '\n')
        {
            Serial.println();
            if (s_lineOverflow)
            {
                Serial.println("[CLI] Line too long (max 127 chars), discarded.");
            }
            else
            {
                s_lineBuf[s_lineLen] = '\0';
                s_inCliCmd = true;
                DispatchLine(s_lineBuf);
                s_inCliCmd = false;
            }
            s_lineLen = 0U;
            s_lineOverflow = false;
            PrintPrompt();
        }
        else if (c == '\b' || c == 0x7F)
        {
            if (s_lineLen > 0U)
            {
                s_lineLen--;
                Serial.print("\b \b");
            }
        }
        else if ((uint8_t)c >= 0x20U && (uint8_t)c <= 0x7EU)
        {
            if (s_lineLen < (CLI_LINE_MAX - 1U))
            {
                s_lineBuf[s_lineLen++] = c;
                Serial.write((uint8_t)c);
            }
            else
            {
                s_lineOverflow = true;
            }
        }
    }
}

void setup(void)
{
    Serial.begin(CLI_BAUD_RATE);
    delay(200U);

    Serial.println();
    Serial.println("=== ESP32-S3 DATALOGGER SPI Link CLI ===");
    Serial.println("UART0 @ 115200 8N1 (ARDUINO_USB_CDC_ON_BOOT=0)");

    esp_err_t spiErr = SpiLink_Init();
    EspClient_Init();
    WebServer_Init();
    WirelessMgr_Init();

    if (spiErr == ESP_OK)
    {
        Serial.println("[INIT] SpiLink_Init=OK, EspClient_Init=OK");
    }
    else
    {
        Serial.printf("[INIT] SpiLink_Init=FAIL (%s, %d)\r\n",
                      esp_err_to_name(spiErr),
                      (int)spiErr);
    }

    Serial.println("Type 'help' for available commands.");
    PrintPrompt();
}

void loop(void)
{
    PollSerialCli();
    PollWirelessSync();
    WebServer_Poll();
}
