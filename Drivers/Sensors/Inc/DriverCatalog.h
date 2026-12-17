#ifndef DRIVER_CATALOG_H
#define DRIVER_CATALOG_H

#include "SensorDriver.h"
#include "PortManager.h"
#include <stdbool.h>
#include <stdint.h>

/* =========================================================
 * Identificadores estables de drivers (aptos para persistencia)
 * ========================================================= */

typedef enum
{
    DRIVER_ID_NONE          = 0,

    /* Familia Thermo serie C/i */
    DRIVER_ID_THERMO_42C    = 1,
    DRIVER_ID_THERMO_43C    = 2,
    DRIVER_ID_THERMO_48C    = 3,
    DRIVER_ID_THERMO_48I    = 4,
    DRIVER_ID_THERMO_49C    = 5,
    DRIVER_ID_THERMO_49I    = 6,

    /* Familia Teledyne API */
    DRIVER_ID_API_400A      = 7,
    DRIVER_ID_API_400E      = 8,
    DRIVER_ID_API_100A      = 9,
    DRIVER_ID_API_201A      = 10,
    DRIVER_ID_API_300EU     = 11,
    DRIVER_ID_API_300E      = 12,
    DRIVER_ID_API_200E      = 13,
    DRIVER_ID_API_200EU     = 14,
    DRIVER_ID_API_101A      = 15,

    /* Particulas */
    DRIVER_ID_PARTISOL_2025 = 16,
    DRIVER_ID_BAM1020       = 17,

    DRIVER_ID_COUNT         = 18
} DriverId_t;

/* =========================================================
 * Capacidades del driver (bitmask)
 * ========================================================= */

#define DRV_CAP_RS232            (1UL << 0)
#define DRV_CAP_RS485_SINGLE     (1UL << 1)
#define DRV_CAP_RS485_MULTIDROP  (1UL << 2)
#define DRV_CAP_USB_CDC          (1UL << 3)
#define DRV_CAP_ETH              (1UL << 4)
#define DRV_CAP_CUSTOM_NODE_ID   (1UL << 5)
#define DRV_CAP_STREAMING        (1UL << 6)

#define DRIVER_SHORT_NAME_MAX    16U

/* =========================================================
 * Entrada de metadatos del catalogo
 * ========================================================= */

typedef struct
{
    DriverId_t            id;
    const SensorDriver_t *driver;
    char                  shortName[DRIVER_SHORT_NAME_MAX + 1U];
    const char           *cliKey;
    uint32_t              caps;
    uint16_t              defaultNodeId;
} DriverCatalogEntry_t;

/* =========================================================
 * API publica (sin asignacion dinamica)
 * ========================================================= */

const DriverCatalogEntry_t *DriverCatalog_GetEntry(DriverId_t id);

const SensorDriver_t *DriverCatalog_GetDriver(DriverId_t id);

const char *DriverCatalog_GetShortName(DriverId_t id);

DriverId_t DriverCatalog_FindByDriver(const SensorDriver_t *driver);

DriverId_t DriverCatalog_FindByName(const char *name);

bool DriverCatalog_IsCompatible(
    DriverId_t id,
    PortIndex_t port,
    PortTransportMode_t mode
);

uint16_t DriverCatalog_GetCount(void);

const DriverCatalogEntry_t *DriverCatalog_GetByIndex(uint16_t index);

#endif /* DRIVER_CATALOG_H */
