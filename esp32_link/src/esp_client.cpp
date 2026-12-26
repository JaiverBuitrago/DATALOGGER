#include "esp_client.h"
#include "spi_link.h"

#include <string.h>

static uint8_t          s_nextSeq = 1U;
static EspClientStats_t s_stats;
static EspStatus_t      s_lastMcuStatus = ESP_ST_OK;

static uint8_t s_txFrame[ESP_FRAME_SIZE];
static uint8_t s_rxFrame[ESP_FRAME_SIZE];
static uint8_t s_rxPayload[ESP_MAX_PAYLOAD];
static uint8_t s_workBuf[ESP_MAX_PAYLOAD];

static uint16_t ReadU16Le(const uint8_t *src)
{
    return (uint16_t)((uint16_t)src[0] | ((uint16_t)src[1] << 8U));
}

static void WriteU16Le(uint8_t *dst, uint16_t val)
{
    dst[0] = (uint8_t)(val & 0xFFU);
    dst[1] = (uint8_t)((val >> 8U) & 0xFFU);
}

static uint32_t ReadU32Le(const uint8_t *src)
{
    return ((uint32_t)src[0]) |
           ((uint32_t)src[1] << 8U) |
           ((uint32_t)src[2] << 16U) |
           ((uint32_t)src[3] << 24U);
}

static void WriteU32Le(uint8_t *dst, uint32_t val)
{
    dst[0] = (uint8_t)(val & 0xFFU);
    dst[1] = (uint8_t)((val >> 8U) & 0xFFU);
    dst[2] = (uint8_t)((val >> 16U) & 0xFFU);
    dst[3] = (uint8_t)((val >> 24U) & 0xFFU);
}

static EspClientResult_t Exchange(uint8_t cmdId,
                                  const uint8_t *txPayload,
                                  uint16_t txLen,
                                  uint8_t *outPayload,
                                  uint16_t outCap,
                                  uint16_t *outLen)
{
    EspFrameHdr_t reqHdr;
    EspFrameHdr_t rspHdr;
    EspStatus_t protoSt;
    esp_err_t spiErr;
    uint8_t seq;

    if ((txLen > ESP_MAX_PAYLOAD) || ((txLen > 0U) && (txPayload == NULL)))
    {
        return ESP_CLI_ERR_ARG;
    }

    if ((outCap > 0U) && (outPayload == NULL))
    {
        return ESP_CLI_ERR_ARG;
    }

    seq = s_nextSeq++;
    reqHdr.type       = (uint8_t)ESP_FRAME_CMD;
    reqHdr.cmdId      = cmdId;
    reqHdr.seq        = seq;
    reqHdr.status     = (uint8_t)ESP_ST_OK;
    reqHdr.flags      = 0U;
    reqHdr.payloadLen = txLen;

    protoSt = EspProto_EncodeFrame(s_txFrame, sizeof(s_txFrame), &reqHdr, txPayload);
    if (protoSt != ESP_ST_OK)
    {
        s_stats.proto_err++;
        return ESP_CLI_ERR_PROTO;
    }

    s_stats.tx++;
    spiErr = SpiLink_Transact(s_txFrame, s_rxFrame);
    if (spiErr != ESP_OK)
    {
        s_stats.spi_err++;
        return ESP_CLI_ERR_SPI;
    }

    (void)memset(&rspHdr, 0, sizeof(rspHdr));
    protoSt = EspProto_DecodeFrame(s_rxFrame,
                                   sizeof(s_rxFrame),
                                   &rspHdr,
                                   s_rxPayload,
                                   sizeof(s_rxPayload));
    if (protoSt != ESP_ST_OK)
    {
        if (protoSt == ESP_ST_ERR_CRC)
        {
            s_stats.crc_err++;
            return ESP_CLI_ERR_CRC;
        }
        s_stats.proto_err++;
        return ESP_CLI_ERR_PROTO;
    }

    if ((rspHdr.type != (uint8_t)ESP_FRAME_RSP) || (rspHdr.cmdId != cmdId))
    {
        s_stats.type_err++;
        return ESP_CLI_ERR_TYPE;
    }

    if (rspHdr.seq != seq)
    {
        s_stats.seq_err++;
        return ESP_CLI_ERR_SEQ;
    }

    s_lastMcuStatus = (EspStatus_t)rspHdr.status;
    if (rspHdr.status != (uint8_t)ESP_ST_OK)
    {
        s_stats.status_err++;
        return ESP_CLI_ERR_STATUS;
    }

    if (rspHdr.payloadLen > outCap)
    {
        s_stats.proto_err++;
        return ESP_CLI_ERR_LEN;
    }

    if ((rspHdr.payloadLen > 0U) && (outPayload != NULL))
    {
        (void)memcpy(outPayload, s_rxPayload, rspHdr.payloadLen);
    }

    if (outLen != NULL)
    {
        *outLen = rspHdr.payloadLen;
    }

    s_stats.rx_ok++;
    return ESP_CLI_OK;
}

