#ifndef ESP_LINK_H
#define ESP_LINK_H

#include <stdint.h>
#include "EspProtocol.h"

#ifdef __cplusplus
extern "C" {
#endif

#define ESP_LINK_TIMEOUT_MS (250U)

typedef enum
{
    ESP_LINK_UNINIT = 0,
    ESP_LINK_ARMED_IDLE,
    ESP_LINK_TXRX_ACTIVE,
    ESP_LINK_RX_DONE,
    ESP_LINK_DISPATCHING,
    ESP_LINK_ARMED_RSP,
    ESP_LINK_ERROR_RECOVER
} EspLinkState_t;

typedef struct
{
    uint32_t rxFrames;
    uint32_t txFrames;
    uint32_t crcErrors;
    uint32_t protoErrors;
    uint32_t spiErrors;
    uint32_t timeouts;
    uint32_t reqIrqCount;
    uint8_t  lastStatus;
    uint8_t  state;
} EspLinkStats_t;

/**
 * @brief Initialize SPI4 slave, GPDMA2 Ch0/Ch1, GPIOE (PE10..PE15), and NVIC.
 */
void EspLink_Init(void);

/**
 * @brief Cooperative bare-metal tick handler (non-blocking).
 */
void EspLink_Process(void);

/**
 * @brief Abort any active SPI4 transfer, deassert MCU_RDY, and re-arm IDLE.
 */
void EspLink_Reset(void);

/**
 * @brief Called from HAL_SPI_TxRxCpltCallback() when hspi == &hspi4.
 */
void EspLink_OnSpiTxRxCplt(void);

/**
 * @brief Called from HAL_SPI_ErrorCallback() when hspi == &hspi4.
 */
void EspLink_OnSpiError(void);

/**
 * @brief Called from HAL_GPIO_EXTI_Rising_Callback() when GPIO_Pin == ESP_REQ_Pin.
 */
void EspLink_OnReqExti(void);

/**
 * @brief Return read-only pointer to link diagnostics counters.
 */
const EspLinkStats_t *EspLink_GetStats(void);

/**
 * @brief Return human-readable string for the current state machine state.
 */
const char *EspLink_GetStateName(void);

/**
 * @brief Weak dispatch hook overridden by EspLinkDispatch (US-04).
 *        Default implementation handles ESP_CMD_PING and returns
 *        ESP_ST_ERR_UNSUPPORTED for all other commands.
 */
void EspLink_DispatchHook(const EspFrameHdr_t *reqHdr,
                          const uint8_t *reqPayload,
                          EspFrameHdr_t *rspHdr,
                          uint8_t *rspPayload,
                          uint16_t rspCap);

#ifdef __cplusplus
}
#endif

#endif /* ESP_LINK_H */
