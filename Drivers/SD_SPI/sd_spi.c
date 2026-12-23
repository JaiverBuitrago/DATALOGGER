#include "main.h"
#include "sd_spi.h"
#include "EspLink.h"
#include "core_cm33.h"

extern SPI_HandleTypeDef hspi1;
extern volatile uint8_t sd_dma_done;
static volatile uint8_t s_sdDmaError = 0U;

#define SD_TIMEOUT            1000U
#define SD_WAIT_READY_TIMEOUT  250U
#define SD_SPI_BYTE_TIMEOUT    100U

// --- Ajuste al nuevo pin CS (PD14) ---
#define SD_CS_LOW() \
    HAL_GPIO_WritePin(SPI1_CS_GPIO_Port, SPI1_CS_Pin, GPIO_PIN_RESET)

#define SD_CS_HIGH() \
    HAL_GPIO_WritePin(SPI1_CS_GPIO_Port, SPI1_CS_Pin, GPIO_PIN_SET)

static uint8_t SPI_TxRx(uint8_t tx);
static uint8_t SD_SendCommand(uint8_t cmd, uint32_t arg, uint8_t crc);
static SD_Status_t SD_WaitToken(uint8_t token);
static SD_Status_t SD_WaitDMA(void);
static void SD_SetHighSpeed(void);

// --- Alineación obligatoria para el GPDMA1 ---
static const uint8_t dummy_tx_buffer[512] __attribute__((aligned(4))) =
{
    [0 ... 511] = 0xFF
};

static uint8_t dummy_rx_buffer[512] __attribute__((aligned(4)));

static void SD_SetHighSpeed(void)
{
    __HAL_SPI_DISABLE(&hspi1);
    /* Con reloj fuente de 64 MHz: Prescaler 4 -> 16 MHz */
    MODIFY_REG(hspi1.Instance->CFG1, SPI_CFG1_MBR, SPI_BAUDRATEPRESCALER_4);
    __HAL_SPI_ENABLE(&hspi1);
}

static uint8_t SPI_TxRx(uint8_t tx)
{
    uint8_t rx = 0xFF;
    if (HAL_SPI_TransmitReceive(&hspi1, &tx, &rx, 1, SD_SPI_BYTE_TIMEOUT) != HAL_OK)
    {
        return 0xFF;
    }
    return rx;
}

uint8_t SD_WaitReady(void)
{
    uint32_t tick = HAL_GetTick();
    uint32_t zeroStreak = 0U;

    while ((HAL_GetTick() - tick) < SD_WAIT_READY_TIMEOUT)
    {
        uint8_t rx = SPI_TxRx(0xFF);
        if (rx == 0xFFU)
        {
            return 1U;
        }
        if (rx == 0x00U)
        {
            zeroStreak++;
            /* Si MISO está pegado en 0x00 tras >250 ms o demasiadas lecturas seguidas */
            if (zeroStreak >= 50000U)
            {
                return 0U;
            }
        }
        else
        {
            zeroStreak = 0U;
        }
    }
    return 0U;
}

SD_Status_t SD_Sync(void)
{
    uint8_t ready;

    SD_CS_LOW();
    ready = SD_WaitReady();
    SD_CS_HIGH();
    SPI_TxRx(0xFF);

    return ready ? SD_OK : SD_BUSY_TIMEOUT;
}

static uint8_t SD_SendCommand(uint8_t cmd, uint32_t arg, uint8_t crc)
{
    uint8_t response;
    if ((cmd != 0U) && !SD_WaitReady())
        return 0xFF;

    SPI_TxRx(0xFF);
    SPI_TxRx(0x40 | cmd);
    SPI_TxRx((uint8_t)(arg >> 24));
    SPI_TxRx((uint8_t)(arg >> 16));
    SPI_TxRx((uint8_t)(arg >> 8));
    SPI_TxRx((uint8_t)arg);
    SPI_TxRx(crc);

    for (uint8_t i = 0; i < 10; i++)
    {
        response = SPI_TxRx(0xFF);
        if ((response & 0x80) == 0)
            return response;
    }
    return 0xFF;
}

static SD_Status_t SD_WaitToken(uint8_t expectedToken)
{
    uint8_t token;
    uint32_t tick = HAL_GetTick();
    do
    {
        token = SPI_TxRx(0xFF);
        if ((HAL_GetTick() - tick) > SD_TIMEOUT)
        {
            return SD_DATA_TOKEN_TIMEOUT;
        }
    } while (token != expectedToken);
    return SD_OK;
}

void HAL_SPI_ErrorCallback(SPI_HandleTypeDef *hspi)
{
    if (hspi == &hspi4)
    {
        EspLink_OnSpiError();
        return;
    }
    if (hspi == &hspi1)
    {
        s_sdDmaError = 1U;
        sd_dma_done = 1U;
    }
}