void EspClient_Init(void)
{
    s_nextSeq = 1U;
    s_lastMcuStatus = ESP_ST_OK;
    (void)memset(&s_stats, 0, sizeof(s_stats));
}

void EspClient_ResetStats(void)
{
    (void)memset(&s_stats, 0, sizeof(s_stats));
}

void EspClient_GetStats(EspClientStats_t *out)
{
    if (out != NULL)
    {
        *out = s_stats;
    }
}

EspStatus_t EspClient_GetLastMcuStatus(void)
{
    return s_lastMcuStatus;
}

EspClientResult_t EspClient_Ping(const uint8_t *txPayload,
                                 uint16_t txLen,
                                 uint8_t *rxPayload,
                                 uint16_t rxCap,
                                 uint16_t *rxLen)
{
    uint16_t gotLen = 0U;
    EspClientResult_t res;

    if ((txLen > ESP_MAX_PAYLOAD) || ((txLen > 0U) && (txPayload == NULL)))
    {
        return ESP_CLI_ERR_ARG;
    }

    res = Exchange((uint8_t)ESP_CMD_PING, txPayload, txLen, rxPayload, rxCap, &gotLen);
    if (res != ESP_CLI_OK)
    {
        return res;
    }

    if (gotLen != txLen)
    {
        s_stats.proto_err++;
        return ESP_CLI_ERR_LEN;
    }

    if ((txLen > 0U) && (rxPayload != NULL) && (memcmp(txPayload, rxPayload, txLen) != 0))
    {
        s_stats.proto_err++;
        return ESP_CLI_ERR_PROTO;
    }

    if (rxLen != NULL)
    {
        *rxLen = gotLen;
    }

    return ESP_CLI_OK;
}

EspClientResult_t EspClient_GetStatus(EspStatusPayload_t *out)
{
    uint8_t buf[ESP_CLIENT_STATUS_LEN];
    uint16_t gotLen = 0U;
    EspClientResult_t res;

    if (out == NULL)
    {
        return ESP_CLI_ERR_ARG;
    }

    res = Exchange((uint8_t)ESP_CMD_GET_STATUS, NULL, 0U, buf, sizeof(buf), &gotLen);
    if (res != ESP_CLI_OK)
    {
        return res;
    }

    if (gotLen != ESP_CLIENT_STATUS_LEN)
    {
        s_stats.proto_err++;
        return ESP_CLI_ERR_LEN;
    }

    out->acqActive    = buf[0];
    out->sdFlags      = buf[1];
    out->activePorts  = buf[2];
    out->activeAlarms = buf[3];
    out->uptimeMs     = ReadU32Le(&buf[4]);
    out->generalMask  = ReadU32Le(&buf[8]);
    out->rxFrames     = ReadU32Le(&buf[12]);
    out->txFrames     = ReadU32Le(&buf[16]);
    out->errSum       = ReadU32Le(&buf[20]);
    out->linkState    = buf[24];

    return ESP_CLI_OK;
}

