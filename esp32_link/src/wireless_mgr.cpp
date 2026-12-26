#include "wireless_mgr.h"
#include "web_server.h"

#include <Arduino.h>
#include <WiFi.h>
#include <BLEDevice.h>
#include <BLEServer.h>
#include <BLEUtils.h>
#include <esp_wifi.h>
#include <esp_netif.h>
#include <esp_gap_ble_api.h>
#include <string.h>
#include <stdio.h>

#define WL_MODE_AP              (0U)
#define WL_MODE_STA             (1U)
#define WL_MODE_AP_STA          (2U)

#define WL_BLE_SVC_UUID         "4fafc201-1fb5-459e-8fcc-c5c9c331914b"
#define WL_BLE_CHAR_UUID        "beb5483e-36e1-4688-b7f5-ea07361b26a8"

#define WL_ERR_NONE             (0U)
#define WL_ERR_WIFI_MODE        (1U)
#define WL_ERR_WIFI_START       (2U)
#define WL_ERR_BLE_INIT         (3U)

typedef struct
{
    bool     used;
    uint16_t connId;
    uint8_t  mac[6];
    int8_t   rssi;
    uint8_t  flags;
} BlePeerSlot_t;

static uint32_t             s_appliedSeq = 0U;
static bool                 s_wifiUp = false;
static bool                 s_bleUp = false;
static uint8_t              s_lastErr = WL_ERR_NONE;
static uint8_t              s_curWifiMode = WL_MODE_AP;
static bool                 s_bleInited = false;
static bool                 s_bleNeedRestartAdv = false;
static char                 s_bleCurName[21];
static char                 s_wifiCurSsid[33];
static char                 s_wifiCurPass[65];

static BLEServer           *s_bleServer = NULL;
static BLEService          *s_bleService = NULL;
static BLECharacteristic   *s_bleChar = NULL;
static BlePeerSlot_t        s_blePeers[ESP_CLIENT_WIRELESS_MAX_DEVS];
static portMUX_TYPE         s_bleMux = portMUX_INITIALIZER_UNLOCKED;

static void CopyIpToBytes(const IPAddress &ip, uint8_t out[4])
{
    out[0] = ip[0];
    out[1] = ip[1];
    out[2] = ip[2];
    out[3] = ip[3];
}

static uint8_t CountBlePeersLocked(void)
{
    uint8_t count = 0U;
    for (uint8_t i = 0U; i < ESP_CLIENT_WIRELESS_MAX_DEVS; i++)
    {
        if (s_blePeers[i].used)
        {
            count++;
        }
    }
    return count;
}

class DataloggerBleCallbacks : public BLEServerCallbacks
{
    void onConnect(BLEServer *pServer, esp_ble_gatts_cb_param_t *param) override
    {
        (void)pServer;
        if (param == NULL)
        {
            return;
        }
        portENTER_CRITICAL(&s_bleMux);
        int freeIdx = -1;
        for (uint8_t i = 0U; i < ESP_CLIENT_WIRELESS_MAX_DEVS; i++)
        {
            if (s_blePeers[i].used &&
                (memcmp(s_blePeers[i].mac, param->connect.remote_bda, 6U) == 0))
            {
                s_blePeers[i].connId = param->connect.conn_id;
                s_blePeers[i].flags  = 1U;
                portEXIT_CRITICAL(&s_bleMux);
                return;
            }
            if (!s_blePeers[i].used && freeIdx < 0)
            {
                freeIdx = (int)i;
            }
        }
        if (freeIdx >= 0)
        {
            s_blePeers[freeIdx].used   = true;
            s_blePeers[freeIdx].connId = param->connect.conn_id;
            memcpy(s_blePeers[freeIdx].mac, param->connect.remote_bda, 6U);
            s_blePeers[freeIdx].rssi   = 0;
            s_blePeers[freeIdx].flags  = 1U;
        }
        portEXIT_CRITICAL(&s_bleMux);
    }

