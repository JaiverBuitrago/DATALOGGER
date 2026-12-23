#ifndef SPI_LINK_H
#define SPI_LINK_H

#include <stdint.h>
#include "esp_err.h"
#include "esp_pins.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct
{
    uint32_t tx_ok;
    uint32_t tx_err;
    uint32_t timeouts_cmd_rdy;
    uint32_t timeouts_rsp_rdy;
    uint32_t spi_errors;
    uint32_t bus_resets;
    uint32_t last_latency_us;
} SpiLinkStats_t;

/**
 * @brief Initialize SPI2_HOST (FSPI) master, handshake GPIOs, latched ISR, and DMA buffers.
 * @return ESP_OK on success, or an ESP-IDF error code.
 */
esp_err_t SpiLink_Init(void);

/**
 * @brief Execute a 2-phase fixed 256-byte transaction (REQ/CMD -> RDY/RSP).
 *
 * Zero dynamic allocation per call. On handshake timeout, ESP_REQ drops LOW
 * and waits ESP_LINK_RECOVERY_WAIT_MS (300 ms) so the STM32 returns to ARMED_IDLE.
 *
 * @param tx_cmd 256-byte command frame to send.
 * @param rx_rsp 256-byte buffer populated with the MCU response frame.
 * @return ESP_OK on success, ESP_ERR_TIMEOUT on handshake timeout, or SPI/arg error.
 */
esp_err_t SpiLink_Transact(const uint8_t tx_cmd[ESP_LINK_FRAME_SIZE],
                           uint8_t rx_rsp[ESP_LINK_FRAME_SIZE]);

/**
 * @brief Drop ESP_REQ, wait recovery window, and reinitialize the SPI2_HOST bus/device.
 * @return ESP_OK on success, or an ESP-IDF error code.
 */
esp_err_t SpiLink_ResetBus(void);

/**
 * @brief Copy accumulated SPI link statistics into @p out.
 */
void SpiLink_GetStats(SpiLinkStats_t *out);

#ifdef __cplusplus
}
#endif

#endif /* SPI_LINK_H */
