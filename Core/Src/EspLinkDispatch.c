#include "EspLinkDispatch.h"

#include "AlarmManager.h"
#include "AppConfig.h"
#include "AppCore.h"
#include "ConfigNvm.h"
#include "DriverCatalog.h"
#include "EspLink.h"
#include "PortManager.h"
#include "data_security.h"
#include "main.h"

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
                rspHdr->status = (uint8_t)ESP_ST_OK;
            }
            else
            {
                rspHdr->status = (uint8_t)ESP_ST_ERR_NOT_FOUND;
            }
            break;

        case ESP_CMD_CFG_RESET:
            AppConfig_LoadDefaults();
            AppCore_ApplyConfig();
            rspHdr->status = (uint8_t)ESP_ST_OK;
            break;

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

        default:
            rspHdr->status = (uint8_t)ESP_ST_ERR_UNSUPPORTED;
            break;
    }
}