EspClientResult_t EspClient_GetAlarms(EspAlarmsPayload_t *out)
{
    uint8_t *buf = s_workBuf;
    uint16_t gotLen = 0U;
    uint16_t pos = 6U;
    uint8_t packed;
    EspClientResult_t res;

    if (out == NULL)
    {
        return ESP_CLI_ERR_ARG;
    }

    (void)memset(out, 0, sizeof(*out));
    res = Exchange((uint8_t)ESP_CMD_GET_ALARMS, NULL, 0U, buf, sizeof(s_workBuf), &gotLen);
    if (res != ESP_CLI_OK)
    {
        return res;
    }

    if (gotLen < 6U)
    {
        s_stats.proto_err++;
        return ESP_CLI_ERR_LEN;
    }

    out->generalMask = ReadU32Le(&buf[0]);
    out->activeCount = buf[4];
    packed           = buf[5];

    if (packed > ESP_CLIENT_MAX_ALARMS)
    {
        s_stats.proto_err++;
        return ESP_CLI_ERR_LEN;
    }

    for (uint8_t i = 0U; i < packed; i++)
    {
        uint8_t labelLen;
        uint8_t copyLen;

        if ((uint16_t)(pos + 3U) > gotLen)
        {
            s_stats.proto_err++;
            return ESP_CLI_ERR_LEN;
        }

        out->items[i].isGeneral = buf[pos++];
        out->items[i].port      = buf[pos++];
        labelLen                = buf[pos++];

        if ((uint16_t)(pos + labelLen) > gotLen)
        {
            s_stats.proto_err++;
            return ESP_CLI_ERR_LEN;
        }

        copyLen = (labelLen < (ESP_CLIENT_ALARM_LABEL_MAX - 1U))
            ? labelLen
            : (uint8_t)(ESP_CLIENT_ALARM_LABEL_MAX - 1U);
        if (copyLen > 0U)
        {
            (void)memcpy(out->items[i].label, &buf[pos], copyLen);
        }
        out->items[i].label[copyLen] = '\0';
        out->items[i].labelLen = copyLen;
        pos = (uint16_t)(pos + labelLen);
    }

    out->packedCount = packed;
    return ESP_CLI_OK;
}

EspClientResult_t EspClient_ListDrivers(EspDriversPayload_t *out)
{
    uint8_t *buf = s_workBuf;
    uint16_t gotLen = 0U;
    uint16_t pos = 1U;
    uint8_t packed;
    EspClientResult_t res;

    if (out == NULL)
    {
        return ESP_CLI_ERR_ARG;
    }

    (void)memset(out, 0, sizeof(*out));
    res = Exchange((uint8_t)ESP_CMD_LIST_DRIVERS, NULL, 0U, buf, sizeof(s_workBuf), &gotLen);
    if (res != ESP_CLI_OK)
    {
        return res;
    }

    if (gotLen < 1U)
    {
        s_stats.proto_err++;
        return ESP_CLI_ERR_LEN;
    }

    packed = buf[0];
    if (packed > ESP_CLIENT_MAX_DRIVERS)
    {
        s_stats.proto_err++;
        return ESP_CLI_ERR_LEN;
    }

    for (uint8_t i = 0U; i < packed; i++)
    {
        uint8_t nameLen;
        uint8_t copyLen;

        if ((uint16_t)(pos + 2U) > gotLen)
        {
            s_stats.proto_err++;
            return ESP_CLI_ERR_LEN;
        }

        out->items[i].id = buf[pos++];
        nameLen          = buf[pos++];

        if ((uint16_t)(pos + nameLen) > gotLen)
        {
            s_stats.proto_err++;
            return ESP_CLI_ERR_LEN;
        }

        copyLen = (nameLen < (ESP_CLIENT_DRV_NAME_MAX - 1U))
            ? nameLen
            : (uint8_t)(ESP_CLIENT_DRV_NAME_MAX - 1U);
        if (copyLen > 0U)
        {
            (void)memcpy(out->items[i].shortName, &buf[pos], copyLen);
        }
        out->items[i].shortName[copyLen] = '\0';
        out->items[i].nameLen = copyLen;
        pos = (uint16_t)(pos + nameLen);
    }

    out->packedCount = packed;
    return ESP_CLI_OK;
}

