#ifndef SD_SPI_H
#define SD_SPI_H

#include "main.h"
#include <stdint.h>

typedef enum
{
    SD_OK = 0,

    /* Inicialización */
    SD_CMD0_ERROR,
    SD_CMD8_ERROR,
    SD_VOLTAGE_ERROR,
    SD_ACMD41_TIMEOUT,

    /* Lectura */
    SD_CMD17_ERROR,
    SD_DATA_TOKEN_TIMEOUT,

    /* Escritura */
    SD_CMD24_ERROR,
    SD_WRITE_ERROR,

    /* DMA */
    SD_DMA_ERROR,
    SD_DMA_TIMEOUT,

    /* Busy */
    SD_BUSY_TIMEOUT,

    /* CSD */
    SD_CMD9_ERROR,

    /* OCR */
    SD_CMD58_ERROR,

    /* Parámetros */
    SD_INVALID_PARAM

} SD_Status_t;

SD_Status_t SD_Init(void);

uint8_t SD_WaitReady(void);

SD_Status_t SD_Sync(void);

SD_Status_t SD_ReadOCR(uint32_t *ocr);

SD_Status_t SD_GetSectorCount(uint32_t *sectorCount);

SD_Status_t SD_ReadBlock(uint32_t block, uint8_t *buffer);

SD_Status_t SD_WriteBlock(uint32_t block, const uint8_t *buffer);

#endif // SD_SPI_H