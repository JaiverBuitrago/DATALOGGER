#ifndef ESP_CLIENT_H
#define ESP_CLIENT_H

#include <stdint.h>
#include <stdbool.h>
#include "EspProtocol.h"

#ifdef __cplusplus
extern "C" {
#endif

/* GET_STATUS sdFlags bit definitions (Core/Src/EspLinkDispatch.c:77-100). */
#define ESP_SD_FLAG_READY           (1U << 0)
#define ESP_SD_FLAG_SAFE_TO_REMOVE  (1U << 1)
#define ESP_SD_FLAG_STORAGE_ALARM   (1U << 2)
#define ESP_SD_FLAG_QUEUE_EMPTY     (1U << 3)
#define ESP_SD_FLAG_QUEUE_FULL      (1U << 4)
#define ESP_SD_FLAG_QUEUE_HIGH      (1U << 5)

/* GET_CONFIG per-port flags bit definitions (Core/Src/EspLinkDispatch.c:187-194). */
#define ESP_CFG_FLAG_CUSTOM_NODE_ID (1U << 0)
#define ESP_CFG_FLAG_ETH_ENDPOINT   (1U << 1)

/* Static array bounds (zero dynamic allocation). */
#define ESP_CLIENT_MAX_ALARMS       (12U)
#define ESP_CLIENT_ALARM_LABEL_MAX  (32U)
#define ESP_CLIENT_MAX_DRIVERS      (24U)
#define ESP_CLIENT_DRV_NAME_MAX     (24U)
#define ESP_CLIENT_MAX_PORTS        (16U)

#define ESP_CLIENT_STATUS_LEN       (25U)
#define ESP_CLIENT_PORT_CFG_LEN     (7U)

typedef enum
{
    ESP_CLI_OK = 0,
    ESP_CLI_ERR_ARG,
    ESP_CLI_ERR_SPI,
    ESP_CLI_ERR_CRC,
    ESP_CLI_ERR_PROTO,
    ESP_CLI_ERR_SEQ,
    ESP_CLI_ERR_TYPE,
    ESP_CLI_ERR_STATUS,
    ESP_CLI_ERR_LEN
} EspClientResult_t;

typedef struct
{
    uint32_t tx;
    uint32_t rx_ok;
    uint32_t crc_err;
    uint32_t seq_err;
    uint32_t type_err;
    uint32_t proto_err;
    uint32_t spi_err;
    uint32_t status_err;
} EspClientStats_t;

/* 25-byte LE GET_STATUS payload (Core/Src/EspLinkDispatch.c:106-118). */
typedef struct
{
    uint8_t  acqActive;
    uint8_t  sdFlags;
    uint8_t  activePorts;
    uint8_t  activeAlarms;
    uint32_t uptimeMs;
    uint32_t generalMask;
    uint32_t rxFrames;
    uint32_t txFrames;
    uint32_t errSum;
    uint8_t  linkState;
} EspStatusPayload_t;

typedef struct
{
    uint8_t isGeneral;
    uint8_t port;
    uint8_t labelLen;
    char    label[ESP_CLIENT_ALARM_LABEL_MAX];
} EspAlarmEntry_t;

typedef struct
{
    uint32_t        generalMask;
    uint8_t         activeCount;
    uint8_t         packedCount;
    EspAlarmEntry_t items[ESP_CLIENT_MAX_ALARMS];
} EspAlarmsPayload_t;

typedef struct
{
    uint8_t id;
    uint8_t nameLen;
    char    shortName[ESP_CLIENT_DRV_NAME_MAX];
} EspDriverEntry_t;

typedef struct
{
    uint8_t          packedCount;
    EspDriverEntry_t items[ESP_CLIENT_MAX_DRIVERS];
} EspDriversPayload_t;

typedef struct
{
    uint8_t  portIdx;
    uint8_t  active;
    uint8_t  driverId;
    uint8_t  transportMode;
    uint16_t nodeId;
    uint8_t  flags;
} EspPortCfgEntry_t;

typedef struct
{
    uint8_t           totalPorts;
    EspPortCfgEntry_t ports[ESP_CLIENT_MAX_PORTS];
} EspConfigPayload_t;

/**
 * @brief Reset client sequence counter, last MCU status, and statistics.
 */
void EspClient_Init(void);

/**
 * @brief Zero all client statistics counters.
 */
void EspClient_ResetStats(void);

/**
 * @brief Copy accumulated client statistics into @p out.
 */
void EspClient_GetStats(EspClientStats_t *out);

/**
 * @brief Return the MCU EspStatus_t received in the most recent decoded response.
 */
EspStatus_t EspClient_GetLastMcuStatus(void);

/**
 * @brief Send ESP_CMD_PING and verify echoed payload bytes.
 */
EspClientResult_t EspClient_Ping(const uint8_t *txPayload,
                                 uint16_t txLen,
                                 uint8_t *rxPayload,
                                 uint16_t rxCap,
                                 uint16_t *rxLen);

/**
 * @brief Send ESP_CMD_GET_STATUS and parse the 25-byte LE payload.
 */
EspClientResult_t EspClient_GetStatus(EspStatusPayload_t *out);

/**
 * @brief Send ESP_CMD_GET_ALARMS and parse header + packed alarm records.
 */
EspClientResult_t EspClient_GetAlarms(EspAlarmsPayload_t *out);

/**
 * @brief Send ESP_CMD_LIST_DRIVERS and parse packed driver entries.
 */
EspClientResult_t EspClient_ListDrivers(EspDriversPayload_t *out);

/* Wireless sync & device reporting bounds/flags (ESP_CMD_WIRELESS_*). */
#define ESP_CLIENT_WIRELESS_MAX_DEVS    (8U)
#define ESP_CLIENT_WIRELESS_DEV_PER_PKT (6U)
#define ESP_CLIENT_WIRELESS_SYNC_TX_LEN (20U)
#define ESP_CLIENT_WIRELESS_SYNC_RX_LEN (126U)
#define ESP_CLIENT_WIRELESS_DEV_HDR_LEN (4U)
#define ESP_CLIENT_WIRELESS_DEV_ENT_LEN (40U)

#define ESP_CLIENT_WL_FLAG_WIFI_UP      (1U << 0)
#define ESP_CLIENT_WL_FLAG_BLE_UP       (1U << 1)
#define ESP_CLIENT_WL_FLAG_STA_CONN     (1U << 2)

#define ESP_CLIENT_WL_CFG_WIFI_EN       (1U << 0)
#define ESP_CLIENT_WL_CFG_BLE_EN        (1U << 1)

#define ESP_CLIENT_WL_KIND_WIFI         (0U)
#define ESP_CLIENT_WL_KIND_BLE          (1U)

typedef struct
{
    uint8_t  flags;
    uint8_t  wifiClients;
    uint8_t  bleClients;
    uint8_t  lastErr;
    uint32_t appliedCfgSeq;
    uint8_t  ownIp[4];
    uint8_t  ownMac[6];
} EspWirelessSyncReq_t;

typedef struct
{
    uint32_t desiredCfgSeq;
    uint8_t  flags;
    uint8_t  wifiMode;
    uint8_t  ssidLen;
    uint8_t  passLen;
    uint8_t  bleNameLen;
    char     ssid[33];
    char     pass[65];
    char     bleName[21];
} EspWirelessCfgRsp_t;

typedef struct
{
    uint8_t mac[6];
    uint8_t ip[4];
    int8_t  rssi;
    uint8_t flags;
    char    name[28];
} EspWirelessDev_t;

/**
 * @brief Send ESP_CMD_GET_CONFIG and parse per-port 7-byte LE records.
 */
EspClientResult_t EspClient_GetConfig(EspConfigPayload_t *out);

/**
 * @brief Send ESP_CMD_WIRELESS_SYNC (20 B TX) and parse desired config (126 B RX).
 */
EspClientResult_t EspClient_WirelessSync(const EspWirelessSyncReq_t *req,
                                         EspWirelessCfgRsp_t *outCfg);

/* RTC & Wireless Set payload lengths (ESP_CMD_GET_RTC / SET_RTC / SET_WIRELESS_CONFIG). */
#define ESP_CLIENT_RTC_GET_RX_LEN      (8U)
#define ESP_CLIENT_RTC_SET_TX_LEN      (8U)
#define ESP_CLIENT_RTC_SET_RX_LEN      (1U)
#define ESP_CLIENT_WIRELESS_SET_TX_LEN (122U)
#define ESP_CLIENT_WIRELESS_SET_RX_LEN (4U)

typedef struct
{
    uint16_t year;
    uint8_t  month;
    uint8_t  day;
    uint8_t  hours;
    uint8_t  minutes;
    uint8_t  seconds;
    uint8_t  dayOfWeek;
    uint8_t  valid;
} EspRtcDateTime_t;

typedef struct
{
    uint8_t flags;
    uint8_t wifiMode;
    uint8_t ssidLen;
    uint8_t passLen;
    uint8_t bleNameLen;
    char    ssid[33];
    char    pass[65];
    char    bleName[21];
    uint8_t saveFlag;
} EspWirelessSetReq_t;

/**
 * @brief Send ESP_CMD_WIRELESS_DEVICES chunks (up to 6 entries of 40 B per frame).
 */
EspClientResult_t EspClient_PushWirelessDevices(uint8_t kind,
                                                const EspWirelessDev_t *devs,
                                                uint8_t total);

/**
 * @brief Send ESP_CMD_SET_PORT_CONFIG (7 B TX, 0 B RX).
 */
EspClientResult_t EspClient_SetPortConfig(const EspPortCfgEntry_t *cfg);

/**
 * @brief Send ESP_CMD_ACQ_SET (1 B TX: 0=STOP, 1=RUN; optional 1 B RX state).
 */
EspClientResult_t EspClient_AcqSet(bool run, uint8_t *outState);

/**
 * @brief Send ESP_CMD_CFG_SAVE (0 B TX, 0 B RX).
 */
EspClientResult_t EspClient_CfgSave(void);

/**
 * @brief Send ESP_CMD_CFG_LOAD (0 B TX, 0 B RX).
 */
EspClientResult_t EspClient_CfgLoad(void);

/**
 * @brief Send ESP_CMD_CFG_RESET (0 B TX, 0 B RX).
 */
EspClientResult_t EspClient_CfgReset(void);

/**
 * @brief Send ESP_CMD_CLEAR_ALARMS (0 B TX, 0 B RX).
 */
EspClientResult_t EspClient_ClearAlarms(void);

/**
 * @brief Send ESP_CMD_GET_RTC (0 B TX, 8 B LE RX).
 */
EspClientResult_t EspClient_GetRtc(EspRtcDateTime_t *out);

/**
 * @brief Send ESP_CMD_SET_RTC (8 B LE TX, 1 B RX valid flag).
 */
EspClientResult_t EspClient_SetRtc(const EspRtcDateTime_t *dt, uint8_t *outValid);

/**
 * @brief Send ESP_CMD_SET_WIRELESS_CONFIG (122 B TX, 4 B LE RX desiredCfgSeq).
 */
EspClientResult_t EspClient_SetWirelessConfig(const EspWirelessSetReq_t *req,
                                              uint32_t *outDesiredSeq);

#define ESP_CLIENT_PORT_COMM_LEN     (20U)
#define ESP_CLIENT_CUSTOM_CMD_MAX    (64U)
#define ESP_CLIENT_CUSTOM_RSP_MAX    (128U)

/* Matches Core/Inc/PortManager.h PORT_CUSTOM_ST_* */
#define ESP_CUSTOM_ST_NONE           (0U)
#define ESP_CUSTOM_ST_PENDING        (1U)
#define ESP_CUSTOM_ST_OK             (2U)
#define ESP_CUSTOM_ST_TIMEOUT        (3U)
#define ESP_CUSTOM_ST_ERROR          (4U)

typedef struct
{
    uint8_t  portIdx;
    uint8_t  transportMode;
    uint32_t baud;
    uint8_t  dataBits;   /* 7 or 8 */
    uint8_t  parity;     /* 0='N', 1='E', 2='O' */
    uint8_t  stopBits;   /* 1 or 2 */
    uint16_t nodeId;
    uint8_t  ethMode;    /* 0=TCP, 1=UDP */
    uint16_t remotePort;
    uint16_t localPort;
    uint8_t  ip[4];
} EspPortComm_t;

/**
 * @brief Send ESP_CMD_PORT_CUSTOM_CMD (3 + cmdLen B TX, 0 B RX).
 */
EspClientResult_t EspClient_PortCustomCmd(uint8_t portIdx,
                                          const uint8_t *cmd,
                                          uint16_t cmdLen,
                                          uint16_t timeoutMs);

/**
 * @brief Send ESP_CMD_GET_LAST_CUSTOM_RSP (1 B TX, 3 + rspLen B RX).
 */
EspClientResult_t EspClient_GetLastCustomRsp(uint8_t portIdx,
                                             uint8_t *outStatus,
                                             uint8_t *outBuf,
                                             uint16_t outCap,
                                             uint16_t *outLen);

/**
 * @brief Send ESP_CMD_GET_PORT_COMM (1 B TX, 20 B LE RX).
 */
EspClientResult_t EspClient_GetPortComm(uint8_t portIdx, EspPortComm_t *out);

/**
 * @brief Send ESP_CMD_SET_PORT_COMM (20 B LE TX, 0 B RX).
 */
EspClientResult_t EspClient_SetPortComm(const EspPortComm_t *cfg);

#ifdef __cplusplus
}
#endif

#endif /* ESP_CLIENT_H */