EspClientResult_t EspClient_GetConfig(EspConfigPayload_t *out)
{
    uint8_t *buf = s_workBuf;
    uint16_t gotLen = 0U;
    uint16_t pos = 1U;
    uint8_t totalPorts;
    EspClientResult_t res;

    if (out == NULL)
    {
        return ESP_CLI_ERR_ARG;
    }

    (void)memset(out, 0, sizeof(*out));
    res = Exchange((uint8_t)ESP_CMD_GET_CONFIG, NULL, 0U, buf, sizeof(s_workBuf), &gotLen);
    if (res != ESP_CLI_OK)
    {
        return res;
    }

    if (gotLen < 1U)
    {
        s_stats.proto_err++;
        return ESP_CLI_ERR_LEN;
    }

    totalPorts = buf[0];
    if ((totalPorts > ESP_CLIENT_MAX_PORTS) ||
        (gotLen < (uint16_t)(1U + ((uint16_t)totalPorts * ESP_CLIENT_PORT_CFG_LEN))))
    {
        s_stats.proto_err++;
        return ESP_CLI_ERR_LEN;
    }

    for (uint8_t i = 0U; i < totalPorts; i++)
    {
        out->ports[i].portIdx       = buf[pos++];
        out->ports[i].active        = buf[pos++];
        out->ports[i].driverId      = buf[pos++];
        out->ports[i].transportMode = buf[pos++];
        out->ports[i].nodeId        = ReadU16Le(&buf[pos]);
        pos = (uint16_t)(pos + 2U);
        out->ports[i].flags         = buf[pos++];
    }

    out->totalPorts = totalPorts;
    return ESP_CLI_OK;
}

EspClientResult_t EspClient_WirelessSync(const EspWirelessSyncReq_t *req,
                                         EspWirelessCfgRsp_t *outCfg)
{
    uint8_t txBuf[ESP_CLIENT_WIRELESS_SYNC_TX_LEN];
    uint8_t rxBuf[ESP_CLIENT_WIRELESS_SYNC_RX_LEN];
    uint16_t gotLen = 0U;
    EspClientResult_t res;
    uint8_t ssidLen;
    uint8_t passLen;
    uint8_t bleLen;

    if ((req == NULL) || (outCfg == NULL))
    {
        return ESP_CLI_ERR_ARG;
    }

    (void)memset(txBuf, 0, sizeof(txBuf));
    txBuf[0] = req->flags;
    txBuf[1] = req->wifiClients;
    txBuf[2] = req->bleClients;
    txBuf[3] = req->lastErr;
    WriteU32Le(&txBuf[4], req->appliedCfgSeq);
    (void)memcpy(&txBuf[8], req->ownIp, 4U);
    (void)memcpy(&txBuf[12], req->ownMac, 6U);

    res = Exchange((uint8_t)ESP_CMD_WIRELESS_SYNC,
                   txBuf,
                   (uint16_t)sizeof(txBuf),
                   rxBuf,
                   (uint16_t)sizeof(rxBuf),
                   &gotLen);
    if (res != ESP_CLI_OK)
    {
        return res;
    }

    if (gotLen != ESP_CLIENT_WIRELESS_SYNC_RX_LEN)
    {
        s_stats.proto_err++;
        return ESP_CLI_ERR_LEN;
    }

    ssidLen = rxBuf[6];
    passLen = rxBuf[7];
    bleLen  = rxBuf[8];
    if ((ssidLen > 32U) || (passLen > 64U) || (bleLen > 20U))
    {
        s_stats.proto_err++;
        return ESP_CLI_ERR_LEN;
    }

    (void)memset(outCfg, 0, sizeof(*outCfg));
    outCfg->desiredCfgSeq = ReadU32Le(&rxBuf[0]);
    outCfg->flags         = rxBuf[4];
    outCfg->wifiMode      = rxBuf[5];
    outCfg->ssidLen       = ssidLen;
    outCfg->passLen       = passLen;
    outCfg->bleNameLen    = bleLen;
    if (ssidLen > 0U)
    {
        (void)memcpy(outCfg->ssid, &rxBuf[9], ssidLen);
    }
    if (passLen > 0U)
    {
        (void)memcpy(outCfg->pass, &rxBuf[41], passLen);
    }
    if (bleLen > 0U)
    {
        (void)memcpy(outCfg->bleName, &rxBuf[105], bleLen);
    }

    return ESP_CLI_OK;
}