static SD_Status_t SD_WaitDMA(void)
{
    uint32_t tick = HAL_GetTick();
    while (sd_dma_done == 0)
    {
        if ((HAL_GetTick() - tick) > SD_TIMEOUT)
        {
            (void)HAL_SPI_Abort(&hspi1);
            return SD_DMA_TIMEOUT;
        }
    }
    if (s_sdDmaError != 0U)
    {
        s_sdDmaError = 0U;
        (void)HAL_SPI_Abort(&hspi1);
        return SD_DMA_ERROR;
    }
    return SD_OK;
}

SD_Status_t SD_Init(void)
{
    uint8_t response;
    uint8_t r7[4];
    uint32_t tick;

    /* Asegurar prescaler lento (<= 400 kHz) durante la secuencia de arranque */
    __HAL_SPI_DISABLE(&hspi1);
    MODIFY_REG(hspi1.Instance->CFG1, SPI_CFG1_MBR, SPI_BAUDRATEPRESCALER_256);
    __HAL_SPI_ENABLE(&hspi1);

    SD_CS_HIGH();
    for (uint8_t i = 0; i < 10; i++)
        SPI_TxRx(0xFF);

    SD_CS_LOW();
    SPI_TxRx(0xFF);

    response = SD_SendCommand(0, 0x00000000, 0x95);
    if (response != 0x01)
    {
        SD_CS_HIGH();
        SPI_TxRx(0xFF);
        return SD_CMD0_ERROR;
    }

    response = SD_SendCommand(8, 0x000001AA, 0x87);
    if (response != 0x01)
    {
        SD_CS_HIGH();
        SPI_TxRx(0xFF);
        return SD_CMD8_ERROR;
    }

    for (uint8_t i = 0; i < 4; i++)
        r7[i] = SPI_TxRx(0xFF);

    if ((r7[2] != 0x01) || (r7[3] != 0xAA))
    {
        SD_CS_HIGH();
        SPI_TxRx(0xFF);
        return SD_VOLTAGE_ERROR;
    }

    tick = HAL_GetTick();
    do
    {
        uint8_t cmd55Resp = SD_SendCommand(55, 0x00000000, 0x01);
        if (cmd55Resp > 0x01U)
        {
            if ((HAL_GetTick() - tick) > SD_TIMEOUT)
            {
                SD_CS_HIGH();
                SPI_TxRx(0xFF);
                return SD_ACMD41_TIMEOUT;
            }
            response = cmd55Resp;
            continue;
        }
        response = SD_SendCommand(41, 0x40000000, 0x01);
        if ((HAL_GetTick() - tick) > SD_TIMEOUT)
        {
            SD_CS_HIGH();
            SPI_TxRx(0xFF);
            return SD_ACMD41_TIMEOUT;
        }
    } while (response != 0x00);

    SD_CS_HIGH();
    SPI_TxRx(0xFF);

    /* Subir bus SPI a 16 MHz una vez completada la inicialización */
    SD_SetHighSpeed();

    return SD_OK;
}

SD_Status_t SD_ReadOCR(uint32_t *ocr)
{
    uint8_t response;
    uint8_t data[4];

    if (ocr == NULL)
    {
        return SD_INVALID_PARAM;
    }

    SD_CS_LOW();
    response = SD_SendCommand(58, 0, 0x01);
    if (response != 0x00)
    {
        SD_CS_HIGH();
        SPI_TxRx(0xFF);
        return SD_CMD58_ERROR;
    }

    for (uint8_t i = 0; i < 4; i++)
    {
        data[i] = SPI_TxRx(0xFF);
    }

    SD_CS_HIGH();
    SPI_TxRx(0xFF);

    *ocr = ((uint32_t)data[0] << 24) |
           ((uint32_t)data[1] << 16) |
           ((uint32_t)data[2] << 8)  |
            (uint32_t)data[3];

    return SD_OK;
}

