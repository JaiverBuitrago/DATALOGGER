#include "EspLinkDispatch.h"

#include "AlarmManager.h"
#include "APIDriver.h"
#include "AppConfig.h"
#include "AppCore.h"
#include "ConfigNvm.h"
#include "DriverCatalog.h"
#include "EspLink.h"
#include "PortManager.h"
#include "ThermoDriver.h"
#include "data_security.h"
#include "main.h"
#include "rtc_service.h"

#include <string.h>

static void WriteU16LE(uint8_t *dst, uint16_t val)
{
    dst[0] = (uint8_t)(val & 0xFFU);
    dst[1] = (uint8_t)((val >> 8U) & 0xFFU);
}

static void WriteU32LE(uint8_t *dst, uint32_t val)
{
    dst[0] = (uint8_t)(val & 0xFFU);
    dst[1] = (uint8_t)((val >> 8U) & 0xFFU);
    dst[2] = (uint8_t)((val >> 16U) & 0xFFU);
    dst[3] = (uint8_t)((val >> 24U) & 0xFFU);
}

static uint16_t ReadU16LE(const uint8_t *src)
{
    return (uint16_t)((uint16_t)src[0] | ((uint16_t)src[1] << 8U));
}

static uint32_t ReadU32LE(const uint8_t *src)
{
    return ((uint32_t)src[0]) |
           ((uint32_t)src[1] << 8U) |
           ((uint32_t)src[2] << 16U) |
           ((uint32_t)src[3] << 24U);
}

#define ESP_WIRELESS_SYNC_REQ_LEN     (20U)
#define ESP_WIRELESS_SYNC_RSP_LEN     (126U)
#define ESP_WIRELESS_DEV_HDR_LEN      (4U)
#define ESP_WIRELESS_DEV_ENTRY_LEN    (40U)
#define ESP_WIRELESS_DEV_MAX_PER_PKT  (6U)

static uint32_t            s_wirelessCfgSeq = 1U;
static bool                s_wirelessRtValid = false;
static uint32_t            s_lastWirelessRxTick = 0U;
static EspWirelessRuntime_t s_wirelessRt;
static EspWirelessDevice_t s_wifiDevices[ESP_WIRELESS_MAX_DEVICES];
static uint8_t             s_wifiDeviceCount = 0U;
static EspWirelessDevice_t s_bleDevices[ESP_WIRELESS_MAX_DEVICES];
static uint8_t             s_bleDeviceCount = 0U;

static void HandlePing(const EspFrameHdr_t *reqHdr,
                       const uint8_t *reqPayload,
                       EspFrameHdr_t *rspHdr,
                       uint8_t *rspPayload,
                       uint16_t rspCap)
{
    uint16_t len = reqHdr->payloadLen;

    if (len > rspCap)
    {
        rspHdr->status = (uint8_t)ESP_ST_ERR_LEN;
        rspHdr->payloadLen = 0U;
        return;
    }

    if ((len > 0U) && (reqPayload != NULL) && (rspPayload != NULL))
    {
        memcpy(rspPayload, reqPayload, len);
    }

    rspHdr->status = (uint8_t)ESP_ST_OK;
    rspHdr->payloadLen = len;
}

static void HandleGetStatus(EspFrameHdr_t *rspHdr,
                            uint8_t *rspPayload,
                            uint16_t rspCap)
{
    DataSecurity_Status_t ds;
    const EspLinkStats_t *stats;
    uint32_t errSum;
    uint8_t sdFlags = 0U;

    if ((rspPayload == NULL) || (rspCap < 25U))
    {
        rspHdr->status = (uint8_t)ESP_ST_ERR_LEN;
        rspHdr->payloadLen = 0U;
        return;
    }

    ds = DataSecurity_GetStatus();
    stats = EspLink_GetStats();

    if (ds.sd_ready)
    {
        sdFlags |= (1U << 0);
    }
    if (ds.sd_safe_to_remove)
    {
        sdFlags |= (1U << 1);
    }
    if (ds.storage_alarm)
    {
        sdFlags |= (1U << 2);
    }
    if (DataSecurity_IsQueueEmpty())
    {
        sdFlags |= (1U << 3);
    }
    if (DataSecurity_IsQueueFull())
    {
        sdFlags |= (1U << 4);
    }
    if (DataSecurity_IsQueueHigh())
    {
        sdFlags |= (1U << 5);
    }

    errSum = (stats != NULL)
        ? (stats->crcErrors + stats->protoErrors + stats->spiErrors + stats->timeouts)
        : 0U;

    rspPayload[0] = AppCore_IsAcquisitionActive() ? 1U : 0U;
    rspPayload[1] = sdFlags;
    rspPayload[2] = PortManager_GetActivePortCount();
    rspPayload[3] = AlarmManager_GetActiveCount();
    WriteU32LE(&rspPayload[4], HAL_GetTick());
    WriteU32LE(&rspPayload[8], AlarmManager_GetGeneralMask());
    WriteU32LE(&rspPayload[12], (stats != NULL) ? stats->rxFrames : 0U);
    WriteU32LE(&rspPayload[16], (stats != NULL) ? stats->txFrames : 0U);
    WriteU32LE(&rspPayload[20], errSum);
    rspPayload[24] = (stats != NULL) ? stats->state : 0U;

    rspHdr->status = (uint8_t)ESP_ST_OK;
    rspHdr->payloadLen = 25U;
}