EspClientResult_t EspClient_PushWirelessDevices(uint8_t kind,
                                                const EspWirelessDev_t *devs,
                                                uint8_t total)
{
    uint8_t *txBuf = s_workBuf;
    uint16_t gotLen = 0U;
    uint8_t offset = 0U;

    if ((kind > ESP_CLIENT_WL_KIND_BLE) ||
        (total > ESP_CLIENT_WIRELESS_MAX_DEVS) ||
        ((total > 0U) && (devs == NULL)))
    {
        return ESP_CLI_ERR_ARG;
    }

    if (total == 0U)
    {
        txBuf[0] = kind;
        txBuf[1] = 0U;
        txBuf[2] = 0U;
        txBuf[3] = 0U;
        return Exchange((uint8_t)ESP_CMD_WIRELESS_DEVICES,
                        txBuf,
                        ESP_CLIENT_WIRELESS_DEV_HDR_LEN,
                        NULL,
                        0U,
                        &gotLen);
    }

    while (offset < total)
    {
        uint8_t rem = (uint8_t)(total - offset);
        uint8_t count = (rem > ESP_CLIENT_WIRELESS_DEV_PER_PKT)
                            ? ESP_CLIENT_WIRELESS_DEV_PER_PKT
                            : rem;
        uint16_t payloadLen = (uint16_t)(ESP_CLIENT_WIRELESS_DEV_HDR_LEN +
                                         ((uint16_t)count * ESP_CLIENT_WIRELESS_DEV_ENT_LEN));
        EspClientResult_t res;

        txBuf[0] = kind;
        txBuf[1] = total;
        txBuf[2] = offset;
        txBuf[3] = count;

        for (uint8_t i = 0U; i < count; i++)
        {
            uint16_t base = (uint16_t)(ESP_CLIENT_WIRELESS_DEV_HDR_LEN +
                                       ((uint16_t)i * ESP_CLIENT_WIRELESS_DEV_ENT_LEN));
            const EspWirelessDev_t *src = &devs[offset + i];

            (void)memcpy(&txBuf[base + 0U], src->mac, 6U);
            (void)memcpy(&txBuf[base + 6U], src->ip, 4U);
            txBuf[base + 10U] = (uint8_t)src->rssi;
            txBuf[base + 11U] = src->flags;
            (void)memset(&txBuf[base + 12U], 0, 28U);
            size_t nameLen = strnlen(src->name, 27U);
            if (nameLen > 0U)
            {
                (void)memcpy(&txBuf[base + 12U], src->name, nameLen);
            }
        }

        res = Exchange((uint8_t)ESP_CMD_WIRELESS_DEVICES,
                       txBuf,
                       payloadLen,
                       NULL,
                       0U,
                       &gotLen);
        if (res != ESP_CLI_OK)
        {
            return res;
        }

        offset = (uint8_t)(offset + count);
    }

    return ESP_CLI_OK;
}

EspClientResult_t EspClient_SetPortConfig(const EspPortCfgEntry_t *cfg)
{
    uint8_t txBuf[ESP_CLIENT_PORT_CFG_LEN];
    uint16_t gotLen = 0U;

    if (cfg == NULL)
    {
        return ESP_CLI_ERR_ARG;
    }

    txBuf[0] = cfg->portIdx;
    txBuf[1] = cfg->active;
    txBuf[2] = cfg->driverId;
    txBuf[3] = cfg->transportMode;
    WriteU16Le(&txBuf[4], cfg->nodeId);
    txBuf[6] = cfg->flags;

    return Exchange((uint8_t)ESP_CMD_SET_PORT_CONFIG,
                    txBuf,
                    (uint16_t)sizeof(txBuf),
                    NULL,
                    0U,
                    &gotLen);
}

