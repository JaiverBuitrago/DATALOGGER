#include "ConfigNvm.h"

#include "stm32h5xx_hal.h"

#include <stddef.h>
#include <string.h>

#define CONFIG_NVM_MAGIC        0x444C4346U /* "DLCF" */
#define CONFIG_NVM_VERSION_V1   1U
#define CONFIG_NVM_VERSION      2U

/* Últimos 16 KB de Flash (Bank 2, sectores 126 y 127 de 8 KB cada uno) */
#define CONFIG_NVM_SLOT_A_ADDR  0x081FC000U
#define CONFIG_NVM_SLOT_B_ADDR  0x081FE000U
#define CONFIG_NVM_SECTOR_A     126U
#define CONFIG_NVM_SECTOR_B     127U

typedef struct
{
    AppPortConfig_t ports[TOTAL_PORTS];
    EthNetConfig_t  ethNet;
} AppConfigV1_t;

#define CONFIG_NVM_V1_UNPADDED_SIZE (sizeof(uint32_t) * 4U + sizeof(AppConfigV1_t))
#define CONFIG_NVM_V1_PAD_BYTES     (((16U - (CONFIG_NVM_V1_UNPADDED_SIZE % 16U)) % 16U) == 0U \
                                     ? 16U                                                   \
                                     : ((16U - (CONFIG_NVM_V1_UNPADDED_SIZE % 16U)) % 16U))

typedef struct
{
    uint32_t      magic;
    uint32_t      version;
    uint32_t      seq;
    AppConfigV1_t payload;
    uint8_t       reserved[CONFIG_NVM_V1_PAD_BYTES];
    uint32_t      crc32;
} ConfigNvmRecordV1_t;

#define CONFIG_NVM_UNPADDED_SIZE (sizeof(uint32_t) * 4U + sizeof(AppConfig_t))
#define CONFIG_NVM_PAD_BYTES     (((16U - (CONFIG_NVM_UNPADDED_SIZE % 16U)) % 16U) == 0U \
                                  ? 16U                                                \
                                  : ((16U - (CONFIG_NVM_UNPADDED_SIZE % 16U)) % 16U))

typedef struct
{
    uint32_t    magic;
    uint32_t    version;
    uint32_t    seq;
    AppConfig_t payload;
    uint8_t     reserved[CONFIG_NVM_PAD_BYTES];
    uint32_t    crc32;
} ConfigNvmRecord_t;

_Static_assert((sizeof(ConfigNvmRecordV1_t) % 16U) == 0U, "V1 quadword alignment required");
_Static_assert((sizeof(ConfigNvmRecord_t) % 16U) == 0U, "Quadword alignment required");

static uint32_t ConfigNvm_Crc32(const uint8_t *data, size_t len)
{
    uint32_t crc = 0xFFFFFFFFU;

    for (size_t i = 0U; i < len; i++)
    {
        crc ^= (uint32_t)data[i];
        for (uint8_t bit = 0U; bit < 8U; bit++)
        {
            if ((crc & 1U) != 0U)
            {
                crc = (crc >> 1U) ^ 0xEDB88320U;
            }
            else
            {
                crc >>= 1U;
            }
        }
    }

    return ~crc;
}

static bool ConfigNvm_ReadSlot(uint32_t slotAddr, ConfigNvmRecord_t *outRec)
{
    memcpy(outRec, (const void *)(uintptr_t)slotAddr, sizeof(ConfigNvmRecord_t));

    if (outRec->magic != CONFIG_NVM_MAGIC)
    {
        return false;
    }

    if (outRec->version != CONFIG_NVM_VERSION)
    {
        return false;
    }

    uint32_t expectedCrc = ConfigNvm_Crc32((const uint8_t *)outRec,
                                           offsetof(ConfigNvmRecord_t, crc32));
    return (outRec->crc32 == expectedCrc);
}

