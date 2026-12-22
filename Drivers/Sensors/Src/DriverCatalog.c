#include "DriverCatalog.h"
#include "ThermoDriver.h"
#include "APIDriver.h"
#include "PartisolDriver.h"
#include "BAM1020Driver.h"

#include <ctype.h>
#include <stddef.h>

/* =========================================================
 * Capacidades comunes por familia
 * ========================================================= */

#define DRV_CAPS_POLLING_MULTIDROP \
    (DRV_CAP_RS232 | DRV_CAP_RS485_SINGLE | DRV_CAP_RS485_MULTIDROP | \
     DRV_CAP_USB_CDC | DRV_CAP_ETH | DRV_CAP_CUSTOM_NODE_ID)

#define DRV_CAPS_PARTISOL \
    (DRV_CAP_RS232 | DRV_CAP_RS485_SINGLE | DRV_CAP_USB_CDC | \
     DRV_CAP_ETH | DRV_CAP_STREAMING)

#define DRV_CAPS_BAM1020 \
    (DRV_CAP_RS232 | DRV_CAP_RS485_SINGLE | DRV_CAP_USB_CDC | DRV_CAP_ETH)

/* =========================================================
 * Tabla estatica del catalogo de drivers
 * ========================================================= */

static const DriverCatalogEntry_t driverCatalog[] =
{
    /* Thermo serie C/i */
    {
        .id            = DRIVER_ID_THERMO_42C,
        .driver        = &Thermo42C_Driver,
        .shortName     = "Thermo 42C",
        .cliKey        = "th42c",
        .caps          = DRV_CAPS_POLLING_MULTIDROP,
        .defaultNodeId = 42U
    },
    {
        .id            = DRIVER_ID_THERMO_43C,
        .driver        = &Thermo43C_Driver,
        .shortName     = "Thermo 43C",
        .cliKey        = "th43c",
        .caps          = DRV_CAPS_POLLING_MULTIDROP,
        .defaultNodeId = 43U
    },
    {
        .id            = DRIVER_ID_THERMO_48C,
        .driver        = &Thermo48C_Driver,
        .shortName     = "Thermo 48C",
        .cliKey        = "th48c",
        .caps          = DRV_CAPS_POLLING_MULTIDROP,
        .defaultNodeId = 48U
    },
    {
        .id            = DRIVER_ID_THERMO_48I,
        .driver        = &Thermo48I_Driver,
        .shortName     = "Thermo 48I",
        .cliKey        = "th48i",
        .caps          = DRV_CAPS_POLLING_MULTIDROP,
        .defaultNodeId = 49U
    },
    {
        .id            = DRIVER_ID_THERMO_49C,
        .driver        = &Thermo49C_Driver,
        .shortName     = "Thermo 49C",
        .cliKey        = "th49c",
        .caps          = DRV_CAPS_POLLING_MULTIDROP,
        .defaultNodeId = 49U
    },
    {
        .id            = DRIVER_ID_THERMO_49I,
        .driver        = &Thermo49I_Driver,
        .shortName     = "Thermo 49I",
        .cliKey        = "th49i",
        .caps          = DRV_CAPS_POLLING_MULTIDROP,
        .defaultNodeId = 50U
    },

    /* Teledyne API */
    {
        .id            = DRIVER_ID_API_400A,
        .driver        = &API400A_Driver,
        .shortName     = "API 400A",
        .cliKey        = "api400a",
        .caps          = DRV_CAPS_POLLING_MULTIDROP,
        .defaultNodeId = 400U
    },
    {
        .id            = DRIVER_ID_API_400E,
        .driver        = &API400E_Driver,
        .shortName     = "API 400E",
        .cliKey        = "api400e",
        .caps          = DRV_CAPS_POLLING_MULTIDROP,
        .defaultNodeId = 400U
    },
    {
        .id            = DRIVER_ID_API_100A,
        .driver        = &API100A_Driver,
        .shortName     = "API 100A",
        .cliKey        = "api100a",
        .caps          = DRV_CAPS_POLLING_MULTIDROP,
        .defaultNodeId = 100U
    },
    {
        .id            = DRIVER_ID_API_201A,
        .driver        = &API201A_Driver,
        .shortName     = "API 201A",
        .cliKey        = "api201a",
        .caps          = DRV_CAPS_POLLING_MULTIDROP,
        .defaultNodeId = 201U
    },
    {
        .id            = DRIVER_ID_API_300EU,
        .driver        = &API300EU_Driver,
        .shortName     = "API 300EU",
        .cliKey        = "api300eu",
        .caps          = DRV_CAPS_POLLING_MULTIDROP,
        .defaultNodeId = 300U
    },
    {
        .id            = DRIVER_ID_API_300E,
        .driver        = &API300E_Driver,
        .shortName     = "API 300E",
        .cliKey        = "api300e",
        .caps          = DRV_CAPS_POLLING_MULTIDROP,
        .defaultNodeId = 300U
    },
    {
        .id            = DRIVER_ID_API_200E,
        .driver        = &API200E_Driver,
        .shortName     = "API 200E",
        .cliKey        = "api200e",
        .caps          = DRV_CAPS_POLLING_MULTIDROP,
        .defaultNodeId = 200U
    },
    {
        .id            = DRIVER_ID_API_200EU,
        .driver        = &API200EU_Driver,
        .shortName     = "API 200EU",
        .cliKey        = "api200eu",
        .caps          = DRV_CAPS_POLLING_MULTIDROP,
        .defaultNodeId = 200U
    },
    {
        .id            = DRIVER_ID_API_101A,
        .driver        = &API101A_Driver,
        .shortName     = "API 101A",
        .cliKey        = "api101a",
        .caps          = DRV_CAPS_POLLING_MULTIDROP,
        .defaultNodeId = 101U
    },

    /* Particulas */
    {
        .id            = DRIVER_ID_PARTISOL_2025,
        .driver        = &Partisol2025_Driver,
        .shortName     = "Partisol 2025",
        .cliKey        = "partisol",
        .caps          = DRV_CAPS_PARTISOL,
        .defaultNodeId = 0U
    },
    {
        .id            = DRIVER_ID_BAM1020,
        .driver        = &BAM1020_Driver,
        .shortName     = "BAM-1020",
        .cliKey        = "bam1020",
        .caps          = DRV_CAPS_BAM1020,
        .defaultNodeId = 0U
    }
};