EspClientResult_t EspClient_AcqSet(bool run, uint8_t *outState)
{
    uint8_t txBuf[1];
    uint8_t rxBuf[1];
    uint16_t gotLen = 0U;
    EspClientResult_t res;

    txBuf[0] = run ? 1U : 0U;
    rxBuf[0] = 0U;

    res = Exchange((uint8_t)ESP_CMD_ACQ_SET,
                   txBuf,
                   1U,
                   rxBuf,
                   1U,
                   &gotLen);
    if (res != ESP_CLI_OK)
    {
        return res;
    }

    if (outState != NULL)
    {
        *outState = (gotLen >= 1U) ? rxBuf[0] : txBuf[0];
    }

    return ESP_CLI_OK;
}

EspClientResult_t EspClient_CfgSave(void)
{
    uint16_t gotLen = 0U;
    return Exchange((uint8_t)ESP_CMD_CFG_SAVE, NULL, 0U, NULL, 0U, &gotLen);
}

EspClientResult_t EspClient_CfgLoad(void)
{
    uint16_t gotLen = 0U;
    return Exchange((uint8_t)ESP_CMD_CFG_LOAD, NULL, 0U, NULL, 0U, &gotLen);
}

EspClientResult_t EspClient_CfgReset(void)
{
    uint16_t gotLen = 0U;
    return Exchange((uint8_t)ESP_CMD_CFG_RESET, NULL, 0U, NULL, 0U, &gotLen);
}

EspClientResult_t EspClient_ClearAlarms(void)
{
    uint16_t gotLen = 0U;
    return Exchange((uint8_t)ESP_CMD_CLEAR_ALARMS, NULL, 0U, NULL, 0U, &gotLen);
}

EspClientResult_t EspClient_GetRtc(EspRtcDateTime_t *out)
{
    uint8_t rxBuf[ESP_CLIENT_RTC_GET_RX_LEN];
    uint16_t gotLen = 0U;
    EspClientResult_t res;

    if (out == NULL)
    {
        return ESP_CLI_ERR_ARG;
    }

    (void)memset(rxBuf, 0, sizeof(rxBuf));
    res = Exchange((uint8_t)ESP_CMD_GET_RTC,
                   NULL,
                   0U,
                   rxBuf,
                   (uint16_t)sizeof(rxBuf),
                   &gotLen);
    if (res != ESP_CLI_OK)
    {
        return res;
    }

    if (gotLen != ESP_CLIENT_RTC_GET_RX_LEN)
    {
        s_stats.proto_err++;
        return ESP_CLI_ERR_LEN;
    }

    (void)memset(out, 0, sizeof(*out));
    out->year    = ReadU16Le(&rxBuf[0]);
    out->month   = rxBuf[2];
    out->day     = rxBuf[3];
    out->hours   = rxBuf[4];
    out->minutes = rxBuf[5];
    out->seconds = rxBuf[6];
    out->valid   = rxBuf[7];

    return ESP_CLI_OK;
}

EspClientResult_t EspClient_SetRtc(const EspRtcDateTime_t *dt, uint8_t *outValid)
{
    uint8_t txBuf[ESP_CLIENT_RTC_SET_TX_LEN];
    uint8_t rxBuf[ESP_CLIENT_RTC_SET_RX_LEN];
    uint16_t gotLen = 0U;
    EspClientResult_t res;

    if (dt == NULL)
    {
        return ESP_CLI_ERR_ARG;
    }

    WriteU16Le(&txBuf[0], dt->year);
    txBuf[2] = dt->month;
    txBuf[3] = dt->day;
    txBuf[4] = dt->hours;
    txBuf[5] = dt->minutes;
    txBuf[6] = dt->seconds;
    txBuf[7] = dt->dayOfWeek;
    rxBuf[0] = 0U;

    res = Exchange((uint8_t)ESP_CMD_SET_RTC,
                   txBuf,
                   (uint16_t)sizeof(txBuf),
                   rxBuf,
                   (uint16_t)sizeof(rxBuf),
                   &gotLen);
    if (res != ESP_CLI_OK)
    {
        return res;
    }

    if (gotLen != ESP_CLIENT_RTC_SET_RX_LEN)
    {
        s_stats.proto_err++;
        return ESP_CLI_ERR_LEN;
    }

    if (outValid != NULL)
    {
        *outValid = rxBuf[0];
    }

    return ESP_CLI_OK;
}

