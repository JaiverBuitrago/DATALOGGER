#include "esp_client.h"
#include "spi_link.h"

#include <string.h>

static uint8_t          s_nextSeq = 1U;
static EspClientStats_t s_stats;
static EspStatus_t      s_lastMcuStatus = ESP_ST_OK;

static uint8_t s_txFrame[ESP_FRAME_SIZE];
static uint8_t s_rxFrame[ESP_FRAME_SIZE];
static uint8_t s_rxPayload[ESP_MAX_PAYLOAD];

static uint16_t ReadU16Le(const uint8_t *src)
{
    return (uint16_t)((uint16_t)src[0] | ((uint16_t)src[1] << 8U));
}

static uint32_t ReadU32Le(const uint8_t *src)
{
    return ((uint32_t)src[0]) |
           ((uint32_t)src[1] << 8U) |
           ((uint32_t)src[2] << 16U) |
           ((uint32_t)src[3] << 24U);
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
    uint8_t buf[ESP_MAX_PAYLOAD];
    uint16_t gotLen = 0U;
    uint16_t pos = 6U;
    uint8_t packed;
    EspClientResult_t res;

    if (out == NULL)
    {
        return ESP_CLI_ERR_ARG;
    }

    (void)memset(out, 0, sizeof(*out));
    res = Exchange((uint8_t)ESP_CMD_GET_ALARMS, NULL, 0U, buf, sizeof(buf), &gotLen);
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
    uint8_t buf[ESP_MAX_PAYLOAD];
    uint16_t gotLen = 0U;
    uint16_t pos = 1U;
    uint8_t packed;
    EspClientResult_t res;

    if (out == NULL)
    {
        return ESP_CLI_ERR_ARG;
    }

    (void)memset(out, 0, sizeof(*out));
    res = Exchange((uint8_t)ESP_CMD_LIST_DRIVERS, NULL, 0U, buf, sizeof(buf), &gotLen);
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
    uint8_t buf[ESP_MAX_PAYLOAD];
    uint16_t gotLen = 0U;
    uint16_t pos = 1U;
    uint8_t totalPorts;
    EspClientResult_t res;

    if (out == NULL)
    {
        return ESP_CLI_ERR_ARG;
    }

    (void)memset(out, 0, sizeof(*out));
    res = Exchange((uint8_t)ESP_CMD_GET_CONFIG, NULL, 0U, buf, sizeof(buf), &gotLen);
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
