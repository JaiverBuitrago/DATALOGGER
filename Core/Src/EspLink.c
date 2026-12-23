#include "EspLink.h"
#include "main.h"

#include <string.h>

/* Peripheral handles (declared extern in Core/Inc/main.h) */
SPI_HandleTypeDef hspi4;
DMA_HandleTypeDef handle_GPDMA2_Channel6;
DMA_HandleTypeDef handle_GPDMA2_Channel7;

/* Static 4-byte aligned DMA buffers (3072 B total, zero heap) */
static uint8_t s_rxFrame[ESP_FRAME_SIZE] __attribute__((aligned(4)));
static uint8_t s_txFrame[ESP_FRAME_SIZE] __attribute__((aligned(4)));
static uint8_t s_pendingTx[ESP_FRAME_SIZE] __attribute__((aligned(4)));

/* Static scratch buffer for decoded payload / response payload */
static uint8_t s_reqPayload[ESP_MAX_PAYLOAD];
static uint8_t s_rspPayload[ESP_MAX_PAYLOAD];

static volatile EspLinkState_t s_state = ESP_LINK_UNINIT;
static volatile uint32_t s_xferStartTick = 0U;
static volatile uint8_t s_rspDoneFlag = 0U;
static volatile uint8_t s_errorPending = 0U;
static volatile uint8_t s_timeoutPending = 0U;
static EspLinkStats_t s_stats;

static inline void EspLink_SetReady(uint8_t high)
{
    HAL_GPIO_WritePin(MCU_RDY_GPIO_Port,
                      MCU_RDY_Pin,
                      (high != 0U) ? GPIO_PIN_SET : GPIO_PIN_RESET);
}

static inline void EspLink_SetState(EspLinkState_t st)
{
    s_state = st;
    s_stats.state = (uint8_t)st;
}

static void EspLink_EnterIdle(void)
{
    EspLink_SetReady(0U);
    s_rspDoneFlag = 0U;
    s_errorPending = 0U;
    s_timeoutPending = 0U;
    EspLink_SetState(ESP_LINK_ARMED_IDLE);
}

static void EspLink_RecoverError(uint8_t isTimeout)
{
    EspLink_SetReady(0U);
    (void)HAL_SPI_Abort(&hspi4);

    if (isTimeout != 0U)
    {
        s_stats.timeouts++;
    }
    else
    {
        s_stats.spiErrors++;
    }

    EspLink_EnterIdle();
}

static HAL_StatusTypeDef EspLink_StartCmdRx(void)
{
    memset(s_txFrame, 0, sizeof(s_txFrame));
    s_xferStartTick = HAL_GetTick();
    EspLink_SetState(ESP_LINK_TXRX_ACTIVE);

    HAL_StatusTypeDef st = HAL_SPI_TransmitReceive_DMA(&hspi4,
                                                       s_txFrame,
                                                       s_rxFrame,
                                                       ESP_FRAME_SIZE);
    if (st != HAL_OK)
    {
        s_errorPending = 1U;
        EspLink_SetState(ESP_LINK_ERROR_RECOVER);
        return st;
    }

    uint32_t primask = __get_PRIMASK();
    __disable_irq();
    if (s_state == ESP_LINK_TXRX_ACTIVE)
    {
        EspLink_SetReady(1U);
    }
    __set_PRIMASK(primask);
    return HAL_OK;
}