EspClientResult_t EspClient_SetWirelessConfig(const EspWirelessSetReq_t *req,
                                              uint32_t *outDesiredSeq)
{
    uint8_t txBuf[ESP_CLIENT_WIRELESS_SET_TX_LEN];
    uint8_t rxBuf[ESP_CLIENT_WIRELESS_SET_RX_LEN];
    uint16_t gotLen = 0U;
    EspClientResult_t res;

    if (req == NULL)
    {
        return ESP_CLI_ERR_ARG;
    }

    if ((req->ssidLen > 32U) || (req->passLen > 64U) || (req->bleNameLen > 20U) ||
        (req->saveFlag > 1U))
    {
        return ESP_CLI_ERR_ARG;
    }

    (void)memset(txBuf, 0, sizeof(txBuf));
    txBuf[0] = req->flags;
    txBuf[1] = req->wifiMode;
    txBuf[2] = req->ssidLen;
    txBuf[3] = req->passLen;
    txBuf[4] = req->bleNameLen;
    if (req->ssidLen > 0U)
    {
        (void)memcpy(&txBuf[5], req->ssid, req->ssidLen);
    }
    if (req->passLen > 0U)
    {
        (void)memcpy(&txBuf[37], req->pass, req->passLen);
    }
    if (req->bleNameLen > 0U)
    {
        (void)memcpy(&txBuf[101], req->bleName, req->bleNameLen);
    }
    txBuf[121] = req->saveFlag;

    (void)memset(rxBuf, 0, sizeof(rxBuf));
    res = Exchange((uint8_t)ESP_CMD_SET_WIRELESS_CONFIG,
                   txBuf,
                   (uint16_t)sizeof(txBuf),
                   rxBuf,
                   (uint16_t)sizeof(rxBuf),
                   &gotLen);
    if (res != ESP_CLI_OK)
    {
        return res;
    }

    if (gotLen != ESP_CLIENT_WIRELESS_SET_RX_LEN)
    {
        s_stats.proto_err++;
        return ESP_CLI_ERR_LEN;
    }

    if (outDesiredSeq != NULL)
    {
        *outDesiredSeq = ReadU32Le(rxBuf);
    }

    return ESP_CLI_OK;
}

EspClientResult_t EspClient_PortCustomCmd(uint8_t portIdx,
                                          const uint8_t *cmd,
                                          uint16_t cmdLen,
                                          uint16_t timeoutMs)
{
    uint8_t txBuf[3U + ESP_CLIENT_CUSTOM_CMD_MAX];

    if ((cmd == NULL) || (cmdLen == 0U) || (cmdLen > ESP_CLIENT_CUSTOM_CMD_MAX))
    {
        return ESP_CLI_ERR_ARG;
    }

    txBuf[0] = portIdx;
    WriteU16Le(&txBuf[1], timeoutMs);
    (void)memcpy(&txBuf[3], cmd, cmdLen);

    return Exchange((uint8_t)ESP_CMD_PORT_CUSTOM_CMD,
                    txBuf,
                    (uint16_t)(3U + cmdLen),
                    NULL,
                    0U,
                    NULL);
}