SD_Status_t SD_GetSectorCount(uint32_t *sectorCount)
{
    uint8_t csd[16];
    uint8_t response;
    uint32_t structure;
    uint64_t sectors = 0U;

    if (sectorCount == NULL)
    {
        return SD_CMD9_ERROR;
    }

    SD_CS_LOW();
    response = SD_SendCommand(9, 0, 0x01);
    if (response != 0x00)
    {
        SD_CS_HIGH();
        SPI_TxRx(0xFF);
        return SD_CMD9_ERROR;
    }

    if (SD_WaitToken(0xFE) != SD_OK)
    {
        SD_CS_HIGH();
        SPI_TxRx(0xFF);
        return SD_DATA_TOKEN_TIMEOUT;
    }

    for (uint8_t i = 0; i < 16; i++)
    {
        csd[i] = SPI_TxRx(0xFF);
    }

    /* CRC de 16 bits */
    SPI_TxRx(0xFF);
    SPI_TxRx(0xFF);

    SD_CS_HIGH();
    SPI_TxRx(0xFF);

    structure = (uint32_t)(csd[0] >> 6);

    if (structure == 1U)
    {
        /* CSD v2.0 (SDHC/SDXC): capacidad = (c_size + 1) * 512 KB */
        uint32_t cSize = ((uint32_t)(csd[7] & 0x3FU) << 16) |
                         ((uint32_t)csd[8] << 8) |
                          (uint32_t)csd[9];

        sectors = ((uint64_t)cSize + 1U) * 1024U;
    }
    else if (structure == 0U)
    {
        /* CSD v1.0 (SDSC) */
        uint32_t readBlLen = (uint32_t)(csd[5] & 0x0FU);
        uint32_t cSize = ((uint32_t)(csd[6] & 0x03U) << 10) |
                         ((uint32_t)csd[7] << 2) |
                         ((uint32_t)(csd[8] & 0xC0U) >> 6);
        uint32_t cSizeMult = ((uint32_t)(csd[9] & 0x03U) << 1) |
                             ((uint32_t)(csd[10] & 0x80U) >> 7);
        uint64_t blocks = ((uint64_t)cSize + 1U) *
                          (1ULL << (cSizeMult + 2U));

        sectors = (blocks * (1ULL << readBlLen)) / 512ULL;
    }
    else
    {
        return SD_CMD9_ERROR;
    }

    if (sectors == 0U)
    {
        return SD_CMD9_ERROR;
    }

    if (sectors > 0xFFFFFFFFULL)
    {
        sectors = 0xFFFFFFFFULL;
    }

    *sectorCount = (uint32_t)sectors;

    return SD_OK;
}

SD_Status_t SD_ReadBlock(uint32_t block, uint8_t *buffer)
{
    uint8_t response;
    SD_Status_t status;

    if (buffer == NULL)
    {
        return SD_INVALID_PARAM;
    }

    SD_CS_LOW();
    response = SD_SendCommand(17, block, 0x01);
    if (response != 0x00)
    {
        SD_CS_HIGH();
        SPI_TxRx(0xFF);
        return SD_CMD17_ERROR;
    }

    if (SD_WaitToken(0xFE) != SD_OK)
    {
        SD_CS_HIGH();
        SPI_TxRx(0xFF);
        return SD_DATA_TOKEN_TIMEOUT;
    }

    sd_dma_done = 0;
    s_sdDmaError = 0U;

    if (HAL_SPI_TransmitReceive_DMA(&hspi1, (uint8_t *)dummy_tx_buffer, buffer, 512) != HAL_OK)
    {
        (void)HAL_SPI_Abort(&hspi1);
        SD_CS_HIGH();
        SPI_TxRx(0xFF);
        return SD_DMA_ERROR;
    }

    status = SD_WaitDMA();
    if (status != SD_OK)
    {
        SD_CS_HIGH();
        SPI_TxRx(0xFF);
        return status;
    }

    SPI_TxRx(0xFF);
    SPI_TxRx(0xFF);

    SD_CS_HIGH();
    SPI_TxRx(0xFF);

    return SD_OK;
}

SD_Status_t SD_WriteBlock(uint32_t block, const uint8_t *buffer)
{
    uint8_t response;
    uint8_t dataResponse;
    SD_Status_t status;

    if (buffer == NULL)
    {
        return SD_INVALID_PARAM;
    }

    SD_CS_LOW();
    response = SD_SendCommand(24, block, 0x01);
    if (response != 0x00)
    {
        SD_CS_HIGH();
        SPI_TxRx(0xFF);
        return SD_CMD24_ERROR;
    }

    SPI_TxRx(0xFF);
    SPI_TxRx(0xFE);

    sd_dma_done = 0;
    s_sdDmaError = 0U;

    if (HAL_SPI_TransmitReceive_DMA(&hspi1, (uint8_t *)buffer, dummy_rx_buffer, 512) != HAL_OK)
    {
        (void)HAL_SPI_Abort(&hspi1);
        SD_CS_HIGH();
        SPI_TxRx(0xFF);
        return SD_DMA_ERROR;
    }

    status = SD_WaitDMA();
    if (status != SD_OK)
    {
        SD_CS_HIGH();
        SPI_TxRx(0xFF);
        return status;
    }

    SPI_TxRx(0xFF);
    SPI_TxRx(0xFF);

    dataResponse = SPI_TxRx(0xFF);
    if ((dataResponse & 0x1F) != 0x05)
    {
        SD_CS_HIGH();
        SPI_TxRx(0xFF);
        return SD_WRITE_ERROR;
    }

    if (!SD_WaitReady())
    {
        SD_CS_HIGH();
        SPI_TxRx(0xFF);
        return SD_BUSY_TIMEOUT;
    }

    SD_CS_HIGH();
    SPI_TxRx(0xFF);

    return SD_OK;
}