static bool ConfigNvm_ReadSlotV1(uint32_t slotAddr, ConfigNvmRecordV1_t *outRec)
{
    memcpy(outRec, (const void *)(uintptr_t)slotAddr, sizeof(ConfigNvmRecordV1_t));

    if (outRec->magic != CONFIG_NVM_MAGIC)
    {
        return false;
    }

    if (outRec->version != CONFIG_NVM_VERSION_V1)
    {
        return false;
    }

    uint32_t expectedCrc = ConfigNvm_Crc32((const uint8_t *)outRec,
                                           offsetof(ConfigNvmRecordV1_t, crc32));
    return (outRec->crc32 == expectedCrc);
}

bool ConfigNvm_Load(AppConfig_t *outCfg)
{
    if (outCfg == NULL)
    {
        return false;
    }

    ConfigNvmRecord_t recA;
    ConfigNvmRecord_t recB;
    bool validA = ConfigNvm_ReadSlot(CONFIG_NVM_SLOT_A_ADDR, &recA);
    bool validB = ConfigNvm_ReadSlot(CONFIG_NVM_SLOT_B_ADDR, &recB);

    if (validA && validB)
    {
        *outCfg = (recA.seq >= recB.seq) ? recA.payload : recB.payload;
        return true;
    }

    if (validA)
    {
        *outCfg = recA.payload;
        return true;
    }

    if (validB)
    {
        *outCfg = recB.payload;
        return true;
    }

    /* Fallback: migrate valid V1 slot with default wireless config */
    ConfigNvmRecordV1_t v1A;
    ConfigNvmRecordV1_t v1B;
    bool validV1A = ConfigNvm_ReadSlotV1(CONFIG_NVM_SLOT_A_ADDR, &v1A);
    bool validV1B = ConfigNvm_ReadSlotV1(CONFIG_NVM_SLOT_B_ADDR, &v1B);

    if (validV1A || validV1B)
    {
        const ConfigNvmRecordV1_t *src = NULL;
        if (validV1A && validV1B)
        {
            src = (v1A.seq >= v1B.seq) ? &v1A : &v1B;
        }
        else
        {
            src = validV1A ? &v1A : &v1B;
        }

        memset(outCfg, 0, sizeof(*outCfg));
        memcpy(outCfg->ports, src->payload.ports, sizeof(outCfg->ports));
        outCfg->ethNet = src->payload.ethNet;
        AppConfig_InitWirelessDefaults(&outCfg->wireless);
        return true;
    }

    return false;
}