    void onDisconnect(BLEServer *pServer, esp_ble_gatts_cb_param_t *param) override
    {
        (void)pServer;
        portENTER_CRITICAL(&s_bleMux);
        if (param != NULL)
        {
            for (uint8_t i = 0U; i < ESP_CLIENT_WIRELESS_MAX_DEVS; i++)
            {
                if (s_blePeers[i].used &&
                    ((s_blePeers[i].connId == param->disconnect.conn_id) ||
                     (memcmp(s_blePeers[i].mac, param->disconnect.remote_bda, 6U) == 0)))
                {
                    memset(&s_blePeers[i], 0, sizeof(s_blePeers[i]));
                }
            }
        }
        if (s_bleUp)
        {
            s_bleNeedRestartAdv = true;
        }
        portEXIT_CRITICAL(&s_bleMux);
    }
};

static DataloggerBleCallbacks s_bleCallbacks;

static void StopWifi(void)
{
    WebServer_Stop();
    WiFi.softAPdisconnect(true);
    WiFi.disconnect(true, true);
    WiFi.mode(WIFI_OFF);
    s_wifiUp = false;
    s_curWifiMode = WL_MODE_AP;
    memset(s_wifiCurSsid, 0, sizeof(s_wifiCurSsid));
    memset(s_wifiCurPass, 0, sizeof(s_wifiCurPass));
}

static bool ApplyWifi(const EspWirelessCfgRsp_t *cfg)
{
    bool wantWifi = ((cfg->flags & ESP_CLIENT_WL_CFG_WIFI_EN) != 0U);
    if (!wantWifi)
    {
        StopWifi();
        return true;
    }

    if (cfg->wifiMode > WL_MODE_AP_STA)
    {
        s_lastErr = WL_ERR_WIFI_MODE;
        return false;
    }

    const char *ssid = (cfg->ssidLen > 0U) ? cfg->ssid : "DATALOGGER_ESP32";
    const char *pass = (cfg->passLen >= 8U) ? cfg->pass : NULL;

    StopWifi();

    bool ok = false;
    if (cfg->wifiMode == WL_MODE_AP)
    {
        WiFi.mode(WIFI_AP);
        ok = WiFi.softAP(ssid, pass);
    }
    else if (cfg->wifiMode == WL_MODE_STA)
    {
        WiFi.mode(WIFI_STA);
        WiFi.begin(ssid, (pass != NULL) ? pass : "");
        ok = true;
    }
    else /* WL_MODE_AP_STA */
    {
        WiFi.mode(WIFI_AP_STA);
        ok = WiFi.softAP(ssid, pass);
        if (cfg->ssidLen > 0U)
        {
            WiFi.begin(ssid, (pass != NULL) ? pass : "");
        }
    }

    if (!ok)
    {
        s_lastErr = WL_ERR_WIFI_START;
        s_wifiUp = false;
        return false;
    }

    s_curWifiMode = cfg->wifiMode;
    memset(s_wifiCurSsid, 0, sizeof(s_wifiCurSsid));
    strncpy(s_wifiCurSsid, ssid, sizeof(s_wifiCurSsid) - 1U);
    memset(s_wifiCurPass, 0, sizeof(s_wifiCurPass));
    if (pass != NULL)
    {
        strncpy(s_wifiCurPass, pass, sizeof(s_wifiCurPass) - 1U);
    }
    s_wifiUp = true;
    WebServer_Start();
    return true;
}