static void HandleGetAlarms(EspFrameHdr_t *rspHdr,
                            uint8_t *rspPayload,
                            uint16_t rspCap)
{
    AlarmListItem_t items[12];
    uint8_t built;
    uint8_t packed = 0U;
    uint16_t pos = 6U;

    if ((rspPayload == NULL) || (rspCap < 6U))
    {
        rspHdr->status = (uint8_t)ESP_ST_ERR_LEN;
        rspHdr->payloadLen = 0U;
        return;
    }

    WriteU32LE(&rspPayload[0], AlarmManager_GetGeneralMask());
    rspPayload[4] = AlarmManager_GetActiveCount();

    built = AlarmManager_BuildList(items, (uint8_t)(sizeof(items) / sizeof(items[0])));

    for (uint8_t i = 0U; i < built; i++)
    {
        size_t labelLen = strnlen(items[i].label, sizeof(items[i].label) - 1U);
        if ((pos + 3U + labelLen) > rspCap)
        {
            break;
        }

        rspPayload[pos++] = items[i].isGeneral ? 1U : 0U;
        rspPayload[pos++] = items[i].port;
        rspPayload[pos++] = (uint8_t)labelLen;
        if (labelLen > 0U)
        {
            memcpy(&rspPayload[pos], items[i].label, labelLen);
            pos = (uint16_t)(pos + labelLen);
        }
        packed++;
    }

    rspPayload[5] = packed;
    rspHdr->status = (uint8_t)ESP_ST_OK;
    rspHdr->payloadLen = pos;
}

static void HandleGetConfig(EspFrameHdr_t *rspHdr,
                            uint8_t *rspPayload,
                            uint16_t rspCap)
{
    const AppConfig_t *cfg = AppConfig_Get();
    uint16_t pos = 1U;

    if ((cfg == NULL) || (rspPayload == NULL) || (rspCap < (uint16_t)(1U + (TOTAL_PORTS * 7U))))
    {
        rspHdr->status = (uint8_t)ESP_ST_ERR_LEN;
        rspHdr->payloadLen = 0U;
        return;
    }

    rspPayload[0] = (uint8_t)TOTAL_PORTS;

    for (uint8_t i = 0U; i < TOTAL_PORTS; i++)
    {
        const AppPortConfig_t *p = &cfg->ports[i];
        uint8_t flags = 0U;

        if (p->useCustomNodeId)
        {
            flags |= (1U << 0);
        }
        if ((p->ethEndpoint.remotePort != 0U) || (p->ethEndpoint.localPort != 0U))
        {
            flags |= (1U << 1);
        }

        rspPayload[pos++] = i;
        rspPayload[pos++] = p->active ? 1U : 0U;
        rspPayload[pos++] = (uint8_t)p->driverId;
        rspPayload[pos++] = (uint8_t)p->transportMode;
        WriteU16LE(&rspPayload[pos], p->nodeId);
        pos = (uint16_t)(pos + 2U);
        rspPayload[pos++] = flags;
    }

    rspHdr->status = (uint8_t)ESP_ST_OK;
    rspHdr->payloadLen = pos;
}

static void HandleSetPortConfig(const EspFrameHdr_t *reqHdr,
                                const uint8_t *reqPayload,
                                EspFrameHdr_t *rspHdr)
{
    AppPortConfig_t portCfg;
    uint8_t portIdx;
    uint8_t active;
    uint8_t drvId;
    uint8_t mode;
    uint16_t nodeId;
    uint8_t flags = 0U;

    if ((reqPayload == NULL) || (reqHdr->payloadLen < 6U))
    {
        rspHdr->status = (uint8_t)ESP_ST_ERR_LEN;
        return;
    }

    portIdx = reqPayload[0];
    active  = reqPayload[1];
    drvId   = reqPayload[2];
    mode    = reqPayload[3];
    nodeId  = ReadU16LE(&reqPayload[4]);
    if (reqHdr->payloadLen >= 7U)
    {
        flags = reqPayload[6];
    }

    if ((portIdx >= TOTAL_PORTS) || (active > 1U) || (drvId >= (uint8_t)DRIVER_ID_COUNT))
    {
        rspHdr->status = (uint8_t)ESP_ST_ERR_ARG;
        return;
    }

    if (!AppConfig_GetPort((PortIndex_t)portIdx, &portCfg))
    {
        rspHdr->status = (uint8_t)ESP_ST_ERR_ARG;
        return;
    }

    if ((active == 1U) && (drvId != (uint8_t)DRIVER_ID_NONE))
    {
        if (!DriverCatalog_IsCompatible((DriverId_t)drvId,
                                        (PortIndex_t)portIdx,
                                        (PortTransportMode_t)mode))
        {
            rspHdr->status = (uint8_t)ESP_ST_ERR_ARG;
            return;
        }
    }

    portCfg.active          = (active == 1U);
    portCfg.driverId        = (DriverId_t)drvId;
    portCfg.transportMode   = (PortTransportMode_t)mode;
    portCfg.nodeId          = nodeId;
    portCfg.useCustomNodeId = ((flags & (1U << 0)) != 0U);

    if (!AppConfig_SetPort((PortIndex_t)portIdx, &portCfg))
    {
        rspHdr->status = (uint8_t)ESP_ST_ERR_ARG;
        return;
    }

    AppCore_ApplyConfig();
    rspHdr->status = (uint8_t)ESP_ST_OK;
    rspHdr->payloadLen = 0U;
}

