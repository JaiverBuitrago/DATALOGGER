#include "EspProtocol.h"

#include <string.h>

static void WriteU16Le(uint8_t *dst, uint16_t value)
{
    dst[0] = (uint8_t)(value & 0xFFU);
    dst[1] = (uint8_t)((value >> 8U) & 0xFFU);
}

static uint16_t ReadU16Le(const uint8_t *src)
{
    return (uint16_t)((uint16_t)src[0] | ((uint16_t)src[1] << 8U));
}

uint16_t EspProto_CalcCrc16(const uint8_t *data, size_t len)
{
    uint16_t crc = ESP_CRC16_INIT;

    if ((data == NULL) || (len == 0U))
    {
        return crc;
    }

    for (size_t i = 0U; i < len; i++)
    {
        crc ^= (uint16_t)((uint16_t)data[i] << 8U);
        for (uint8_t bit = 0U; bit < 8U; bit++)
        {
            if ((crc & 0x8000U) != 0U)
            {
                crc = (uint16_t)((uint16_t)(crc << 1U) ^ ESP_CRC16_POLY);
            }
            else
            {
                crc = (uint16_t)(crc << 1U);
            }
        }
    }

    return crc;
}

EspStatus_t EspProto_EncodeFrame(uint8_t *outBuf,
                                 size_t outSize,
                                 const EspFrameHdr_t *hdr,
                                 const uint8_t *payload)
{
    uint16_t crc;

    if ((outBuf == NULL) || (hdr == NULL))
    {
        return ESP_ST_ERR_ARG;
    }

    if (outSize < ESP_FRAME_SIZE)
    {
        return ESP_ST_ERR_LEN;
    }

    if (hdr->payloadLen > ESP_MAX_PAYLOAD)
    {
        return ESP_ST_ERR_LEN;
    }

    if ((hdr->payloadLen > 0U) && (payload == NULL))
    {
        return ESP_ST_ERR_ARG;
    }

    /* Zero entire frame so bytes [10 + payloadLen .. ESP_CRC_COVERED_LEN - 1] are deterministically 0x00. */
    (void)memset(outBuf, 0, ESP_FRAME_SIZE);

    outBuf[ESP_OFF_MAGIC_0] = ESP_PROTO_MAGIC_0;
    outBuf[ESP_OFF_MAGIC_1] = ESP_PROTO_MAGIC_1;
    outBuf[ESP_OFF_VERSION] = ESP_PROTO_VERSION;
    outBuf[ESP_OFF_TYPE]    = hdr->type;
    outBuf[ESP_OFF_CMD_ID]  = hdr->cmdId;
    outBuf[ESP_OFF_SEQ]     = hdr->seq;
    outBuf[ESP_OFF_STATUS]  = hdr->status;
    outBuf[ESP_OFF_FLAGS]   = hdr->flags;
    WriteU16Le(&outBuf[ESP_OFF_PAYLOAD_LEN], hdr->payloadLen);

    if (hdr->payloadLen > 0U)
    {
        (void)memcpy(&outBuf[ESP_OFF_PAYLOAD], payload, hdr->payloadLen);
    }

    crc = EspProto_CalcCrc16(outBuf, ESP_CRC_COVERED_LEN);
    WriteU16Le(&outBuf[ESP_OFF_CRC], crc);

    return ESP_ST_OK;
}

EspStatus_t EspProto_DecodeFrame(const uint8_t *inBuf,
                                 size_t inSize,
                                 EspFrameHdr_t *outHdr,
                                 uint8_t *outPayload,
                                 size_t outPayloadCap)
{
    uint16_t rxCrc;
    uint16_t calcCrc;
    uint16_t payloadLen;

    if ((inBuf == NULL) || (outHdr == NULL))
    {
        return ESP_ST_ERR_ARG;
    }

    if ((outPayload == NULL) && (outPayloadCap > 0U))
    {
        return ESP_ST_ERR_ARG;
    }

    if (inSize < ESP_FRAME_SIZE)
    {
        return ESP_ST_ERR_LEN;
    }

    if ((inBuf[ESP_OFF_MAGIC_0] != ESP_PROTO_MAGIC_0) ||
        (inBuf[ESP_OFF_MAGIC_1] != ESP_PROTO_MAGIC_1))
    {
        return ESP_ST_ERR_MAGIC;
    }

    if (inBuf[ESP_OFF_VERSION] != ESP_PROTO_VERSION)
    {
        return ESP_ST_ERR_VERSION;
    }

    rxCrc   = ReadU16Le(&inBuf[ESP_OFF_CRC]);
    calcCrc = EspProto_CalcCrc16(inBuf, ESP_CRC_COVERED_LEN);
    if (rxCrc != calcCrc)
    {
        return ESP_ST_ERR_CRC;
    }

    payloadLen = ReadU16Le(&inBuf[ESP_OFF_PAYLOAD_LEN]);
    if (payloadLen > ESP_MAX_PAYLOAD)
    {
        return ESP_ST_ERR_LEN;
    }

    if ((payloadLen > 0U) && (outPayload != NULL))
    {
        if (outPayloadCap < payloadLen)
        {
            return ESP_ST_ERR_LEN;
        }
        (void)memcpy(outPayload, &inBuf[ESP_OFF_PAYLOAD], payloadLen);
    }

    outHdr->type       = inBuf[ESP_OFF_TYPE];
    outHdr->cmdId      = inBuf[ESP_OFF_CMD_ID];
    outHdr->seq        = inBuf[ESP_OFF_SEQ];
    outHdr->status     = inBuf[ESP_OFF_STATUS];
    outHdr->flags      = inBuf[ESP_OFF_FLAGS];
    outHdr->payloadLen = payloadLen;

    return ESP_ST_OK;
}
