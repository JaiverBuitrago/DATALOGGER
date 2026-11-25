#ifndef STORAGE_H
#define STORAGE_H

#include "ff.h"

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
    STORAGE_DELETE_ERROR
} Storage_Status_t;

Storage_Status_t Storage_Init(void);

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

#endif