static bool ApplyBle(const EspWirelessCfgRsp_t *cfg)
{
    bool wantBle = ((cfg->flags & ESP_CLIENT_WL_CFG_BLE_EN) != 0U);
    const char *name = (cfg->bleNameLen > 0U) ? cfg->bleName : "DATALOGGER";

    if (!wantBle)
    {
        if (s_bleInited)
        {
            uint16_t connIds[ESP_CLIENT_WIRELESS_MAX_DEVS];
            uint8_t connCount = 0U;

            portENTER_CRITICAL(&s_bleMux);
            for (uint8_t i = 0U; i < ESP_CLIENT_WIRELESS_MAX_DEVS; i++)
            {
                if (s_blePeers[i].used)
                {
                    connIds[connCount++] = s_blePeers[i].connId;
                }
            }
            memset(s_blePeers, 0, sizeof(s_blePeers));
            portEXIT_CRITICAL(&s_bleMux);

            if (s_bleServer != NULL)
            {
                for (uint8_t i = 0U; i < connCount; i++)
                {
                    s_bleServer->disconnect(connIds[i]);
                }
            }

            if (s_bleUp)
            {
                BLEAdvertising *adv = BLEDevice::getAdvertising();
                if (adv != NULL)
                {
                    adv->stop();
                }
            }

            /* Defensively remove any Bluedroid BLE bonded devices (zero heap) */
            for (uint8_t pass = 0U; pass < 4U; pass++)
            {
                int bondCount = esp_ble_get_bond_device_num();
                if (bondCount <= 0)
                {
                    break;
                }
                esp_ble_bond_dev_t bonds[8];
                int toRead = (bondCount > 8) ? 8 : bondCount;
                if (esp_ble_get_bond_device_list(&toRead, bonds) != ESP_OK)
                {
                    break;
                }
                for (int i = 0; i < toRead; i++)
                {
                    (void)esp_ble_remove_bond_device(bonds[i].bd_addr);
                }
            }
        }
        else
        {
            memset(s_blePeers, 0, sizeof(s_blePeers));
        }

        memset(s_bleCurName, 0, sizeof(s_bleCurName));
        s_bleUp = false;
        s_bleNeedRestartAdv = false;
        return true;
    }

    if (!s_bleInited)
    {
        BLEDevice::init(name);
        s_bleServer = BLEDevice::createServer();
        if (s_bleServer == NULL)
        {
            s_lastErr = WL_ERR_BLE_INIT;
            return false;
        }
        s_bleServer->setCallbacks(&s_bleCallbacks);
        s_bleService = s_bleServer->createService(WL_BLE_SVC_UUID);
        if (s_bleService != NULL)
        {
            s_bleChar = s_bleService->createCharacteristic(
                WL_BLE_CHAR_UUID,
                BLECharacteristic::PROPERTY_READ | BLECharacteristic::PROPERTY_WRITE);
            if (s_bleChar != NULL)
            {
                s_bleChar->setValue("DATALOGGER");
            }
            s_bleService->start();
        }
        BLEAdvertising *adv = BLEDevice::getAdvertising();
        if (adv != NULL)
        {
            adv->addServiceUUID(WL_BLE_SVC_UUID);
            adv->setScanResponse(true);
            adv->start();
        }
        s_bleInited = true;
    }
    else
    {
        if (strncmp(s_bleCurName, name, sizeof(s_bleCurName) - 1U) != 0)
        {
            esp_ble_gap_set_device_name(name);
        }
        BLEAdvertising *adv = BLEDevice::getAdvertising();
        if (adv != NULL)
        {
            adv->start();
        }
    }

    memset(s_bleCurName, 0, sizeof(s_bleCurName));
    strncpy(s_bleCurName, name, sizeof(s_bleCurName) - 1U);
    s_bleUp = true;
    s_bleNeedRestartAdv = false;
    return true;
}

void WirelessMgr_Init(void)
{
    WiFi.persistent(false);
    s_appliedSeq = 0U;
    s_wifiUp = false;
    s_bleUp = false;
    s_lastErr = WL_ERR_NONE;
    s_curWifiMode = WL_MODE_AP;
    s_bleInited = false;
    s_bleNeedRestartAdv = false;
    memset(s_bleCurName, 0, sizeof(s_bleCurName));
    memset(s_wifiCurSsid, 0, sizeof(s_wifiCurSsid));
    memset(s_wifiCurPass, 0, sizeof(s_wifiCurPass));
    memset(s_blePeers, 0, sizeof(s_blePeers));
}

static bool IsWifiConfigDifferent(const EspWirelessCfgRsp_t *cfg)
{
    bool wantWifi = ((cfg->flags & ESP_CLIENT_WL_CFG_WIFI_EN) != 0U);
    if (wantWifi != s_wifiUp)
    {
        return true;
    }

    if (wantWifi)
    {
        const char *ssid = (cfg->ssidLen > 0U) ? cfg->ssid : "DATALOGGER_ESP32";
        const char *pass = (cfg->passLen >= 8U) ? cfg->pass : "";
        if ((cfg->wifiMode != s_curWifiMode) ||
            (strncmp(s_wifiCurSsid, ssid, sizeof(s_wifiCurSsid) - 1U) != 0) ||
            (strncmp(s_wifiCurPass, pass, sizeof(s_wifiCurPass) - 1U) != 0))
        {
            return true;
        }
    }

    return false;
}