static void HandleAcqSet(const EspFrameHdr_t *reqHdr,
                         const uint8_t *reqPayload,
                         EspFrameHdr_t *rspHdr,
                         uint8_t *rspPayload,
                         uint16_t rspCap)
{
    if ((reqPayload == NULL) || (reqHdr->payloadLen < 1U))
    {
        rspHdr->status = (uint8_t)ESP_ST_ERR_LEN;
        return;
    }

    if (reqPayload[0] == 0U)
    {
        AppCore_RequestRunState(false);
    }
    else if (reqPayload[0] == 1U)
    {
        AppCore_RequestRunState(true);
    }
    else
    {
        rspHdr->status = (uint8_t)ESP_ST_ERR_ARG;
        return;
    }

    rspHdr->status = (uint8_t)ESP_ST_OK;
    if ((rspPayload != NULL) && (rspCap >= 1U))
    {
        rspPayload[0] = reqPayload[0];
        rspHdr->payloadLen = 1U;
    }
    else
    {
        rspHdr->payloadLen = 0U;
    }
}

static void HandleListDrivers(EspFrameHdr_t *rspHdr,
                              uint8_t *rspPayload,
                              uint16_t rspCap)
{
    uint16_t count = DriverCatalog_GetCount();
    uint16_t pos = 1U;
    uint8_t packed = 0U;

    if ((rspPayload == NULL) || (rspCap < 1U))
    {
        rspHdr->status = (uint8_t)ESP_ST_ERR_LEN;
        return;
    }

    for (uint16_t i = 0U; i < count; i++)
    {
        const DriverCatalogEntry_t *entry = DriverCatalog_GetByIndex(i);
        size_t nameLen;

        if (entry == NULL)
        {
            continue;
        }

        nameLen = strnlen(entry->shortName, DRIVER_SHORT_NAME_MAX);
        if ((pos + 2U + nameLen) > rspCap)
        {
            break;
        }

        rspPayload[pos++] = (uint8_t)entry->id;
        rspPayload[pos++] = (uint8_t)nameLen;
        if (nameLen > 0U)
        {
            memcpy(&rspPayload[pos], entry->shortName, nameLen);
            pos = (uint16_t)(pos + nameLen);
        }
        packed++;
    }

    rspPayload[0] = packed;
    rspHdr->status = (uint8_t)ESP_ST_OK;
    rspHdr->payloadLen = pos;
}

static void HandlePortCustomCmd(const EspFrameHdr_t *reqHdr,
                                const uint8_t *reqPayload,
                                EspFrameHdr_t *rspHdr)
{
    uint8_t portIdx;
    uint16_t timeoutMs;
    uint16_t cmdLen;

    if ((reqPayload == NULL) || (reqHdr->payloadLen < 4U))
    {
        rspHdr->status = (uint8_t)ESP_ST_ERR_LEN;
        return;
    }

    portIdx   = reqPayload[0];
    timeoutMs = ReadU16LE(&reqPayload[1]);
    cmdLen    = (uint16_t)(reqHdr->payloadLen - 3U);

    if ((portIdx >= TOTAL_PORTS) || (cmdLen == 0U) || (cmdLen > PORT_CUSTOM_CMD_MAX_LEN))
    {
        rspHdr->status = (uint8_t)ESP_ST_ERR_ARG;
        return;
    }

    if (PortManager_IsCustomCmdBusy(portIdx))
    {
        rspHdr->status = (uint8_t)ESP_ST_ERR_BUSY;
        return;
    }

    if (!PortManager_EnqueueCustomCmd(portIdx, &reqPayload[3], cmdLen, (uint32_t)timeoutMs))
    {
        rspHdr->status = (uint8_t)ESP_ST_ERR_BUSY;
        return;
    }

    rspHdr->status = (uint8_t)ESP_ST_OK;
    rspHdr->payloadLen = 0U;
}

static void HandleGetLastCustomRsp(const EspFrameHdr_t *reqHdr,
                                   const uint8_t *reqPayload,
                                   EspFrameHdr_t *rspHdr,
                                   uint8_t *rspPayload,
                                   uint16_t rspCap)
{
    uint8_t portIdx;
    uint8_t cmdStatus = PORT_CUSTOM_ST_NONE;
    uint16_t rspLen = 0U;
    uint16_t maxBytes;

    if ((reqPayload == NULL) || (reqHdr->payloadLen < 1U))
    {
        rspHdr->status = (uint8_t)ESP_ST_ERR_LEN;
        return;
    }

    if ((rspPayload == NULL) || (rspCap < 3U))
    {
        rspHdr->status = (uint8_t)ESP_ST_ERR_LEN;
        return;
    }

    portIdx = reqPayload[0];
    if (portIdx >= TOTAL_PORTS)
    {
        rspHdr->status = (uint8_t)ESP_ST_ERR_ARG;
        return;
    }

    maxBytes = (uint16_t)(rspCap - 3U);
    (void)PortManager_GetLastCustomRsp(portIdx,
                                       &rspPayload[3],
                                       maxBytes,
                                       &rspLen,
                                       &cmdStatus);

    rspPayload[0] = cmdStatus;
    WriteU16LE(&rspPayload[1], rspLen);

    rspHdr->status = (uint8_t)ESP_ST_OK;
    rspHdr->payloadLen = (uint16_t)(3U + rspLen);
}