static void EspLink_ArmResponseTx(const EspFrameHdr_t *rspHdr,
                                  const uint8_t *rspPayload)
{
    EspStatus_t encSt = EspProto_EncodeFrame(s_pendingTx,
                                             sizeof(s_pendingTx),
                                             rspHdr,
                                             rspPayload);
    if (encSt != ESP_ST_OK)
    {
        EspFrameHdr_t fallbackHdr;
        fallbackHdr.type = ESP_FRAME_RSP;
        fallbackHdr.cmdId = (rspHdr != NULL) ? rspHdr->cmdId : 0U;
        fallbackHdr.seq = (rspHdr != NULL) ? rspHdr->seq : 0U;
        fallbackHdr.status = (uint8_t)ESP_ST_ERR_INTERNAL;
        fallbackHdr.flags = 0U;
        fallbackHdr.payloadLen = 0U;
        (void)EspProto_EncodeFrame(s_pendingTx,
                                   sizeof(s_pendingTx),
                                   &fallbackHdr,
                                   NULL);
        s_stats.lastStatus = (uint8_t)ESP_ST_ERR_INTERNAL;
    }
    else
    {
        s_stats.lastStatus = rspHdr->status;
    }

    memcpy(s_txFrame, s_pendingTx, ESP_FRAME_SIZE);
    s_rspDoneFlag = 0U;
    s_xferStartTick = HAL_GetTick();
    EspLink_SetState(ESP_LINK_ARMED_RSP);

    if (HAL_SPI_TransmitReceive_DMA(&hspi4,
                                    s_txFrame,
                                    s_rxFrame,
                                    ESP_FRAME_SIZE) != HAL_OK)
    {
        s_errorPending = 1U;
        EspLink_SetState(ESP_LINK_ERROR_RECOVER);
        return;
    }

    uint32_t primask = __get_PRIMASK();
    __disable_irq();
    if ((s_state == ESP_LINK_ARMED_RSP) && (s_rspDoneFlag == 0U))
    {
        EspLink_SetReady(1U);
    }
    __set_PRIMASK(primask);
}

static void EspLink_HandleRxDone(void)
{
    EspLink_SetState(ESP_LINK_DISPATCHING);

    EspFrameHdr_t reqHdr;
    EspFrameHdr_t rspHdr;
    memset(&reqHdr, 0, sizeof(reqHdr));
    memset(&rspHdr, 0, sizeof(rspHdr));
    memset(s_reqPayload, 0, sizeof(s_reqPayload));
    memset(s_rspPayload, 0, sizeof(s_rspPayload));

    EspStatus_t decSt = EspProto_DecodeFrame(s_rxFrame,
                                             sizeof(s_rxFrame),
                                             &reqHdr,
                                             s_reqPayload,
                                             sizeof(s_reqPayload));
    if (decSt != ESP_ST_OK)
    {
        if (decSt == ESP_ST_ERR_CRC)
        {
            s_stats.crcErrors++;
        }
        else
        {
            s_stats.protoErrors++;
        }

        rspHdr.type = ESP_FRAME_RSP;
        rspHdr.cmdId = s_rxFrame[ESP_OFF_CMD_ID];
        rspHdr.seq = s_rxFrame[ESP_OFF_SEQ];
        rspHdr.status = (uint8_t)decSt;
        rspHdr.flags = 0U;
        rspHdr.payloadLen = 0U;
        EspLink_ArmResponseTx(&rspHdr, NULL);
        return;
    }

    s_stats.rxFrames++;

    if (reqHdr.type != (uint8_t)ESP_FRAME_CMD)
    {
        s_stats.protoErrors++;
        rspHdr.type = ESP_FRAME_RSP;
        rspHdr.cmdId = reqHdr.cmdId;
        rspHdr.seq = reqHdr.seq;
        rspHdr.status = (uint8_t)ESP_ST_ERR_ARG;
        rspHdr.flags = 0U;
        rspHdr.payloadLen = 0U;
        EspLink_ArmResponseTx(&rspHdr, NULL);
        return;
    }

    rspHdr.type = ESP_FRAME_RSP;
    rspHdr.cmdId = reqHdr.cmdId;
    rspHdr.seq = reqHdr.seq;
    rspHdr.status = (uint8_t)ESP_ST_ERR_UNSUPPORTED;
    rspHdr.flags = 0U;
    rspHdr.payloadLen = 0U;

    EspLink_DispatchHook(&reqHdr,
                         s_reqPayload,
                         &rspHdr,
                         s_rspPayload,
                         (uint16_t)sizeof(s_rspPayload));

    rspHdr.type = ESP_FRAME_RSP;
    rspHdr.cmdId = reqHdr.cmdId;
    rspHdr.seq = reqHdr.seq;
    if (rspHdr.payloadLen > ESP_MAX_PAYLOAD)
    {
        rspHdr.status = (uint8_t)ESP_ST_ERR_LEN;
        rspHdr.payloadLen = 0U;
    }

    EspLink_ArmResponseTx(&rspHdr, (rspHdr.payloadLen > 0U) ? s_rspPayload : NULL);
}

