#include "AppConfig.h"
#include "ConfigNvm.h"
#include "EspLinkDispatch.h"

#include <stdio.h>
#include <string.h>

static AppConfig_t s_appConfig;

static bool AppConfig_HasNul(const char *buf, size_t cap)
{
    return (memchr(buf, '\0', cap) != NULL);
}

static bool AppConfig_IsWirelessValid(const WirelessConfig_t *w)
{
    if (w == NULL)
    {
        return false;
    }

    if (w->wifiMode > (uint8_t)WIFI_MODE_AP_STA)
    {
        return false;
    }

    if (!AppConfig_HasNul(w->wifiSsid, sizeof(w->wifiSsid)) ||
        !AppConfig_HasNul(w->wifiPass, sizeof(w->wifiPass)) ||
        !AppConfig_HasNul(w->bleName, sizeof(w->bleName)))
    {
        return false;
    }

    size_t ssidLen = strlen(w->wifiSsid);
    size_t passLen = strlen(w->wifiPass);
    size_t bleLen  = strlen(w->bleName);

    if (ssidLen == 0U)
    {
        return false;
    }

    if ((passLen > 0U) && (passLen < 8U))
    {
        return false;
    }

    if (bleLen == 0U)
    {
        return false;
    }

    return true;
}

static bool AppConfig_IsValid(const AppConfig_t *cfg)
{
    if (cfg == NULL)
    {
        return false;
    }

    for (uint8_t i = 0U; i < TOTAL_PORTS; i++)
    {
        const AppPortConfig_t *pc = &cfg->ports[i];

        if ((uint32_t)pc->driverId >= (uint32_t)DRIVER_ID_COUNT)
        {
            return false;
        }

        if ((pc->active || (pc->driverId != DRIVER_ID_NONE)) &&
            !DriverCatalog_IsCompatible(pc->driverId, (PortIndex_t)i, pc->transportMode))
        {
            return false;
        }
    }

    return AppConfig_IsWirelessValid(&cfg->wireless);
}

void AppConfig_Init(void)
{
    if (!ConfigNvm_Load(&s_appConfig) || !AppConfig_IsValid(&s_appConfig))
    {
        AppConfig_LoadDefaults();
    }
}

void AppConfig_InitWirelessDefaults(WirelessConfig_t *out)
{
    if (out == NULL)
    {
        return;
    }

    memset(out, 0, sizeof(*out));
    out->wifiEnabled = false;
    out->wifiMode    = (uint8_t)WIFI_MODE_AP;
    strncpy(out->wifiSsid, "DATALOGGER-AP", sizeof(out->wifiSsid) - 1U);
    strncpy(out->wifiPass, "Datalogger123", sizeof(out->wifiPass) - 1U);
    out->bleEnabled  = false;
    strncpy(out->bleName, "DATALOGGER-BLE", sizeof(out->bleName) - 1U);
}