static bool IsBleConfigDifferent(const EspWirelessCfgRsp_t *cfg)
{
    bool wantBle = ((cfg->flags & ESP_CLIENT_WL_CFG_BLE_EN) != 0U);
    if (wantBle != s_bleUp)
    {
        return true;
    }

    if (wantBle)
    {
        const char *name = (cfg->bleNameLen > 0U) ? cfg->bleName : "DATALOGGER";
        if (strncmp(s_bleCurName, name, sizeof(s_bleCurName) - 1U) != 0)
        {
            return true;
        }
    }

    return false;
}

void WirelessMgr_ApplyConfig(const EspWirelessCfgRsp_t *cfg)
{
    if (cfg == NULL)
    {
        return;
    }

    bool wifiDiff = IsWifiConfigDifferent(cfg);
    bool bleDiff  = IsBleConfigDifferent(cfg);

    if (!wifiDiff && !bleDiff && (s_lastErr == WL_ERR_NONE))
    {
        s_appliedSeq = cfg->desiredCfgSeq;
        return;
    }

    bool retryWifi = wifiDiff || (s_lastErr == WL_ERR_WIFI_MODE) || (s_lastErr == WL_ERR_WIFI_START);
    bool retryBle  = bleDiff || ((s_lastErr != WL_ERR_NONE) && !retryWifi);

    s_lastErr = WL_ERR_NONE;
    bool ok = true;
    if (retryWifi)
    {
        ok = ApplyWifi(cfg) && ok;
    }
    if (retryBle)
    {
        ok = ApplyBle(cfg) && ok;
    }

    if (ok)
    {
        s_appliedSeq = cfg->desiredCfgSeq;
    }
}

void WirelessMgr_GetStatus(EspWirelessSyncReq_t *out)
{
    uint8_t flags = 0U;
    bool staConn = false;

    if (out == NULL)
    {
        return;
    }

    memset(out, 0, sizeof(*out));

    if (s_wifiUp)
    {
        flags |= ESP_CLIENT_WL_FLAG_WIFI_UP;
        if (WiFi.status() == WL_CONNECTED)
        {
            staConn = true;
            flags |= ESP_CLIENT_WL_FLAG_STA_CONN;
        }
        if ((s_curWifiMode == WL_MODE_AP) || (s_curWifiMode == WL_MODE_AP_STA))
        {
            out->wifiClients = (uint8_t)WiFi.softAPgetStationNum();
            CopyIpToBytes(WiFi.softAPIP(), out->ownIp);
            WiFi.softAPmacAddress(out->ownMac);
        }
        if (staConn && (s_curWifiMode == WL_MODE_STA))
        {
            CopyIpToBytes(WiFi.localIP(), out->ownIp);
            WiFi.macAddress(out->ownMac);
            out->wifiClients = 1U;
        }
        else if (s_curWifiMode == WL_MODE_STA)
        {
            WiFi.macAddress(out->ownMac);
        }
    }
    else
    {
        WiFi.macAddress(out->ownMac);
    }

    if (s_bleUp)
    {
        flags |= ESP_CLIENT_WL_FLAG_BLE_UP;
    }

    portENTER_CRITICAL(&s_bleMux);
    out->bleClients = CountBlePeersLocked();
    portEXIT_CRITICAL(&s_bleMux);

    out->flags         = flags;
    out->lastErr       = s_lastErr;
    out->appliedCfgSeq = s_appliedSeq;
}