#define ESP_PORT_COMM_LEN (20U)

static void HandleGetPortComm(const EspFrameHdr_t *reqHdr,
                              const uint8_t *reqPayload,
                              EspFrameHdr_t *rspHdr,
                              uint8_t *rspPayload,
                              uint16_t rspCap)
{
    AppPortConfig_t portCfg;
    PortCommParams_t comm;
    uint8_t portIdx;
    uint8_t ethMode;

    if ((reqPayload == NULL) || (reqHdr->payloadLen < 1U))
    {
        rspHdr->status = (uint8_t)ESP_ST_ERR_LEN;
        return;
    }

    if ((rspPayload == NULL) || (rspCap < ESP_PORT_COMM_LEN))
    {
        rspHdr->status = (uint8_t)ESP_ST_ERR_LEN;
        return;
    }

    portIdx = reqPayload[0];
    if (portIdx >= TOTAL_PORTS)
    {
        rspHdr->status = (uint8_t)ESP_ST_ERR_ARG;
        return;
    }

    if (!AppConfig_GetPort((PortIndex_t)portIdx, &portCfg) ||
        !PortManager_GetPortComm(portIdx, &comm))
    {
        rspHdr->status = (uint8_t)ESP_ST_ERR_ARG;
        return;
    }

    ethMode = (portCfg.transportMode == PORT_MODE_ETH_UDP) ? 1U : 0U;

    rspPayload[0] = portIdx;
    rspPayload[1] = (uint8_t)portCfg.transportMode;
    WriteU32LE(&rspPayload[2], comm.baud);
    rspPayload[6] = comm.dataBits;
    rspPayload[7] = comm.parity;
    rspPayload[8] = comm.stopBits;
    WriteU16LE(&rspPayload[9], portCfg.nodeId);
    rspPayload[11] = ethMode;
    WriteU16LE(&rspPayload[12], portCfg.ethEndpoint.remotePort);
    WriteU16LE(&rspPayload[14], portCfg.ethEndpoint.localPort);
    memcpy(&rspPayload[16], portCfg.ethEndpoint.remoteIp, 4U);

    rspHdr->status = (uint8_t)ESP_ST_OK;
    rspHdr->payloadLen = ESP_PORT_COMM_LEN;
}

static void HandleSetPortComm(const EspFrameHdr_t *reqHdr,
                              const uint8_t *reqPayload,
                              EspFrameHdr_t *rspHdr)
{
    AppPortConfig_t *pc;
    PortCommParams_t comm;
    const DriverCatalogEntry_t *entry;
    uint8_t portIdx;
    uint32_t baud;
    uint8_t dataBits;
    uint8_t parity;
    uint8_t stopBits;
    uint16_t nodeId;
    uint8_t ethMode;
    uint16_t remotePort;
    uint16_t localPort;

    if ((reqPayload == NULL) || (reqHdr->payloadLen < ESP_PORT_COMM_LEN))
    {
        rspHdr->status = (uint8_t)ESP_ST_ERR_LEN;
        return;
    }

    portIdx    = reqPayload[0];
    baud       = ReadU32LE(&reqPayload[2]);
    dataBits   = reqPayload[6];
    parity     = reqPayload[7];
    stopBits   = reqPayload[8];
    nodeId     = ReadU16LE(&reqPayload[9]);
    ethMode    = reqPayload[11];
    remotePort = ReadU16LE(&reqPayload[12]);
    localPort  = ReadU16LE(&reqPayload[14]);

    if ((portIdx >= TOTAL_PORTS) ||
        (baud < 1200U) || (baud > 921600U) ||
        ((dataBits != 7U) && (dataBits != 8U)) ||
        (parity > 2U) ||
        ((stopBits != 1U) && (stopBits != 2U)) ||
        (ethMode > 1U))
    {
        rspHdr->status = (uint8_t)ESP_ST_ERR_ARG;
        return;
    }

    pc = &AppConfig_GetMutable()->ports[portIdx];
    if ((pc->driverId >= DRIVER_ID_THERMO_42C) &&
        (pc->driverId <= DRIVER_ID_THERMO_49I) &&
        (nodeId > 127U))
    {
        rspHdr->status = (uint8_t)ESP_ST_ERR_ARG;
        return;
    }

    comm.baud     = baud;
    comm.dataBits = dataBits;
    comm.parity   = parity;
    comm.stopBits = stopBits;

    if (!PortManager_SetPortComm(portIdx, &comm))
    {
        rspHdr->status = (uint8_t)ESP_ST_ERR_INTERNAL;
        return;
    }

    pc->nodeId = nodeId;
    entry = DriverCatalog_GetEntry(pc->driverId);
    if ((entry != NULL) && ((entry->caps & DRV_CAP_CUSTOM_NODE_ID) != 0U))
    {
        pc->useCustomNodeId = (nodeId != entry->defaultNodeId);
        if ((pc->driverId >= DRIVER_ID_THERMO_42C) &&
            (pc->driverId <= DRIVER_ID_THERMO_49I))
        {
            ThermoDriver_SetPortDeviceId(portIdx, (uint8_t)nodeId);
        }
        else if ((pc->driverId >= DRIVER_ID_API_400A) &&
                 (pc->driverId <= DRIVER_ID_API_101A))
        {
            APIDriver_SetPortDeviceId(portIdx, nodeId);
        }
    }

    memcpy(pc->ethEndpoint.remoteIp, &reqPayload[16], 4U);
    pc->ethEndpoint.remotePort = remotePort;
    pc->ethEndpoint.localPort  = localPort;

    if (portIdx == (uint8_t)PORT_ETH)
    {
        pc->transportMode = (ethMode == 1U) ? PORT_MODE_ETH_UDP : PORT_MODE_ETH_TCP;
        PortManager_ConfigureTransport(PORT_ETH, pc->transportMode, NULL, 0U);
        PortManager_ConfigureEthEndpoint(PORT_ETH, &pc->ethEndpoint);
    }

    rspHdr->status = (uint8_t)ESP_ST_OK;
    rspHdr->payloadLen = 0U;
}

