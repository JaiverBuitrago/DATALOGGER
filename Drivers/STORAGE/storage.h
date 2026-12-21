#ifndef STORAGE_H
#define STORAGE_H

#include "ff.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum
{
    STORAGE_OK = 0,
    STORAGE_SD_ERROR,
    STORAGE_MOUNT_ERROR,
    STORAGE_OPEN_ERROR,
    STORAGE_READ_ERROR,
    STORAGE_WRITE_ERROR,
    STORAGE_CLOSE_ERROR,
    STORAGE_SEEK_ERROR,
    STORAGE_DELETE_ERROR,
    STORAGE_NOT_FOUND
} Storage_Status_t;

typedef struct
{
    uint16_t year;
    uint8_t  month;
    uint8_t  day;
    uint8_t  hours;
    uint8_t  minutes;
    uint8_t  seconds;
} Storage_DateTime_t;

Storage_Status_t Storage_Init(void);
void             Storage_DeInit(void);
Storage_Status_t Storage_Remount(void);

Storage_Status_t Storage_WriteFile(const char *filename,
                                   const void *data,
                                   UINT size);

Storage_Status_t Storage_AppendFile(const char *filename,
                                    const void *data,
                                    UINT size);

Storage_Status_t Storage_ReadFile(const char *filename,
                                  void *buffer,
                                  UINT bufferSize,
                                  UINT *bytesRead);

Storage_Status_t Storage_DeleteFile(const char *filename);

Storage_Status_t Storage_FileExists(const char *filename);

Storage_Status_t Storage_FileSize(const char *filename,
                                  DWORD *size);

/* =========================================================
 * Servicio centralizado de fecha y hora (DS3231 + SysTick)
 * ========================================================= */

/* Sincroniza la base del minuto con el DS3231 y alinea los segundos. */
bool Storage_SyncTime(void);

/* Obtiene fecha y hora con resolución de 1 segundo (sin leer I2C cada vez). */
bool Storage_GetDateTime(Storage_DateTime_t *dateTime);

/* Formatea "YYYY-MM-DD HH:MM:SS" listo para CSV. */
bool Storage_GetCsvTimestamp(char *destination, size_t destinationSize);

bool Storage_IsCardPresent(void);

#endif
