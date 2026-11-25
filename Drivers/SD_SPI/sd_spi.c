#include "main.h"
#include "sd_spi.h"
#include "core_cm33.h"

extern SPI_HandleTypeDef hspi1;
extern volatile uint8_t sd_dma_done;

#define SD_TIMEOUT     1000

// --- Ajuste al nuevo pin CS (PD14) ---
#define SD_CS_LOW() \
    HAL_GPIO_WritePin(SPI1_CS_GPIO_Port, SPI1_CS_Pin, GPIO_PIN_RESET)

#define SD_CS_HIGH() \
    HAL_GPIO_WritePin(SPI1_CS_GPIO_Port, SPI1_CS_Pin, GPIO_PIN_SET)

static uint8_t SPI_TxRx(uint8_t tx);
static uint8_t SD_WaitReady(void);
static uint8_t SD_SendCommand(uint8_t cmd, uint32_t arg, uint8_t crc);
static SD_Status_t SD_WaitToken(uint8_t token);
static SD_Status_t SD_WaitDMA(void);

// --- Alineación obligatoria para el GPDMA1 ---
static const uint8_t dummy_tx_buffer[512] __attribute__((aligned(4))) =
{
    [0 ... 511] = 0xFF
};

static uint8_t dummy_rx_buffer[512] __attribute__((aligned(4)));

static uint8_t SPI_TxRx(uint8_t tx)
{
    uint8_t rx;
    HAL_SPI_TransmitReceive(&hspi1, &tx, &rx, 1, HAL_MAX_DELAY);
    return rx;
}

static uint8_t SD_WaitReady(void)
{
    uint32_t tick = HAL_GetTick();
    while ((HAL_GetTick() - tick) < SD_TIMEOUT)
    {
        if (SPI_TxRx(0xFF) == 0xFF)
            return 1;
    }
    return 0;
}

static uint8_t SD_SendCommand(uint8_t cmd, uint32_t arg, uint8_t crc)
{
    uint8_t response;
    if (!SD_WaitReady())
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
        if((HAL_GetTick() - tick) > SD_TIMEOUT)
        {
            return SD_DATA_TOKEN_TIMEOUT;
        }
    } while(token != expectedToken);
    return SD_OK;
}

static SD_Status_t SD_WaitDMA(void)
{
    uint32_t tick = HAL_GetTick();
    while(sd_dma_done == 0)
    {
        if((HAL_GetTick() - tick) > SD_TIMEOUT)
        {
            return SD_DMA_TIMEOUT;
        }
    }
    return SD_OK;
}

SD_Status_t SD_Init(void)
{
    uint8_t response;
    uint8_t r7[4];
    uint32_t tick;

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
        return 1;
    }

    response = SD_SendCommand(8, 0x000001AA, 0x87);
    if (response != 0x01)
    {
        SD_CS_HIGH();
        SPI_TxRx(0xFF);
        return 2;
    }

    for (uint8_t i = 0; i < 4; i++)
        r7[i] = SPI_TxRx(0xFF);

    if ((r7[2] != 0x01) || (r7[3] != 0xAA))
    {
        SD_CS_HIGH();
        SPI_TxRx(0xFF);
        return 3;
    }

    tick = HAL_GetTick();
    do
    {
        SD_SendCommand(55, 0x00000000, 0x01);
        response = SD_SendCommand(41, 0x40000000, 0x01);
        if ((HAL_GetTick() - tick) > SD_TIMEOUT)
        {
            SD_CS_HIGH();
            SPI_TxRx(0xFF);
            return 4;
        }
    } while (response != 0x00);

    SD_CS_HIGH();
    SPI_TxRx(0xFF);
    return 0;
}

SD_Status_t SD_ReadOCR(uint32_t *ocr)
{
    uint8_t response;
    uint8_t data[4];

    SD_CS_LOW();
    response = SD_SendCommand(58, 0, 0x01);
    if(response != 0x00)
    {
        SD_CS_HIGH();
        SPI_TxRx(0xFF);
        return response;
    }

    for(uint8_t i = 0; i < 4; i++)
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

SD_Status_t SD_ReadBlock(uint32_t block, uint8_t *buffer)
{
    uint8_t response;
    SD_Status_t status;

    SD_CS_LOW();
    response = SD_SendCommand(17, block, 0x01);
    if(response != 0x00)
    {
        SD_CS_HIGH();
        SPI_TxRx(0xFF);
        return response;
    }

    if(SD_WaitToken(0xFE) != SD_OK)
    {
        SD_CS_HIGH();
        SPI_TxRx(0xFF);
        return SD_DATA_TOKEN_TIMEOUT;
    }

    sd_dma_done = 0;

    // --- Gestión de Caché antes de recibir por GPDMA ---
    HAL_ICACHE_Invalidate();

    if (HAL_SPI_TransmitReceive_DMA(&hspi1, (uint8_t *)dummy_tx_buffer, buffer, 512) != HAL_OK)
    {
        SD_CS_HIGH();
        SPI_TxRx(0xFF);
        return SD_DMA_ERROR;
    }

    status = SD_WaitDMA();
    if(status != SD_OK)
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

    SD_CS_LOW();
    response = SD_SendCommand(24, block, 0x01);
    if(response != 0x00)
    {
        SD_CS_HIGH();
        SPI_TxRx(0xFF);
        return SD_CMD24_ERROR;
    }

    SPI_TxRx(0xFF);
    SPI_TxRx(0xFE);

    sd_dma_done = 0;

    // --- Gestión de Caché antes de transmitir por GPDMA ---
    HAL_ICACHE_Invalidate();

    HAL_SPI_TransmitReceive_DMA(&hspi1, (uint8_t *)buffer, dummy_rx_buffer, 512);

    status = SD_WaitDMA();
    if(status != SD_OK)
    {
        SD_CS_HIGH();
        SPI_TxRx(0xFF);
        return status;
    }

    SPI_TxRx(0xFF);
    SPI_TxRx(0xFF);

    dataResponse = SPI_TxRx(0xFF);
    if((dataResponse & 0x1F) != 0x05)
    {
        SD_CS_HIGH();
        SPI_TxRx(0xFF);
        return SD_WRITE_ERROR;
    }

    if(!SD_WaitReady())
    {
        SD_CS_HIGH();
        SPI_TxRx(0xFF);
        return SD_BUSY_TIMEOUT;
    }

    SD_CS_HIGH();
    SPI_TxRx(0xFF);

    return SD_OK;
}