__attribute__((weak)) void EspLink_DispatchHook(const EspFrameHdr_t *reqHdr,
                                                const uint8_t *reqPayload,
                                                EspFrameHdr_t *rspHdr,
                                                uint8_t *rspPayload,
                                                uint16_t rspCap)
{
    if ((reqHdr == NULL) || (rspHdr == NULL))
    {
        return;
    }

    rspHdr->type = ESP_FRAME_RSP;
    rspHdr->cmdId = reqHdr->cmdId;
    rspHdr->seq = reqHdr->seq;
    rspHdr->flags = 0U;

    if (reqHdr->cmdId == (uint8_t)ESP_CMD_PING)
    {
        uint16_t copyLen = reqHdr->payloadLen;
        if (copyLen > rspCap)
        {
            copyLen = rspCap;
        }
        if ((copyLen > 0U) && (reqPayload != NULL) && (rspPayload != NULL))
        {
            memcpy(rspPayload, reqPayload, copyLen);
        }
        rspHdr->status = (uint8_t)ESP_ST_OK;
        rspHdr->payloadLen = copyLen;
    }
    else
    {
        rspHdr->status = (uint8_t)ESP_ST_ERR_UNSUPPORTED;
        rspHdr->payloadLen = 0U;
    }
}

void EspLink_Init(void)
{
    GPIO_InitTypeDef GPIO_InitStruct = {0};

    memset(&s_stats, 0, sizeof(s_stats));
    memset(s_rxFrame, 0, sizeof(s_rxFrame));
    memset(s_txFrame, 0, sizeof(s_txFrame));
    memset(s_pendingTx, 0, sizeof(s_pendingTx));

    __HAL_RCC_GPIOE_CLK_ENABLE();
    __HAL_RCC_SPI4_CLK_ENABLE();
    __HAL_RCC_GPDMA2_CLK_ENABLE();

    /* Ensure MCU_RDY (PE15) starts LOW before configuring as output */
    EspLink_SetReady(0U);

    GPIO_InitStruct.Pin = MCU_RDY_Pin;
    GPIO_InitStruct.Mode = GPIO_MODE_OUTPUT_PP;
    GPIO_InitStruct.Pull = GPIO_NOPULL;
    GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_HIGH;
    HAL_GPIO_Init(MCU_RDY_GPIO_Port, &GPIO_InitStruct);

    /* ESP_REQ (PE10): EXTI rising edge with pull-down */
    GPIO_InitStruct.Pin = ESP_REQ_Pin;
    GPIO_InitStruct.Mode = GPIO_MODE_IT_RISING;
    GPIO_InitStruct.Pull = GPIO_PULLDOWN;
    GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_LOW;
    HAL_GPIO_Init(ESP_REQ_GPIO_Port, &GPIO_InitStruct);

    /* SPI4_NSS (PE11): AF5 with pull-up */
    GPIO_InitStruct.Pin = SPI4_NSS_Pin;
    GPIO_InitStruct.Mode = GPIO_MODE_AF_PP;
    GPIO_InitStruct.Pull = GPIO_PULLUP;
    GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_HIGH;
    GPIO_InitStruct.Alternate = GPIO_AF5_SPI4;
    HAL_GPIO_Init(SPI4_NSS_GPIO_Port, &GPIO_InitStruct);

    /* SPI4_SCK (PE12), SPI4_MISO (PE13), SPI4_MOSI (PE14): AF5 no pull */
    GPIO_InitStruct.Pin = SPI4_SCK_Pin | SPI4_MISO_Pin | SPI4_MOSI_Pin;
    GPIO_InitStruct.Mode = GPIO_MODE_AF_PP;
    GPIO_InitStruct.Pull = GPIO_NOPULL;
    GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_HIGH;
    GPIO_InitStruct.Alternate = GPIO_AF5_SPI4;
    HAL_GPIO_Init(GPIOE, &GPIO_InitStruct);

    /* GPDMA2_Channel6: SPI4_RX (PERIPH_TO_MEMORY, byte-width, normal) */
    handle_GPDMA2_Channel6.Instance = GPDMA2_Channel6;
    handle_GPDMA2_Channel6.Init.Request = GPDMA2_REQUEST_SPI4_RX;
    handle_GPDMA2_Channel6.Init.BlkHWRequest = DMA_BREQ_SINGLE_BURST;
    handle_GPDMA2_Channel6.Init.Direction = DMA_PERIPH_TO_MEMORY;
    handle_GPDMA2_Channel6.Init.SrcInc = DMA_SINC_FIXED;
    handle_GPDMA2_Channel6.Init.DestInc = DMA_DINC_INCREMENTED;
    handle_GPDMA2_Channel6.Init.SrcDataWidth = DMA_SRC_DATAWIDTH_BYTE;
    handle_GPDMA2_Channel6.Init.DestDataWidth = DMA_DEST_DATAWIDTH_BYTE;
    handle_GPDMA2_Channel6.Init.Priority = DMA_LOW_PRIORITY_LOW_WEIGHT;
    handle_GPDMA2_Channel6.Init.SrcBurstLength = 1;
    handle_GPDMA2_Channel6.Init.DestBurstLength = 4;
    handle_GPDMA2_Channel6.Init.TransferAllocatedPort = DMA_SRC_ALLOCATED_PORT0 | DMA_DEST_ALLOCATED_PORT0;
    handle_GPDMA2_Channel6.Init.TransferEventMode = DMA_TCEM_BLOCK_TRANSFER;
    handle_GPDMA2_Channel6.Init.Mode = DMA_NORMAL;
    if (HAL_DMA_Init(&handle_GPDMA2_Channel6) != HAL_OK)
    {
        Error_Handler();
    }
    __HAL_LINKDMA(&hspi4, hdmarx, handle_GPDMA2_Channel6);
    if (HAL_DMA_ConfigChannelAttributes(&handle_GPDMA2_Channel6, DMA_CHANNEL_NPRIV) != HAL_OK)
    {
        Error_Handler();
    }

    /* GPDMA2_Channel7: SPI4_TX (MEMORY_TO_PERIPH, byte-width, normal) */
    handle_GPDMA2_Channel7.Instance = GPDMA2_Channel7;
    handle_GPDMA2_Channel7.Init.Request = GPDMA2_REQUEST_SPI4_TX;
    handle_GPDMA2_Channel7.Init.BlkHWRequest = DMA_BREQ_SINGLE_BURST;
    handle_GPDMA2_Channel7.Init.Direction = DMA_MEMORY_TO_PERIPH;
    handle_GPDMA2_Channel7.Init.SrcInc = DMA_SINC_INCREMENTED;
    handle_GPDMA2_Channel7.Init.DestInc = DMA_DINC_FIXED;
    handle_GPDMA2_Channel7.Init.SrcDataWidth = DMA_SRC_DATAWIDTH_BYTE;
    handle_GPDMA2_Channel7.Init.DestDataWidth = DMA_DEST_DATAWIDTH_BYTE;
    handle_GPDMA2_Channel7.Init.Priority = DMA_LOW_PRIORITY_LOW_WEIGHT;
    handle_GPDMA2_Channel7.Init.SrcBurstLength = 4;
    handle_GPDMA2_Channel7.Init.DestBurstLength = 1;
    handle_GPDMA2_Channel7.Init.TransferAllocatedPort = DMA_SRC_ALLOCATED_PORT0 | DMA_DEST_ALLOCATED_PORT0;
    handle_GPDMA2_Channel7.Init.TransferEventMode = DMA_TCEM_BLOCK_TRANSFER;
    handle_GPDMA2_Channel7.Init.Mode = DMA_NORMAL;
    if (HAL_DMA_Init(&handle_GPDMA2_Channel7) != HAL_OK)
    {
        Error_Handler();
    }
    __HAL_LINKDMA(&hspi4, hdmatx, handle_GPDMA2_Channel7);
    if (HAL_DMA_ConfigChannelAttributes(&handle_GPDMA2_Channel7, DMA_CHANNEL_NPRIV) != HAL_OK)
    {
        Error_Handler();
    }

    /* SPI4 Slave Mode 0 (CPOL=0, CPHA=0), 8-bit MSB, HW NSS input */
    hspi4.Instance = SPI4;
    hspi4.Init.Mode = SPI_MODE_SLAVE;
    hspi4.Init.Direction = SPI_DIRECTION_2LINES;
    hspi4.Init.DataSize = SPI_DATASIZE_8BIT;
    hspi4.Init.CLKPolarity = SPI_POLARITY_LOW;
    hspi4.Init.CLKPhase = SPI_PHASE_1EDGE;
    hspi4.Init.NSS = SPI_NSS_HARD_INPUT;
    hspi4.Init.FirstBit = SPI_FIRSTBIT_MSB;
    hspi4.Init.TIMode = SPI_TIMODE_DISABLE;
    hspi4.Init.CRCCalculation = SPI_CRCCALCULATION_DISABLE;
    hspi4.Init.CRCPolynomial = 0x7U;
    hspi4.Init.NSSPMode = SPI_NSS_PULSE_DISABLE;
    hspi4.Init.NSSPolarity = SPI_NSS_POLARITY_LOW;
    hspi4.Init.FifoThreshold = SPI_FIFO_THRESHOLD_01DATA;
    hspi4.Init.MasterSSIdleness = SPI_MASTER_SS_IDLENESS_00CYCLE;
    hspi4.Init.MasterInterDataIdleness = SPI_MASTER_INTERDATA_IDLENESS_00CYCLE;
    hspi4.Init.MasterReceiverAutoSusp = SPI_MASTER_RX_AUTOSUSP_DISABLE;
    hspi4.Init.MasterKeepIOState = SPI_MASTER_KEEP_IO_STATE_DISABLE;
    hspi4.Init.IOSwap = SPI_IO_SWAP_DISABLE;
    hspi4.Init.ReadyMasterManagement = SPI_RDY_MASTER_MANAGEMENT_INTERNALLY;
    hspi4.Init.ReadyPolarity = SPI_RDY_POLARITY_HIGH;
    if (HAL_SPI_Init(&hspi4) != HAL_OK)
    {
        Error_Handler();
    }

    /* NVIC configuration: DMA/SPI higher priority than EXTI10 */
    HAL_NVIC_SetPriority(GPDMA2_Channel6_IRQn, 1, 0);
    HAL_NVIC_EnableIRQ(GPDMA2_Channel6_IRQn);

    HAL_NVIC_SetPriority(GPDMA2_Channel7_IRQn, 1, 0);
    HAL_NVIC_EnableIRQ(GPDMA2_Channel7_IRQn);

    HAL_NVIC_SetPriority(SPI4_IRQn, 1, 0);
    HAL_NVIC_EnableIRQ(SPI4_IRQn);

    HAL_NVIC_SetPriority(ESP_REQ_EXTI_IRQn, 2, 0);
    HAL_NVIC_EnableIRQ(ESP_REQ_EXTI_IRQn);

    EspLink_EnterIdle();
}

