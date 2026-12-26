#ifndef ESP_PROTOCOL_H
#define ESP_PROTOCOL_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Fixed DMA-friendly binary SPI frame layout (1024 bytes total):
 *   Offset  Len  Field
 *   0       2    magic[2]    = { 0xA5, 0x5A }
 *   2       1    version     = 0x01
 *   3       1    type        (EspFrameType_t)
 *   4       1    cmdId       (EspCmdId_t)
 *   5       1    seq         (sequence number, echoed in RSP)
 *   6       1    status      (EspStatus_t)
 *   7       1    flags       (bitfield, reserved = 0x00)
 *   8       2    payloadLen  (uint16_t little-endian, 0..1012)
 *   10      1012 payload     (bytes 10..1021, zero-padded after payloadLen)
 *   1022    2    crc16       (CRC-16/CCITT-FALSE little-endian)
 *
 * CRC-16/CCITT-FALSE specification:
 *   Polynomial : 0x1021 (non-reflected)
 *   Init value : 0xFFFF
 *   XorOut     : 0x0000
 *   Covered    : bytes 0..1021 (ESP_FRAME_SIZE - ESP_CRC_SIZE = 1022 bytes,
 *                i.e. header + zero-padded payload area)
 */

#define ESP_FRAME_SIZE        (1024U)
#define ESP_HEADER_SIZE       (10U)
#define ESP_CRC_SIZE          (2U)
#define ESP_MAX_PAYLOAD       (ESP_FRAME_SIZE - ESP_HEADER_SIZE - ESP_CRC_SIZE) /* 1012U */
#define ESP_CRC_COVERED_LEN   (ESP_FRAME_SIZE - ESP_CRC_SIZE)                   /* 1022U */

#define ESP_PROTO_MAGIC_0     (0xA5U)
#define ESP_PROTO_MAGIC_1     (0x5AU)
#define ESP_PROTO_VERSION     (0x01U)

#define ESP_CRC16_POLY        (0x1021U)
#define ESP_CRC16_INIT        (0xFFFFU)

/* Byte offsets within the fixed 1024-byte wire frame. */
#define ESP_OFF_MAGIC_0       (0U)
#define ESP_OFF_MAGIC_1       (1U)
#define ESP_OFF_VERSION       (2U)
#define ESP_OFF_TYPE          (3U)
#define ESP_OFF_CMD_ID        (4U)
#define ESP_OFF_SEQ           (5U)
#define ESP_OFF_STATUS        (6U)
#define ESP_OFF_FLAGS         (7U)
#define ESP_OFF_PAYLOAD_LEN   (8U)
#define ESP_OFF_PAYLOAD       (10U)
#define ESP_OFF_CRC           (ESP_FRAME_SIZE - ESP_CRC_SIZE)

typedef enum
{
    ESP_FRAME_NOP = 0x00U,
    ESP_FRAME_CMD = 0x01U,
    ESP_FRAME_RSP = 0x02U,
    ESP_FRAME_EVT = 0x03U
} EspFrameType_t;

typedef enum
{
    ESP_CMD_PING                = 0x01U,
    ESP_CMD_GET_STATUS          = 0x02U,
    ESP_CMD_GET_ALARMS          = 0x03U,
    ESP_CMD_GET_CONFIG          = 0x04U,
    ESP_CMD_SET_PORT_CONFIG     = 0x05U,
    ESP_CMD_CFG_SAVE            = 0x06U,
    ESP_CMD_CFG_LOAD            = 0x07U,
    ESP_CMD_CFG_RESET           = 0x08U,
    ESP_CMD_ACQ_SET             = 0x09U,
    ESP_CMD_LIST_DRIVERS        = 0x0AU,
    ESP_CMD_PORT_CUSTOM_CMD     = 0x10U,
    ESP_CMD_GET_LAST_CUSTOM_RSP = 0x11U,
    ESP_CMD_CLEAR_ALARMS        = 0x12U,
    ESP_CMD_WIRELESS_SYNC       = 0x20U,
    ESP_CMD_WIRELESS_DEVICES    = 0x21U,
    ESP_CMD_GET_RTC             = 0x22U,
    ESP_CMD_SET_RTC             = 0x23U,
    ESP_CMD_SET_WIRELESS_CONFIG = 0x24U,
    ESP_CMD_GET_PORT_COMM       = 0x25U,
    ESP_CMD_SET_PORT_COMM       = 0x26U
} EspCmdId_t;

typedef enum
{
    ESP_ST_OK              = 0x00U,
    ESP_ST_ERR_CRC         = 0x01U,
    ESP_ST_ERR_MAGIC       = 0x02U,
    ESP_ST_ERR_VERSION     = 0x03U,
    ESP_ST_ERR_ARG         = 0x04U,
    ESP_ST_ERR_LEN         = 0x05U,
    ESP_ST_ERR_BUSY        = 0x06U,
    ESP_ST_ERR_UNSUPPORTED = 0x07U,
    ESP_ST_ERR_INTERNAL    = 0x08U,
    ESP_ST_ERR_NOT_FOUND   = 0x09U
} EspStatus_t;

typedef struct
{
    uint8_t  type;
    uint8_t  cmdId;
    uint8_t  seq;
    uint8_t  status;
    uint8_t  flags;
    uint16_t payloadLen;
} EspFrameHdr_t;

/**
 * @brief Compute CRC-16/CCITT-FALSE (poly 0x1021, init 0xFFFF, xorOut 0x0000).
 */
uint16_t EspProto_CalcCrc16(const uint8_t *data, size_t len);

/**
 * @brief Encode a fixed 1024-byte SPI frame with zero-padded payload and LE CRC-16 trailer.
 */
EspStatus_t EspProto_EncodeFrame(uint8_t *outBuf,
                                 size_t outSize,
                                 const EspFrameHdr_t *hdr,
                                 const uint8_t *payload);

/**
 * @brief Validate and decode a fixed 1024-byte SPI frame.
 *        If outPayload is NULL and outPayloadCap is 0, only the header is decoded.
 */
EspStatus_t EspProto_DecodeFrame(const uint8_t *inBuf,
                                 size_t inSize,
                                 EspFrameHdr_t *outHdr,
                                 uint8_t *outPayload,
                                 size_t outPayloadCap);

#ifdef __cplusplus
}
#endif

#endif /* ESP_PROTOCOL_H */