void AppConfig_LoadDefaults(void)
{
    memset(&s_appConfig, 0, sizeof(s_appConfig));

    /* Modos de transporte por defecto para cada puerto lógico */
    for (uint8_t i = 0U; i < TOTAL_PORTS; i++)
    {
        s_appConfig.ports[i].active          = false;
        s_appConfig.ports[i].driverId        = DRIVER_ID_NONE;
        s_appConfig.ports[i].nodeId          = 0U;
        s_appConfig.ports[i].useCustomNodeId = false;
        s_appConfig.ports[i].transportMode   = PORT_MODE_RS232;
    }

    /* Todos los puertos RS-232, RS-485, USB y ETH inician apagados por defecto */

    /* Puertos RS-485 (inactivos por defecto) */
    s_appConfig.ports[PORT_485].transportMode   = PORT_MODE_RS485_GPIO_DE;
    s_appConfig.ports[PORT_485_2].transportMode = PORT_MODE_RS485_GPIO_DE;
    s_appConfig.ports[PORT_485_3].transportMode = PORT_MODE_RS485_GPIO_DE;

    /* Puerto USB CDC Host (inactivo por defecto) */
    s_appConfig.ports[PORT_USB].transportMode = PORT_MODE_USB_CDC;

    /* Puerto Ethernet TCP (inactivo por defecto, endpoint por defecto) */
    s_appConfig.ports[PORT_ETH].transportMode             = PORT_MODE_ETH_TCP;
    s_appConfig.ports[PORT_ETH].ethEndpoint.remoteIp[0]   = 192U;
    s_appConfig.ports[PORT_ETH].ethEndpoint.remoteIp[1]   = 168U;
    s_appConfig.ports[PORT_ETH].ethEndpoint.remoteIp[2]   = 1U;
    s_appConfig.ports[PORT_ETH].ethEndpoint.remoteIp[3]   = 100U;
    s_appConfig.ports[PORT_ETH].ethEndpoint.remotePort    = 5000U;
    s_appConfig.ports[PORT_ETH].ethEndpoint.localPort     = 0U;

    /* Configuración de red Ethernet estática por defecto */
    s_appConfig.ethNet.ip[0]      = 192U;
    s_appConfig.ethNet.ip[1]      = 168U;
    s_appConfig.ethNet.ip[2]      = 1U;
    s_appConfig.ethNet.ip[3]      = 50U;
    s_appConfig.ethNet.netmask[0] = 255U;
    s_appConfig.ethNet.netmask[1] = 255U;
    s_appConfig.ethNet.netmask[2] = 255U;
    s_appConfig.ethNet.netmask[3] = 0U;
    s_appConfig.ethNet.gateway[0] = 192U;
    s_appConfig.ethNet.gateway[1] = 168U;
    s_appConfig.ethNet.gateway[2] = 1U;
    s_appConfig.ethNet.gateway[3] = 1U;
    s_appConfig.ethNet.mac[0]     = 0x00U;
    s_appConfig.ethNet.mac[1]     = 0x80U;
    s_appConfig.ethNet.mac[2]     = 0xE1U;
    s_appConfig.ethNet.mac[3]     = 0x00U;
    s_appConfig.ethNet.mac[4]     = 0x00U;
    s_appConfig.ethNet.mac[5]     = 0x01U;

    AppConfig_InitWirelessDefaults(&s_appConfig.wireless);
}

const AppConfig_t *AppConfig_Get(void)
{
    return &s_appConfig;
}

AppConfig_t *AppConfig_GetMutable(void)
{
    return &s_appConfig;
}

bool AppConfig_GetPort(PortIndex_t port, AppPortConfig_t *out)
{
    if (((uint32_t)port >= TOTAL_PORTS) || (out == NULL))
    {
        return false;
    }

    *out = s_appConfig.ports[port];
    return true;
}

bool AppConfig_SetPort(PortIndex_t port, const AppPortConfig_t *cfg)
{
    if (((uint32_t)port >= TOTAL_PORTS) || (cfg == NULL))
    {
        return false;
    }

    if ((uint32_t)cfg->driverId >= (uint32_t)DRIVER_ID_COUNT)
    {
        return false;
    }

    if (cfg->active)
    {
        if (!DriverCatalog_IsCompatible(cfg->driverId, port, cfg->transportMode))
        {
            return false;
        }
    }

    if (cfg->useCustomNodeId)
    {
        const DriverCatalogEntry_t *entry = DriverCatalog_GetEntry(cfg->driverId);
        if ((entry == NULL) || ((entry->caps & DRV_CAP_CUSTOM_NODE_ID) == 0U))
        {
            printf("[CFG] Reject custom nodeId: port=%u drv=%u lacks capability\r\n",
                   (unsigned int)port,
                   (unsigned int)cfg->driverId);
            return false;
        }

        if ((cfg->driverId >= DRIVER_ID_THERMO_42C) &&
            (cfg->driverId <= DRIVER_ID_THERMO_49I) &&
            (cfg->nodeId > 127U))
        {
            printf("[CFG] Reject custom nodeId=%u: Thermo max is 127\r\n",
                   (unsigned int)cfg->nodeId);
            return false;
        }
    }

    s_appConfig.ports[port] = *cfg;
    return true;
}

bool AppConfig_GetWireless(WirelessConfig_t *out)
{
    if (out == NULL)
    {
        return false;
    }

    *out = s_appConfig.wireless;
    return true;
}

bool AppConfig_SetWireless(const WirelessConfig_t *cfg)
{
    if (!AppConfig_IsWirelessValid(cfg))
    {
        return false;
    }

    s_appConfig.wireless = *cfg;
    return true;
}

bool AppConfig_SaveToNvm(void)
{
    return ConfigNvm_Save(&s_appConfig);
}

bool AppConfig_ResetToDefaultsAndSave(void)
{
    AppConfig_LoadDefaults();
    bool saved = ConfigNvm_Save(&s_appConfig);
    if (saved)
    {
        EspLinkDispatch_NotifyWirelessCfgChanged();
    }
    return saved;
}
