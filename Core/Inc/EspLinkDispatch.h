#ifndef ESP_LINK_DISPATCH_H
#define ESP_LINK_DISPATCH_H

#include "EspProtocol.h"
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ESP_WIRELESS_MAX_DEVICES    (8U)
#define ESP_WIRELESS_KIND_WIFI      (0U)
#define ESP_WIRELESS_KIND_BLE       (1U)
#define ESP_WIRELESS_STALE_MS       (3500U)

#define ESP_WIRELESS_FLAG_WIFI_UP   (1U << 0)
#define ESP_WIRELESS_FLAG_BLE_UP    (1U << 1)
#define ESP_WIRELESS_FLAG_STA_CONN  (1U << 2)

typedef struct
{
    uint8_t mac[6];
    uint8_t ip[4];
    int8_t  rssi;
    uint8_t flags;
    char    name[28];
} EspWirelessDevice_t;

typedef struct
{
    bool     online;
    bool     wifiUp;
    bool     bleUp;
    bool     staConnected;
    uint8_t  wifiClients;
    uint8_t  bleClients;
    uint8_t  lastErr;
    uint32_t appliedCfgSeq;
    uint32_t desiredCfgSeq;
    uint32_t lastRxTick;
    uint8_t  ownIp[4];
    uint8_t  ownMac[6];
} EspWirelessRuntime_t;

/**
 * @brief Command dispatcher overriding weak EspLink_DispatchHook().
 *        Zero heap, no float/%f, explicit little-endian serialization.
 */
void EspLink_DispatchHook(const EspFrameHdr_t *reqHdr,
                          const uint8_t *reqPayload,
                          EspFrameHdr_t *rspHdr,
                          uint8_t *rspPayload,
                          uint16_t rspCap);

void EspLinkDispatch_NotifyWirelessCfgChanged(void);
void EspLinkDispatch_GetWirelessRuntime(EspWirelessRuntime_t *out);
uint8_t EspLinkDispatch_GetWirelessDevices(uint8_t kind,
                                           EspWirelessDevice_t *outBuf,
                                           uint8_t maxCount);

#ifdef __cplusplus
}
#endif

#endif /* ESP_LINK_DISPATCH_H */