static void HandleWirelessSync(const EspFrameHdr_t *reqHdr,
                               const uint8_t *reqPayload,
                               EspFrameHdr_t *rspHdr,
                               uint8_t *rspPayload,
                               uint16_t rspCap)
{
    WirelessConfig_t wcfg;
    uint8_t flags;
    uint8_t rspFlags = 0U;
    size_t ssidLen;
    size_t passLen;
    size_t bleLen;

    if ((reqPayload == NULL) || (reqHdr->payloadLen != ESP_WIRELESS_SYNC_REQ_LEN))
    {
        rspHdr->status = (uint8_t)ESP_ST_ERR_LEN;
        rspHdr->payloadLen = 0U;
        return;
    }

    if ((rspPayload == NULL) || (rspCap < ESP_WIRELESS_SYNC_RSP_LEN))
    {
        rspHdr->status = (uint8_t)ESP_ST_ERR_LEN;
        rspHdr->payloadLen = 0U;
        return;
    }

    flags = reqPayload[0];
    s_wirelessRt.wifiUp        = ((flags & ESP_WIRELESS_FLAG_WIFI_UP) != 0U);
    s_wirelessRt.bleUp         = ((flags & ESP_WIRELESS_FLAG_BLE_UP) != 0U);
    s_wirelessRt.staConnected  = ((flags & ESP_WIRELESS_FLAG_STA_CONN) != 0U);
    s_wirelessRt.wifiClients   = reqPayload[1];
    s_wirelessRt.bleClients    = reqPayload[2];
    s_wirelessRt.lastErr       = reqPayload[3];
    s_wirelessRt.appliedCfgSeq = ReadU32LE(&reqPayload[4]);
    memcpy(s_wirelessRt.ownIp, &reqPayload[8], 4U);
    memcpy(s_wirelessRt.ownMac, &reqPayload[12], 6U);

    s_lastWirelessRxTick = HAL_GetTick();
    s_wirelessRt.lastRxTick = s_lastWirelessRxTick;
    s_wirelessRt.desiredCfgSeq = s_wirelessCfgSeq;
    s_wirelessRtValid = true;
    s_wirelessRt.online = true;

    memset(&wcfg, 0, sizeof(wcfg));
    if (!AppConfig_GetWireless(&wcfg))
    {
        rspHdr->status = (uint8_t)ESP_ST_ERR_INTERNAL;
        rspHdr->payloadLen = 0U;
        return;
    }

    if (wcfg.wifiEnabled)
    {
        rspFlags |= (1U << 0);
    }
    if (wcfg.bleEnabled)
    {
        rspFlags |= (1U << 1);
    }

    ssidLen = strnlen(wcfg.wifiSsid, 32U);
    passLen = strnlen(wcfg.wifiPass, 64U);
    bleLen  = strnlen(wcfg.bleName, 20U);

    memset(rspPayload, 0, ESP_WIRELESS_SYNC_RSP_LEN);
    WriteU32LE(&rspPayload[0], s_wirelessCfgSeq);
    rspPayload[4] = rspFlags;
    rspPayload[5] = wcfg.wifiMode;
    rspPayload[6] = (uint8_t)ssidLen;
    rspPayload[7] = (uint8_t)passLen;
    rspPayload[8] = (uint8_t)bleLen;
    if (ssidLen > 0U)
    {
        memcpy(&rspPayload[9], wcfg.wifiSsid, ssidLen);
    }
    if (passLen > 0U)
    {
        memcpy(&rspPayload[41], wcfg.wifiPass, passLen);
    }
    if (bleLen > 0U)
    {
        memcpy(&rspPayload[105], wcfg.bleName, bleLen);
    }

    rspHdr->status = (uint8_t)ESP_ST_OK;
    rspHdr->payloadLen = ESP_WIRELESS_SYNC_RSP_LEN;
}