#define DRIVER_CATALOG_COUNT \
    ((uint16_t)(sizeof(driverCatalog) / sizeof(driverCatalog[0])))

/* =========================================================
 * Helpers privados
 * ========================================================= */

static bool DriverCatalog_StrCaseEq(const char *a, const char *b)
{
    if ((a == NULL) || (b == NULL))
    {
        return false;
    }

    while ((*a != '\0') && (*b != '\0'))
    {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b))
        {
            return false;
        }
        a++;
        b++;
    }

    return (*a == '\0') && (*b == '\0');
}

/* =========================================================
 * API publica
 * ========================================================= */

const DriverCatalogEntry_t *DriverCatalog_GetEntry(DriverId_t id)
{
    if ((id == DRIVER_ID_NONE) || ((uint32_t)id >= (uint32_t)DRIVER_ID_COUNT))
    {
        return NULL;
    }

    for (uint16_t i = 0U; i < DRIVER_CATALOG_COUNT; i++)
    {
        if (driverCatalog[i].id == id)
        {
            return &driverCatalog[i];
        }
    }

    return NULL;
}

const SensorDriver_t *DriverCatalog_GetDriver(DriverId_t id)
{
    const DriverCatalogEntry_t *entry = DriverCatalog_GetEntry(id);

    return (entry != NULL) ? entry->driver : NULL;
}

const char *DriverCatalog_GetShortName(DriverId_t id)
{
    const DriverCatalogEntry_t *entry = DriverCatalog_GetEntry(id);

    return (entry != NULL) ? entry->shortName : NULL;
}

