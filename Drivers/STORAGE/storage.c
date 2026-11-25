#include "storage.h"
#include "sd_spi.h"
#include <string.h>

static FATFS fs;

Storage_Status_t Storage_Init(void)
{
    if (SD_Init() != SD_OK)
    {
        return STORAGE_SD_ERROR;
    }

    if (f_mount(&fs, "", 1) != FR_OK)
    {
        return STORAGE_MOUNT_ERROR;
    }

    return STORAGE_OK;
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

    f_lseek(&file, f_size(&file));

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

    if (f_stat(filename, &info) != FR_OK)
    {
        return STORAGE_OPEN_ERROR;
    }

    *size = info.fsize;

    return STORAGE_OK;
}