uint8_t WirelessMgr_GetWifiDevices(EspWirelessDev_t *outBuf, uint8_t maxCount)
{
    if ((outBuf == NULL) || (maxCount == 0U) || !s_wifiUp)
    {
        return 0U;
    }

    if (maxCount > ESP_CLIENT_WIRELESS_MAX_DEVS)
    {
        maxCount = ESP_CLIENT_WIRELESS_MAX_DEVS;
    }

    uint8_t written = 0U;

    if ((s_curWifiMode == WL_MODE_AP) || (s_curWifiMode == WL_MODE_AP_STA))
    {
        wifi_sta_list_t wifiStaList;
        memset(&wifiStaList, 0, sizeof(wifiStaList));

        if (esp_wifi_ap_get_sta_list(&wifiStaList) == ESP_OK)
        {
            esp_netif_sta_list_t netifStaList;
            memset(&netifStaList, 0, sizeof(netifStaList));
            bool haveNetif = (esp_netif_get_sta_list(&wifiStaList, &netifStaList) == ESP_OK);

            for (int i = 0; (i < wifiStaList.num) && (written < maxCount); i++)
            {
                EspWirelessDev_t *dst = &outBuf[written];
                memset(dst, 0, sizeof(*dst));
                memcpy(dst->mac, wifiStaList.sta[i].mac, 6U);
                dst->rssi  = wifiStaList.sta[i].rssi;
                dst->flags = 0x01U; /* AP client */
                if (haveNetif && (i < netifStaList.num))
                {
                    uint32_t ipRaw = netifStaList.sta[i].ip.addr;
                    dst->ip[0] = (uint8_t)(ipRaw & 0xFFU);
                    dst->ip[1] = (uint8_t)((ipRaw >> 8U) & 0xFFU);
                    dst->ip[2] = (uint8_t)((ipRaw >> 16U) & 0xFFU);
                    dst->ip[3] = (uint8_t)((ipRaw >> 24U) & 0xFFU);
                }
                snprintf(dst->name, sizeof(dst->name), "STA-%02X%02X",
                         dst->mac[4], dst->mac[5]);
                written++;
            }
        }
    }
    else if ((s_curWifiMode == WL_MODE_STA) && (WiFi.status() == WL_CONNECTED))
    {
        EspWirelessDev_t *dst = &outBuf[0];
        memset(dst, 0, sizeof(*dst));
        uint8_t *bssid = WiFi.BSSID();
        if (bssid != NULL)
        {
            memcpy(dst->mac, bssid, 6U);
        }
        CopyIpToBytes(WiFi.gatewayIP(), dst->ip);
        dst->rssi  = (int8_t)WiFi.RSSI();
        dst->flags = 0x02U; /* Connected AP */
        strncpy(dst->name, s_wifiCurSsid, sizeof(dst->name) - 1U);
        written = 1U;
    }

    return written;
}

uint8_t WirelessMgr_GetBleDevices(EspWirelessDev_t *outBuf, uint8_t maxCount)
{
    if ((outBuf == NULL) || (maxCount == 0U))
    {
        return 0U;
    }

    if (maxCount > ESP_CLIENT_WIRELESS_MAX_DEVS)
    {
        maxCount = ESP_CLIENT_WIRELESS_MAX_DEVS;
    }

    uint8_t written = 0U;
    portENTER_CRITICAL(&s_bleMux);
    for (uint8_t i = 0U; (i < ESP_CLIENT_WIRELESS_MAX_DEVS) && (written < maxCount); i++)
    {
        if (s_blePeers[i].used)
        {
            EspWirelessDev_t *dst = &outBuf[written];
            memset(dst, 0, sizeof(*dst));
            memcpy(dst->mac, s_blePeers[i].mac, 6U);
            dst->rssi  = s_blePeers[i].rssi;
            dst->flags = s_blePeers[i].flags;
            snprintf(dst->name, sizeof(dst->name), "BLE-%02X%02X",
                     dst->mac[4], dst->mac[5]);
            written++;
        }
    }
    portEXIT_CRITICAL(&s_bleMux);

    return written;
}

void WirelessMgr_Tick(void)
{
    bool restart = false;
    portENTER_CRITICAL(&s_bleMux);
    if (s_bleNeedRestartAdv)
    {
        s_bleNeedRestartAdv = false;
        restart = s_bleUp;
    }
    portEXIT_CRITICAL(&s_bleMux);

    if (restart && s_bleInited)
    {
        BLEAdvertising *adv = BLEDevice::getAdvertising();
        if (adv != NULL)
        {
            adv->start();
        }
    }
}