void EspLink_Reset(void)
{
    if (s_state == ESP_LINK_UNINIT)
    {
        return;
    }

    EspLink_SetReady(0U);
    (void)HAL_SPI_Abort(&hspi4);
    EspLink_EnterIdle();
}

void EspLink_Process(void)
{
    EspLinkState_t st = s_state;

    switch (st)
    {
        case ESP_LINK_UNINIT:
        case ESP_LINK_ARMED_IDLE:
            break;

        case ESP_LINK_TXRX_ACTIVE:
        {
            uint8_t timedOut = 0U;
            uint32_t primask = __get_PRIMASK();
            __disable_irq();
            if ((s_state == ESP_LINK_TXRX_ACTIVE) &&
                ((HAL_GetTick() - s_xferStartTick) > ESP_LINK_TIMEOUT_MS))
            {
                s_timeoutPending = 1U;
                timedOut = 1U;
            }
            __set_PRIMASK(primask);
            if (timedOut != 0U)
            {
                EspLink_RecoverError(1U);
            }
            break;
        }

        case ESP_LINK_RX_DONE:
            EspLink_HandleRxDone();
            break;

        case ESP_LINK_DISPATCHING:
            break;

        case ESP_LINK_ARMED_RSP:
        {
            uint8_t done = 0U;
            uint8_t timedOut = 0U;
            uint32_t primask = __get_PRIMASK();
            __disable_irq();
            if (s_rspDoneFlag != 0U)
            {
                done = 1U;
            }
            else if ((s_state == ESP_LINK_ARMED_RSP) &&
                     ((HAL_GetTick() - s_xferStartTick) > ESP_LINK_TIMEOUT_MS))
            {
                s_timeoutPending = 1U;
                timedOut = 1U;
            }
            __set_PRIMASK(primask);
            if (done != 0U)
            {
                EspLink_EnterIdle();
            }
            else if (timedOut != 0U)
            {
                EspLink_RecoverError(1U);
            }
            break;
        }

        case ESP_LINK_ERROR_RECOVER:
            EspLink_RecoverError(s_timeoutPending);
            break;

        default:
            EspLink_Reset();
            break;
    }
}

