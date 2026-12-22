/*-----------------------------------------------------------------------*/
/* Low level disk I/O module for FatFs                                   */
/*-----------------------------------------------------------------------*/

#include "ff.h"
#include "diskio.h"
#include "sd_spi.h"

#define DEV_MMC    0

/* Estado del disco */
static DSTATUS Stat = STA_NOINIT;


/*-----------------------------------------------------------------------*/
/* Get Drive Status                                                      */
/*-----------------------------------------------------------------------*/

DSTATUS disk_status(BYTE pdrv)
{
    switch (pdrv)
    {
        case DEV_MMC:
            return Stat;

        default:
            return STA_NOINIT;
    }
}


/*-----------------------------------------------------------------------*/
/* Initialize a Drive                                                    */
/*-----------------------------------------------------------------------*/

DSTATUS disk_initialize(BYTE pdrv)
{
    switch (pdrv)
    {
        case DEV_MMC:

            if ((Stat & STA_NOINIT) == 0U)
            {
                return Stat;
            }

            if (SD_Init() == SD_OK)
            {
                Stat &= ~STA_NOINIT;
            }
            else
            {
                Stat = STA_NOINIT;
            }

            return Stat;

        default:
            return STA_NOINIT;
    }
}


void disk_deinitialize(BYTE pdrv)
{
    if (pdrv == DEV_MMC)
    {
        Stat = STA_NOINIT;
    }
}


/*-----------------------------------------------------------------------*/
/* Read Sector(s)                                                        */
/*-----------------------------------------------------------------------*/

DRESULT disk_read(
    BYTE pdrv,
    BYTE *buff,
    LBA_t sector,
    UINT count)
{
    switch (pdrv)
    {
        case DEV_MMC:

            if (Stat & STA_NOINIT)
                return RES_NOTRDY;

            if ((buff == NULL) || (count == 0U))
                return RES_PARERR;

            while (count--)
            {
                if (SD_ReadBlock((uint32_t)sector, buff) != SD_OK)
                {
                    return RES_ERROR;
                }

                sector++;
                buff += 512;
            }

            return RES_OK;

        default:
            return RES_PARERR;
    }
}


/*-----------------------------------------------------------------------*/
/* Write Sector(s)                                                       */
/*-----------------------------------------------------------------------*/

#if FF_FS_READONLY == 0

DRESULT disk_write(
    BYTE pdrv,
    const BYTE *buff,
    LBA_t sector,
    UINT count)
{
    switch (pdrv)
    {
        case DEV_MMC:

            if (Stat & STA_NOINIT)
                return RES_NOTRDY;

            if ((buff == NULL) || (count == 0U))
                return RES_PARERR;

            while (count--)
            {
                if (SD_WriteBlock((uint32_t)sector, buff) != SD_OK)
                {
                    return RES_ERROR;
                }

                sector++;
                buff += 512;
            }

            return RES_OK;

        default:
            return RES_PARERR;
    }
}

#endif


/*-----------------------------------------------------------------------*/
/* Miscellaneous Functions                                               */
/*-----------------------------------------------------------------------*/

DRESULT disk_ioctl(
    BYTE pdrv,
    BYTE cmd,
    void *buff)
{
    switch (pdrv)
    {
        case DEV_MMC:

            if (Stat & STA_NOINIT)
                return RES_NOTRDY;

            switch (cmd)
            {
                case CTRL_SYNC:
                    return (SD_Sync() == SD_OK) ? RES_OK : RES_ERROR;

                case GET_SECTOR_COUNT:
                {
                    uint32_t sectorCount = 0U;

                    if (buff == NULL)
                    {
                        return RES_PARERR;
                    }

                    if (SD_GetSectorCount(&sectorCount) != SD_OK)
                    {
                        return RES_ERROR;
                    }

                    *(DWORD *)buff = sectorCount;
                    return RES_OK;
                }

                case GET_SECTOR_SIZE:
                    if (buff == NULL)
                    {
                        return RES_PARERR;
                    }

                    *(WORD *)buff = 512;
                    return RES_OK;

                case GET_BLOCK_SIZE:
                    if (buff == NULL)
                    {
                        return RES_PARERR;
                    }

                    *(DWORD *)buff = 1;
                    return RES_OK;

                default:
                    return RES_PARERR;
            }

        default:
            return RES_PARERR;
    }
}