bool ConfigNvm_Save(const AppConfig_t *cfg)
{
    if (cfg == NULL)
    {
        return false;
    }

    ConfigNvmRecord_t recA;
    ConfigNvmRecord_t recB;
    bool validA = ConfigNvm_ReadSlot(CONFIG_NVM_SLOT_A_ADDR, &recA);
    bool validB = ConfigNvm_ReadSlot(CONFIG_NVM_SLOT_B_ADDR, &recB);

    uint32_t targetAddr   = CONFIG_NVM_SLOT_A_ADDR;
    uint32_t targetSector = CONFIG_NVM_SECTOR_A;
    uint32_t nextSeq      = 1U;

    if (validA && validB)
    {
        if (recA.seq >= recB.seq)
        {
            targetAddr   = CONFIG_NVM_SLOT_B_ADDR;
            targetSector = CONFIG_NVM_SECTOR_B;
            nextSeq      = recA.seq + 1U;
        }
        else
        {
            targetAddr   = CONFIG_NVM_SLOT_A_ADDR;
            targetSector = CONFIG_NVM_SECTOR_A;
            nextSeq      = recB.seq + 1U;
        }
    }
    else if (validA)
    {
        targetAddr   = CONFIG_NVM_SLOT_B_ADDR;
        targetSector = CONFIG_NVM_SECTOR_B;
        nextSeq      = recA.seq + 1U;
    }
    else if (validB)
    {
        targetAddr   = CONFIG_NVM_SLOT_A_ADDR;
        targetSector = CONFIG_NVM_SECTOR_A;
        nextSeq      = recB.seq + 1U;
    }

    ConfigNvmRecord_t rec __attribute__((aligned(16)));
    memset(&rec, 0, sizeof(rec));
    rec.magic   = CONFIG_NVM_MAGIC;
    rec.version = CONFIG_NVM_VERSION;
    rec.seq     = nextSeq;
    rec.payload = *cfg;
    rec.crc32   = ConfigNvm_Crc32((const uint8_t *)&rec,
                                  offsetof(ConfigNvmRecord_t, crc32));

    if (HAL_FLASH_Unlock() != HAL_OK)
    {
        return false;
    }

    __HAL_FLASH_CLEAR_FLAG(FLASH_FLAG_ALL_ERRORS);

    FLASH_EraseInitTypeDef eraseInit = {0};
    uint32_t sectorError = 0U;
    eraseInit.TypeErase = FLASH_TYPEERASE_SECTORS;
    eraseInit.Banks     = FLASH_BANK_2;
    eraseInit.Sector    = targetSector;
    eraseInit.NbSectors = 1U;

    if (HAL_FLASHEx_Erase(&eraseInit, &sectorError) != HAL_OK)
    {
        (void)HAL_FLASH_Lock();
        return false;
    }

    const uint8_t *src = (const uint8_t *)&rec;
    for (uint32_t offset = 0U; offset < sizeof(ConfigNvmRecord_t); offset += 16U)
    {
        if (HAL_FLASH_Program(FLASH_TYPEPROGRAM_QUADWORD,
                              targetAddr + offset,
                              (uint32_t)(uintptr_t)(src + offset)) != HAL_OK)
        {
            (void)HAL_FLASH_Lock();
            return false;
        }
    }

    (void)HAL_FLASH_Lock();
    (void)HAL_ICACHE_Invalidate();

    bool ok = (memcmp((const void *)(uintptr_t)targetAddr, &rec, sizeof(ConfigNvmRecord_t)) == 0);
    if (!ok)
    {
        return false;
    }

    uint32_t staleSector = (targetSector == CONFIG_NVM_SECTOR_A)
                               ? CONFIG_NVM_SECTOR_B
                               : CONFIG_NVM_SECTOR_A;
    if (HAL_FLASH_Unlock() == HAL_OK)
    {
        __HAL_FLASH_CLEAR_FLAG(FLASH_FLAG_ALL_ERRORS);
        FLASH_EraseInitTypeDef staleErase = {0};
        uint32_t staleErr = 0U;
        staleErase.TypeErase = FLASH_TYPEERASE_SECTORS;
        staleErase.Banks     = FLASH_BANK_2;
        staleErase.Sector    = staleSector;
        staleErase.NbSectors = 1U;
        (void)HAL_FLASHEx_Erase(&staleErase, &staleErr);
        (void)HAL_FLASH_Lock();
        (void)HAL_ICACHE_Invalidate();
    }

    return true;
}

bool ConfigNvm_EraseAll(void)
{
    if (HAL_FLASH_Unlock() != HAL_OK)
    {
        return false;
    }

    __HAL_FLASH_CLEAR_FLAG(FLASH_FLAG_ALL_ERRORS);

    FLASH_EraseInitTypeDef eraseInit = {0};
    uint32_t sectorError = 0U;
    eraseInit.TypeErase = FLASH_TYPEERASE_SECTORS;
    eraseInit.Banks     = FLASH_BANK_2;
    eraseInit.Sector    = CONFIG_NVM_SECTOR_A;
    eraseInit.NbSectors = 2U;

    HAL_StatusTypeDef status = HAL_FLASHEx_Erase(&eraseInit, &sectorError);
    (void)HAL_FLASH_Lock();
    (void)HAL_ICACHE_Invalidate();

    return (status == HAL_OK);
}