EspClientResult_t EspClient_GetLastCustomRsp(uint8_t portIdx,
                                             uint8_t *outStatus,
                                             uint8_t *outBuf,
                                             uint16_t outCap,
                                             uint16_t *outLen)
{
    uint8_t txBuf[1];
    uint8_t rxBuf[3U + ESP_CLIENT_CUSTOM_RSP_MAX];
    uint16_t gotLen = 0U;
    uint16_t rspLen;
    uint16_t copyLen;
    EspClientResult_t res;

    if ((outStatus == NULL) || (outLen == NULL) || ((outCap > 0U) && (outBuf == NULL)))
    {
        return ESP_CLI_ERR_ARG;
    }

    *outStatus = ESP_CUSTOM_ST_NONE;
    *outLen = 0U;

    txBuf[0] = portIdx;
    (void)memset(rxBuf, 0, sizeof(rxBuf));

    res = Exchange((uint8_t)ESP_CMD_GET_LAST_CUSTOM_RSP,
                   txBuf,
                   1U,
                   rxBuf,
                   (uint16_t)sizeof(rxBuf),
                   &gotLen);
    if (res != ESP_CLI_OK)
    {
        return res;
    }

    if (gotLen < 3U)
    {
        s_stats.proto_err++;
        return ESP_CLI_ERR_LEN;
    }

    *outStatus = rxBuf[0];
    rspLen = ReadU16Le(&rxBuf[1]);
    if ((uint32_t)rspLen + 3U > (uint32_t)gotLen)
    {
        s_stats.proto_err++;
        return ESP_CLI_ERR_LEN;
    }

    copyLen = (rspLen > outCap) ? outCap : rspLen;
    if ((copyLen > 0U) && (outBuf != NULL))
    {
        (void)memcpy(outBuf, &rxBuf[3], copyLen);
    }

    *outLen = copyLen;
    return ESP_CLI_OK;
}

EspClientResult_t EspClient_GetPortComm(uint8_t portIdx, EspPortComm_t *out)
{
    uint8_t txBuf[1];
    uint8_t rxBuf[ESP_CLIENT_PORT_COMM_LEN];
    uint16_t gotLen = 0U;
    EspClientResult_t res;

    if (out == NULL)
    {
        return ESP_CLI_ERR_ARG;
    }

    txBuf[0] = portIdx;
    (void)memset(rxBuf, 0, sizeof(rxBuf));

    res = Exchange((uint8_t)ESP_CMD_GET_PORT_COMM,
                   txBuf,
                   1U,
                   rxBuf,
                   (uint16_t)sizeof(rxBuf),
                   &gotLen);
    if (res != ESP_CLI_OK)
    {
        return res;
    }

    if (gotLen != ESP_CLIENT_PORT_COMM_LEN)
    {
        s_stats.proto_err++;
        return ESP_CLI_ERR_LEN;
    }

    out->portIdx       = rxBuf[0];
    out->transportMode = rxBuf[1];
    out->baud          = ReadU32Le(&rxBuf[2]);
    out->dataBits      = rxBuf[6];
    out->parity        = rxBuf[7];
    out->stopBits      = rxBuf[8];
    out->nodeId        = ReadU16Le(&rxBuf[9]);
    out->ethMode       = rxBuf[11];
    out->remotePort    = ReadU16Le(&rxBuf[12]);
    out->localPort     = ReadU16Le(&rxBuf[14]);
    (void)memcpy(out->ip, &rxBuf[16], 4U);
    return ESP_CLI_OK;
}

EspClientResult_t EspClient_SetPortComm(const EspPortComm_t *cfg)
{
    uint8_t txBuf[ESP_CLIENT_PORT_COMM_LEN];

    if (cfg == NULL)
    {
        return ESP_CLI_ERR_ARG;
    }

    txBuf[0] = cfg->portIdx;
    txBuf[1] = cfg->transportMode;
    WriteU32Le(&txBuf[2], cfg->baud);
    txBuf[6] = cfg->dataBits;
    txBuf[7] = cfg->parity;
    txBuf[8] = cfg->stopBits;
    WriteU16Le(&txBuf[9], cfg->nodeId);
    txBuf[11] = cfg->ethMode;
    WriteU16Le(&txBuf[12], cfg->remotePort);
    WriteU16Le(&txBuf[14], cfg->localPort);
    (void)memcpy(&txBuf[16], cfg->ip, 4U);

    return Exchange((uint8_t)ESP_CMD_SET_PORT_COMM,
                    txBuf,
                    (uint16_t)sizeof(txBuf),
                    NULL,
                    0U,
                    NULL);
}
