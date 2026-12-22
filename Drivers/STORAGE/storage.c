#include "storage.h"
#include "diskio.h"
#include "sd_spi.h"
#include "rtc_service.h"
#include "stm32h5xx_hal.h"
#include <stdio.h>
#include <string.h>

static FATFS fs;

/* Base de tiempo híbrida: DS3231 (minuto) + HAL_GetTick (segundo) */
static Storage_DateTime_t baseMinuteDateTime;
static uint32_t minuteBaseTick = 0U;
static bool timeSynced = false;

bool Storage_SyncTime(void)
{
    DS3231_DateTime_t dt;

    RTC_Service_GetDateTime(&dt);

    if ((dt.month < 1U) || (dt.month > 12U) ||
        (dt.day < 1U)   || (dt.day > 31U)   ||
        (dt.hours > 23U) || (dt.minutes > 59U) || (dt.seconds > 59U))
    {
        return false;
    }

    baseMinuteDateTime.year    = dt.year;
    baseMinuteDateTime.month   = dt.month;
    baseMinuteDateTime.day     = dt.day;
    baseMinuteDateTime.hours   = dt.hours;
    baseMinuteDateTime.minutes = dt.minutes;
    baseMinuteDateTime.seconds = 0U;

    /* Ancla el inicio del minuto actual restando los segundos ya transcurridos */
    minuteBaseTick = HAL_GetTick() - ((uint32_t)dt.seconds * 1000U);
    timeSynced = true;

    return true;
}

bool Storage_GetDateTime(Storage_DateTime_t *dateTime)
{
    uint32_t now;
    uint32_t elapsedMs;

    if (dateTime == NULL)
    {
        return false;
    }

    now = HAL_GetTick();

    if (!timeSynced || ((uint32_t)(now - minuteBaseTick) >= 60000U))
    {
        if (!Storage_SyncTime())
        {
            if (!timeSynced)
            {
                return false;
            }

            /* Si el I2C falla puntualmente, saturar en :59 sin retroceder */
            *dateTime = baseMinuteDateTime;
            dateTime->seconds = 59U;
            return true;
        }

        now = HAL_GetTick();
    }

    elapsedMs = (uint32_t)(now - minuteBaseTick);

    *dateTime = baseMinuteDateTime;
    dateTime->seconds = (uint8_t)(elapsedMs / 1000U);

    if (dateTime->seconds > 59U)
    {
        dateTime->seconds = 59U;
    }

    return true;
}

bool Storage_GetCsvTimestamp(char *destination, size_t destinationSize)
{
    Storage_DateTime_t dt;
    int written;

    if ((destination == NULL) || (destinationSize == 0U))
    {
        return false;
    }

    if (!Storage_GetDateTime(&dt))
    {
        return false;
    }

    written = snprintf(
        destination,
        destinationSize,
        "%04u-%02u-%02u %02u:%02u:%02u",
        (unsigned int)dt.year,
        (unsigned int)dt.month,
        (unsigned int)dt.day,
        (unsigned int)dt.hours,
        (unsigned int)dt.minutes,
        (unsigned int)dt.seconds
    );

    return ((written == 19) && ((size_t)written < destinationSize));
}

Storage_Status_t Storage_Init(void)
{
    FRESULT res = f_mount(&fs, "", 1);
    if (res == FR_NOT_READY)
    {
        return STORAGE_SD_ERROR;
    }

    if (res != FR_OK)
    {
        return STORAGE_MOUNT_ERROR;
    }

    (void)Storage_SyncTime();

    return STORAGE_OK;
}

void Storage_DeInit(void)
{
    (void)f_mount(NULL, "", 0);
    disk_deinitialize(0U);
}

Storage_Status_t Storage_Remount(void)
{
    /* Desmontar primero cualquier instancia previa en FatFs */
    (void)f_mount(NULL, "", 0);
    disk_deinitialize(0U);

    FRESULT res = f_mount(&fs, "", 1);
    if (res == FR_NOT_READY)
    {
        return STORAGE_SD_ERROR;
    }

    if (res != FR_OK)
    {
        return STORAGE_MOUNT_ERROR;
    }

    return STORAGE_OK;
}