DriverId_t DriverCatalog_FindByDriver(const SensorDriver_t *driver)
{
    if (driver == NULL)
    {
        return DRIVER_ID_NONE;
    }

    for (uint16_t i = 0U; i < DRIVER_CATALOG_COUNT; i++)
    {
        if (driverCatalog[i].driver == driver)
        {
            return driverCatalog[i].id;
        }
    }

    return DRIVER_ID_NONE;
}

DriverId_t DriverCatalog_FindByName(const char *name)
{
    if ((name == NULL) || (name[0] == '\0'))
    {
        return DRIVER_ID_NONE;
    }

    for (uint16_t i = 0U; i < DRIVER_CATALOG_COUNT; i++)
    {
        if (DriverCatalog_StrCaseEq(name, driverCatalog[i].cliKey) ||
            DriverCatalog_StrCaseEq(name, driverCatalog[i].shortName))
        {
            return driverCatalog[i].id;
        }
    }

    return DRIVER_ID_NONE;
}

bool DriverCatalog_IsCompatible(
    DriverId_t id,
    PortIndex_t port,
    PortTransportMode_t mode
)
{
    const DriverCatalogEntry_t *entry = DriverCatalog_GetEntry(id);

    if ((entry == NULL) || ((uint32_t)port >= TOTAL_PORTS))
    {
        return false;
    }

    /* Validar correspondencia basica entre puerto fisico/logico y modo */
    if ((port <= PORT_5) && (mode != PORT_MODE_RS232))
    {
        return false;
    }
    if (((port == PORT_485) || (port == PORT_485_2) || (port == PORT_485_3)) &&
        (mode != PORT_MODE_RS485_GPIO_DE) && (mode != PORT_MODE_RS485_RX_ONLY))
    {
        return false;
    }
    if ((port == PORT_USB) && (mode != PORT_MODE_USB_CDC))
    {
        return false;
    }
    if ((port != PORT_USB) && (mode == PORT_MODE_USB_CDC))
    {
        return false;
    }
    if ((port == PORT_ETH) &&
        (mode != PORT_MODE_ETH_TCP) && (mode != PORT_MODE_ETH_UDP))
    {
        return false;
    }
    if ((port != PORT_ETH) &&
        ((mode == PORT_MODE_ETH_TCP) || (mode == PORT_MODE_ETH_UDP)))
    {
        return false;
    }

    switch (mode)
    {
        case PORT_MODE_RS232:
            return (entry->caps & DRV_CAP_RS232) != 0U;

        case PORT_MODE_RS485_GPIO_DE:
            if ((port == PORT_485_2) || (port == PORT_485_3))
            {
                return (entry->caps & DRV_CAP_RS485_MULTIDROP) != 0U;
            }
            return (entry->caps & (DRV_CAP_RS485_SINGLE | DRV_CAP_RS485_MULTIDROP)) != 0U;

        case PORT_MODE_RS485_RX_ONLY:
            if ((port == PORT_485_2) || (port == PORT_485_3))
            {
                return false;
            }
            return (entry->caps & (DRV_CAP_RS485_SINGLE | DRV_CAP_STREAMING)) ==
                   (DRV_CAP_RS485_SINGLE | DRV_CAP_STREAMING);

        case PORT_MODE_USB_CDC:
            return (entry->caps & DRV_CAP_USB_CDC) != 0U;

        case PORT_MODE_ETH_TCP:
        case PORT_MODE_ETH_UDP:
            return (entry->caps & DRV_CAP_ETH) != 0U;

        default:
            return false;
    }
}

uint16_t DriverCatalog_GetCount(void)
{
    return DRIVER_CATALOG_COUNT;
}

const DriverCatalogEntry_t *DriverCatalog_GetByIndex(uint16_t index)
{
    if (index >= DRIVER_CATALOG_COUNT)
    {
        return NULL;
    }

    return &driverCatalog[index];
}