static void HandleWirelessDevices(const EspFrameHdr_t *reqHdr,
                                  const uint8_t *reqPayload,
                                  EspFrameHdr_t *rspHdr)
{
    uint8_t kind;
    uint8_t total;
    uint8_t offset;
    uint8_t count;
    EspWirelessDevice_t *dstList;
    uint8_t *dstCount;
    uint16_t expectedLen;

    if ((reqPayload == NULL) || (reqHdr->payloadLen < ESP_WIRELESS_DEV_HDR_LEN))
    {
        rspHdr->status = (uint8_t)ESP_ST_ERR_LEN;
        rspHdr->payloadLen = 0U;
        return;
    }

    kind   = reqPayload[0];
    total  = reqPayload[1];
    offset = reqPayload[2];
    count  = reqPayload[3];

    if ((kind > ESP_WIRELESS_KIND_BLE) ||
        (total > ESP_WIRELESS_MAX_DEVICES) ||
        (count > ESP_WIRELESS_DEV_MAX_PER_PKT))
    {
        rspHdr->status = (uint8_t)ESP_ST_ERR_ARG;
        rspHdr->payloadLen = 0U;
        return;
    }

    if ((offset > total) || ((uint16_t)offset + (uint16_t)count > (uint16_t)total))
    {
        rspHdr->status = (uint8_t)ESP_ST_ERR_ARG;
        rspHdr->payloadLen = 0U;
        return;
    }

    expectedLen = (uint16_t)(ESP_WIRELESS_DEV_HDR_LEN +
                             ((uint16_t)count * ESP_WIRELESS_DEV_ENTRY_LEN));
    if (reqHdr->payloadLen != expectedLen)
    {
        rspHdr->status = (uint8_t)ESP_ST_ERR_LEN;
        rspHdr->payloadLen = 0U;
        return;
    }

    if (kind == ESP_WIRELESS_KIND_WIFI)
    {
        dstList  = s_wifiDevices;
        dstCount = &s_wifiDeviceCount;
    }
    else
    {
        dstList  = s_bleDevices;
        dstCount = &s_bleDeviceCount;
    }

    if (total == 0U)
    {
        memset(dstList, 0, sizeof(EspWirelessDevice_t) * ESP_WIRELESS_MAX_DEVICES);
        *dstCount = 0U;
    }
    else
    {
        for (uint8_t i = 0U; i < count; i++)
        {
            uint16_t base = (uint16_t)(ESP_WIRELESS_DEV_HDR_LEN +
                                       ((uint16_t)i * ESP_WIRELESS_DEV_ENTRY_LEN));
            EspWirelessDevice_t *ent = &dstList[offset + i];

            memcpy(ent->mac, &reqPayload[base + 0U], 6U);
            memcpy(ent->ip, &reqPayload[base + 6U], 4U);
            ent->rssi  = (int8_t)reqPayload[base + 10U];
            ent->flags = reqPayload[base + 11U];
            memcpy(ent->name, &reqPayload[base + 12U], sizeof(ent->name) - 1U);
            ent->name[sizeof(ent->name) - 1U] = '\0';
        }
        *dstCount = total;
        if (total < ESP_WIRELESS_MAX_DEVICES)
        {
            memset(&dstList[total], 0,
                   sizeof(EspWirelessDevice_t) * (ESP_WIRELESS_MAX_DEVICES - total));
        }
    }

    s_lastWirelessRxTick = HAL_GetTick();
    s_wirelessRt.lastRxTick = s_lastWirelessRxTick;
    s_wirelessRtValid = true;
    s_wirelessRt.online = true;

    rspHdr->status = (uint8_t)ESP_ST_OK;
    rspHdr->payloadLen = 0U;
}

#define ESP_RTC_GET_RSP_LEN      (8U)
#define ESP_RTC_SET_REQ_LEN      (8U)
#define ESP_RTC_SET_RSP_LEN      (1U)
#define ESP_WIRELESS_SET_REQ_LEN (122U)
#define ESP_WIRELESS_SET_RSP_LEN (4U)

static void HandleGetRtc(EspFrameHdr_t *rspHdr,
                         uint8_t *rspPayload,
                         uint16_t rspCap)
{
    DS3231_DateTime_t dt;
    bool valid;

    if ((rspPayload == NULL) || (rspCap < ESP_RTC_GET_RSP_LEN))
    {
        rspHdr->status = (uint8_t)ESP_ST_ERR_LEN;
        return;
    }

    RTC_Service_GetDateTime(&dt);
    valid = RTC_Service_IsTimeValid();

    WriteU16LE(&rspPayload[0], dt.year);
    rspPayload[2] = dt.month;
    rspPayload[3] = dt.day;
    rspPayload[4] = dt.hours;
    rspPayload[5] = dt.minutes;
    rspPayload[6] = dt.seconds;
    rspPayload[7] = valid ? 1U : 0U;

    rspHdr->status = (uint8_t)ESP_ST_OK;
    rspHdr->payloadLen = ESP_RTC_GET_RSP_LEN;
}