void EspLink_OnReqExti(void)
{
    s_stats.reqIrqCount++;

    if (s_state == ESP_LINK_ARMED_IDLE)
    {
        (void)EspLink_StartCmdRx();
    }
}

void EspLink_OnSpiTxRxCplt(void)
{
    EspLink_SetReady(0U);

    if (s_state == ESP_LINK_TXRX_ACTIVE)
    {
        EspLink_SetState(ESP_LINK_RX_DONE);
    }
    else if (s_state == ESP_LINK_ARMED_RSP)
    {
        s_stats.txFrames++;
        s_rspDoneFlag = 1U;
    }
}

void EspLink_OnSpiError(void)
{
    EspLink_SetReady(0U);
    s_errorPending = 1U;
    EspLink_SetState(ESP_LINK_ERROR_RECOVER);
}

void HAL_GPIO_EXTI_Rising_Callback(uint16_t GPIO_Pin)
{
    if (GPIO_Pin == ESP_REQ_Pin)
    {
        EspLink_OnReqExti();
    }
}

const EspLinkStats_t *EspLink_GetStats(void)
{
    return &s_stats;
}

const char *EspLink_GetStateName(void)
{
    switch (s_state)
    {
        case ESP_LINK_UNINIT:        return "UNINIT";
        case ESP_LINK_ARMED_IDLE:    return "ARMED_IDLE";
        case ESP_LINK_TXRX_ACTIVE:   return "TXRX_ACTIVE";
        case ESP_LINK_RX_DONE:       return "RX_DONE";
        case ESP_LINK_DISPATCHING:   return "DISPATCHING";
        case ESP_LINK_ARMED_RSP:     return "ARMED_RSP";
        case ESP_LINK_ERROR_RECOVER: return "ERROR_RECOVER";
        default:                     return "UNKNOWN";
    }
}
