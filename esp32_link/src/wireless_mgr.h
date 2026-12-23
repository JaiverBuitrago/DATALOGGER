#ifndef WIRELESS_MGR_H
#define WIRELESS_MGR_H

#include <stdint.h>
#include "esp_client.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Initialize wireless manager static state (WiFi/BLE start OFF until synced).
 */
void WirelessMgr_Init(void);

/**
 * @brief Apply desired wireless configuration received from STM32 over ESP_CMD_WIRELESS_SYNC.
 *        Only reconfigures interfaces when cfg->desiredCfgSeq differs from appliedCfgSeq.
 */
void WirelessMgr_ApplyConfig(const EspWirelessCfgRsp_t *cfg);

/**
 * @brief Fill runtime status snapshot for ESP_CMD_WIRELESS_SYNC TX.
 */
void WirelessMgr_GetStatus(EspWirelessSyncReq_t *out);

/**
 * @brief Snapshot connected WiFi stations (AP mode) or current AP link (STA mode).
 * @return Number of entries written (0..maxCount).
 */
uint8_t WirelessMgr_GetWifiDevices(EspWirelessDev_t *outBuf, uint8_t maxCount);

/**
 * @brief Snapshot connected BLE peers tracked by static BLEServerCallbacks table.
 * @return Number of entries written (0..maxCount).
 */
uint8_t WirelessMgr_GetBleDevices(EspWirelessDev_t *outBuf, uint8_t maxCount);

/**
 * @brief Periodic non-blocking housekeeping (e.g., BLE advertising restart).
 */
void WirelessMgr_Tick(void);

#ifdef __cplusplus
}
#endif

#endif /* WIRELESS_MGR_H */