static void HandleSetRtc(const EspFrameHdr_t *reqHdr,
                         const uint8_t *reqPayload,
                         EspFrameHdr_t *rspHdr,
                         uint8_t *rspPayload,
                         uint16_t rspCap)
{
    DS3231_DateTime_t dt;

    if ((reqPayload == NULL) || (reqHdr->payloadLen != ESP_RTC_SET_REQ_LEN))
    {
        rspHdr->status = (uint8_t)ESP_ST_ERR_LEN;
        return;
    }

    if ((rspPayload == NULL) || (rspCap < ESP_RTC_SET_RSP_LEN))
    {
        rspHdr->status = (uint8_t)ESP_ST_ERR_LEN;
        return;
    }

    dt.year      = ReadU16LE(&reqPayload[0]);
    dt.month     = reqPayload[2];
    dt.day       = reqPayload[3];
    dt.hours     = reqPayload[4];
    dt.minutes   = reqPayload[5];
    dt.seconds   = reqPayload[6];
    dt.dayOfWeek = reqPayload[7];

    if ((dt.year < 2000U) || (dt.year > 2099U) ||
        (dt.month < 1U) || (dt.month > 12U) ||
        (dt.day < 1U) || (dt.day > 31U) ||
        (dt.hours > 23U) ||
        (dt.minutes > 59U) ||
        (dt.seconds > 59U) ||
        (dt.dayOfWeek < 1U) || (dt.dayOfWeek > 7U))
    {
        rspHdr->status = (uint8_t)ESP_ST_ERR_ARG;
        return;
    }

    if (!RTC_Service_SetDateTime(&dt))
    {
        rspHdr->status = (uint8_t)ESP_ST_ERR_INTERNAL;
        return;
    }

    rspPayload[0] = RTC_Service_IsTimeValid() ? 1U : 0U;
    rspHdr->status = (uint8_t)ESP_ST_OK;
    rspHdr->payloadLen = ESP_RTC_SET_RSP_LEN;
}

static void HandleSetWirelessConfig(const EspFrameHdr_t *reqHdr,
                                    const uint8_t *reqPayload,
                                    EspFrameHdr_t *rspHdr,
                                    uint8_t *rspPayload,
                                    uint16_t rspCap)
{
    WirelessConfig_t wcfg;
    WirelessConfig_t prevWcfg;
    uint8_t flags;
    uint8_t wifiMode;
    uint8_t ssidLen;
    uint8_t passLen;
    uint8_t bleLen;
    uint8_t saveFlag;
    bool hadPrev;

    if ((reqPayload == NULL) || (reqHdr->payloadLen != ESP_WIRELESS_SET_REQ_LEN))
    {
        rspHdr->status = (uint8_t)ESP_ST_ERR_LEN;
        return;
    }

    if ((rspPayload == NULL) || (rspCap < ESP_WIRELESS_SET_RSP_LEN))
    {
        rspHdr->status = (uint8_t)ESP_ST_ERR_LEN;
        return;
    }

    flags    = reqPayload[0];
    wifiMode = reqPayload[1];
    ssidLen  = reqPayload[2];
    passLen  = reqPayload[3];
    bleLen   = reqPayload[4];
    saveFlag = reqPayload[121];

    if ((wifiMode > (uint8_t)WIFI_MODE_AP_STA) ||
        (ssidLen > 32U) || (passLen > 64U) || (bleLen > 20U) ||
        (saveFlag > 1U))
    {
        rspHdr->status = (uint8_t)ESP_ST_ERR_ARG;
        return;
    }

    memset(&wcfg, 0, sizeof(wcfg));
    wcfg.wifiEnabled = ((flags & (1U << 0)) != 0U);
    wcfg.bleEnabled  = ((flags & (1U << 1)) != 0U);
    wcfg.wifiMode    = wifiMode;
    if (ssidLen > 0U)
    {
        memcpy(wcfg.wifiSsid, &reqPayload[5], ssidLen);
    }
    if (passLen > 0U)
    {
        memcpy(wcfg.wifiPass, &reqPayload[37], passLen);
    }
    if (bleLen > 0U)
    {
        memcpy(wcfg.bleName, &reqPayload[101], bleLen);
    }

    hadPrev = AppConfig_GetWireless(&prevWcfg);
    if (!AppConfig_SetWireless(&wcfg))
    {
        rspHdr->status = (uint8_t)ESP_ST_ERR_ARG;
        return;
    }

    if (saveFlag == 1U)
    {
        if (!AppConfig_SaveToNvm())
        {
            if (hadPrev)
            {
                (void)AppConfig_SetWireless(&prevWcfg);
            }
            rspHdr->status = (uint8_t)ESP_ST_ERR_INTERNAL;
            return;
        }
    }

    EspLinkDispatch_NotifyWirelessCfgChanged();
    WriteU32LE(&rspPayload[0], s_wirelessCfgSeq);
    rspHdr->status = (uint8_t)ESP_ST_OK;
    rspHdr->payloadLen = ESP_WIRELESS_SET_RSP_LEN;
}

