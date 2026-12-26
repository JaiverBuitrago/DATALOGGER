#ifndef ESP_PINS_H
#define ESP_PINS_H

#include "EspProtocol.h"

#ifdef __cplusplus
extern "C" {
#endif

/* SPI2_HOST (FSPI) and handshake pin assignments for ESP32-S3-DevKitC-1 */
#define ESP_PIN_MCU_RDY             (9)
#define ESP_PIN_CS                  (10)
#define ESP_PIN_MOSI                (11)
#define ESP_PIN_SCK                 (12)
#define ESP_PIN_MISO                (13)
#define ESP_PIN_REQ                 (14)

/* Fixed DMA-friendly SPI frame size (matches STM32 Core/Inc/EspProtocol.h) */
#define ESP_LINK_FRAME_SIZE         ESP_FRAME_SIZE

/* Default SPI clock: 8 MHz (override via -DESP_LINK_SPI_HZ=4000000 if needed) */
#ifndef ESP_LINK_SPI_HZ
#define ESP_LINK_SPI_HZ             (8000000)
#endif

/* Handshake timeouts and timing guards */
#define ESP_LINK_TIMEOUT_CMD_RDY_MS (250U)
#define ESP_LINK_TIMEOUT_MCU_BUSY_MS (50U)
#define ESP_LINK_TIMEOUT_RSP_RDY_MS (1000U) /* Allow STM32 Flash Bank 2 erase/write on CFG_SAVE */
#define ESP_LINK_RECOVERY_WAIT_MS   (300U)  /* > STM32 ESP_LINK_TIMEOUT_MS (250 ms) */
#define ESP_LINK_REQ_GUARD_US       (200U)  /* Minimum LOW time between transactions */

#ifdef __cplusplus
}
#endif

#endif /* ESP_PINS_H */