bool Storage_IsCardPresent(void)
{
    uint32_t ocr = 0U;

    /* 1. Prueba física rápida por SPI (CMD58) */
    if (SD_ReadOCR(&ocr) == SD_OK)
    {
        /* Verificar que el OCR no sea todo ceros o todo unos (línea flotante) */
        if ((ocr != 0x00000000U) && (ocr != 0xFFFFFFFFU))
        {
            return true;
        }
    }

    /*
     * 2. Si CMD58 falló, la tarjeta pudo ser extraída y reinsertada
     * (volviendo a modo nativo SD) o sigue desconectada.
     * Intentamos remontar una vez para confirmar.
     */
    return (Storage_Remount() == STORAGE_OK);
}

Storage_Status_t Storage_WriteFile(const char *filename,
                                   const void *data,
                                   UINT size)
{
    FIL file;
    UINT bw;

    if (f_open(&file, filename, FA_CREATE_ALWAYS | FA_WRITE) != FR_OK)
    {
        return STORAGE_OPEN_ERROR;
    }

    if (f_write(&file, data, size, &bw) != FR_OK || bw != size)
    {
        f_close(&file);
        return STORAGE_WRITE_ERROR;
    }

    if (f_close(&file) != FR_OK)
    {
        return STORAGE_CLOSE_ERROR;
    }

    return STORAGE_OK;
}

Storage_Status_t Storage_AppendFile(const char *filename,
                                    const void *data,
                                    UINT size)
{
    FIL file;
    UINT bw;

    if (f_open(&file, filename, FA_OPEN_ALWAYS | FA_WRITE) != FR_OK)
    {
        return STORAGE_OPEN_ERROR;
    }

    if (f_lseek(&file, f_size(&file)) != FR_OK)
    {
        f_close(&file);
        return STORAGE_SEEK_ERROR;
    }

    if (f_write(&file, data, size, &bw) != FR_OK || bw != size)
    {
        f_close(&file);
        return STORAGE_WRITE_ERROR;
    }

    if (f_close(&file) != FR_OK)
    {
        return STORAGE_CLOSE_ERROR;
    }

    return STORAGE_OK;
}

Storage_Status_t Storage_ReadFile(const char *filename,
                                  void *buffer,
                                  UINT bufferSize,
                                  UINT *bytesRead)
{
    FIL file;

    if (f_open(&file, filename, FA_READ) != FR_OK)
    {
        return STORAGE_OPEN_ERROR;
    }

    if (f_read(&file, buffer, bufferSize, bytesRead) != FR_OK)
    {
        f_close(&file);
        return STORAGE_READ_ERROR;
    }

    if (f_close(&file) != FR_OK)
    {
        return STORAGE_CLOSE_ERROR;
    }

    return STORAGE_OK;
}

Storage_Status_t Storage_DeleteFile(const char *filename)
{
    if (f_unlink(filename) != FR_OK)
    {
        return STORAGE_DELETE_ERROR;
    }

    return STORAGE_OK;
}

Storage_Status_t Storage_FileExists(const char *filename)
{
    FILINFO info;

    if (f_stat(filename, &info) == FR_OK)
    {
        return STORAGE_OK;
    }

    return STORAGE_OPEN_ERROR;
}

Storage_Status_t Storage_FileSize(const char *filename,
                                  DWORD *size)
{
    FILINFO info;
    FRESULT fr;

    if (size == NULL)
    {
        return STORAGE_OPEN_ERROR;
    }

    fr = f_stat(filename, &info);

    if (fr == FR_NO_FILE || fr == FR_NO_PATH)
    {
        return STORAGE_NOT_FOUND;
    }

    if (fr != FR_OK)
    {
        return STORAGE_OPEN_ERROR;
    }

    *size = info.fsize;

    return STORAGE_OK;
}