void EspLink_DispatchHook(const EspFrameHdr_t *reqHdr,
                          const uint8_t *reqPayload,
                          EspFrameHdr_t *rspHdr,
                          uint8_t *rspPayload,
                          uint16_t rspCap)
{
    if ((reqHdr == NULL) || (rspHdr == NULL))
    {
        return;
    }

    rspHdr->type = (uint8_t)ESP_FRAME_RSP;
    rspHdr->cmdId = reqHdr->cmdId;
    rspHdr->seq = reqHdr->seq;
    rspHdr->flags = 0U;
    rspHdr->payloadLen = 0U;

    switch ((EspCmdId_t)reqHdr->cmdId)
    {
        case ESP_CMD_PING:
            HandlePing(reqHdr, reqPayload, rspHdr, rspPayload, rspCap);
            break;

        case ESP_CMD_GET_STATUS:
            HandleGetStatus(rspHdr, rspPayload, rspCap);
            break;

        case ESP_CMD_GET_ALARMS:
            HandleGetAlarms(rspHdr, rspPayload, rspCap);
            break;

        case ESP_CMD_GET_CONFIG:
            HandleGetConfig(rspHdr, rspPayload, rspCap);
            break;

        case ESP_CMD_SET_PORT_CONFIG:
            HandleSetPortConfig(reqHdr, reqPayload, rspHdr);
            break;

        case ESP_CMD_CFG_SAVE:
            rspHdr->status = AppConfig_SaveToNvm()
                ? (uint8_t)ESP_ST_OK
                : (uint8_t)ESP_ST_ERR_INTERNAL;
            break;

        case ESP_CMD_CFG_LOAD:
            if (ConfigNvm_Load(AppConfig_GetMutable()))
            {
                AppCore_ApplyConfig();
                EspLinkDispatch_NotifyWirelessCfgChanged();
                rspHdr->status = (uint8_t)ESP_ST_OK;
            }
            else
            {
                rspHdr->status = (uint8_t)ESP_ST_ERR_NOT_FOUND;
            }
            break;

        case ESP_CMD_CFG_RESET:
        {
            AppConfig_t prevCfg = *AppConfig_Get();
            if (AppConfig_ResetToDefaultsAndSave())
            {
                AppCore_ApplyConfig();
                rspHdr->status = (uint8_t)ESP_ST_OK;
            }
            else
            {
                *AppConfig_GetMutable() = prevCfg;
                rspHdr->status = (uint8_t)ESP_ST_ERR_INTERNAL;
            }
            break;
        }

        case ESP_CMD_ACQ_SET:
            HandleAcqSet(reqHdr, reqPayload, rspHdr, rspPayload, rspCap);
            break;

        case ESP_CMD_LIST_DRIVERS:
            HandleListDrivers(rspHdr, rspPayload, rspCap);
            break;

        case ESP_CMD_PORT_CUSTOM_CMD:
            HandlePortCustomCmd(reqHdr, reqPayload, rspHdr);
            break;

        case ESP_CMD_GET_LAST_CUSTOM_RSP:
            HandleGetLastCustomRsp(reqHdr, reqPayload, rspHdr, rspPayload, rspCap);
            break;

        case ESP_CMD_CLEAR_ALARMS:
            AlarmManager_ClearAll();
            rspHdr->status = (uint8_t)ESP_ST_OK;
            break;

        case ESP_CMD_WIRELESS_SYNC:
            HandleWirelessSync(reqHdr, reqPayload, rspHdr, rspPayload, rspCap);
            break;

        case ESP_CMD_WIRELESS_DEVICES:
            HandleWirelessDevices(reqHdr, reqPayload, rspHdr);
            break;

        case ESP_CMD_GET_RTC:
            HandleGetRtc(rspHdr, rspPayload, rspCap);
            break;

        case ESP_CMD_SET_RTC:
            HandleSetRtc(reqHdr, reqPayload, rspHdr, rspPayload, rspCap);
            break;

        case ESP_CMD_SET_WIRELESS_CONFIG:
            HandleSetWirelessConfig(reqHdr, reqPayload, rspHdr, rspPayload, rspCap);
            break;

        case ESP_CMD_GET_PORT_COMM:
            HandleGetPortComm(reqHdr, reqPayload, rspHdr, rspPayload, rspCap);
            break;

        case ESP_CMD_SET_PORT_COMM:
            HandleSetPortComm(reqHdr, reqPayload, rspHdr);
            break;

        default:
            rspHdr->status = (uint8_t)ESP_ST_ERR_UNSUPPORTED;
            break;
    }
}

void EspLinkDispatch_NotifyWirelessCfgChanged(void)
{
    s_wirelessCfgSeq++;
    if (s_wirelessCfgSeq == 0U)
    {
        s_wirelessCfgSeq = 1U;
    }
    s_wirelessRt.desiredCfgSeq = s_wirelessCfgSeq;
    s_wifiDeviceCount = 0U;
    s_bleDeviceCount = 0U;
    memset(s_wifiDevices, 0, sizeof(s_wifiDevices));
    memset(s_bleDevices, 0, sizeof(s_bleDevices));
}

void EspLinkDispatch_GetWirelessRuntime(EspWirelessRuntime_t *out)
{
    if (out == NULL)
    {
        return;
    }

    *out = s_wirelessRt;
    out->desiredCfgSeq = s_wirelessCfgSeq;
    out->online = s_wirelessRtValid &&
                  ((HAL_GetTick() - s_lastWirelessRxTick) <= ESP_WIRELESS_STALE_MS);
}

uint8_t EspLinkDispatch_GetWirelessDevices(uint8_t kind,
                                           EspWirelessDevice_t *outBuf,
                                           uint8_t maxCount)
{
    const EspWirelessDevice_t *srcList;
    uint8_t total;
    uint8_t toCopy;

    if (kind == ESP_WIRELESS_KIND_WIFI)
    {
        srcList = s_wifiDevices;
        total   = s_wifiDeviceCount;
    }
    else if (kind == ESP_WIRELESS_KIND_BLE)
    {
        srcList = s_bleDevices;
        total   = s_bleDeviceCount;
    }
    else
    {
        return 0U;
    }

    if ((outBuf != NULL) && (maxCount > 0U))
    {
        toCopy = (total < maxCount) ? total : maxCount;
        if (toCopy > 0U)
        {
            memcpy(outBuf, srcList, sizeof(EspWirelessDevice_t) * toCopy);
        }
    }

    return total;
}
