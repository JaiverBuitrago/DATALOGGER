#include "AppConfig.h"
#include "ConfigNvm.h"

#include <string.h>

static AppConfig_t s_appConfig;

void AppConfig_Init(void)
{
    if (!ConfigNvm_Load(&s_appConfig))
    {
        AppConfig_LoadDefaults();
    }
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

    /* Puertos RS-232 activos por defecto (equivalente a portConfiguration[] inicial) */
    s_appConfig.ports[PORT_2].active   = true;
    s_appConfig.ports[PORT_2].driverId = DRIVER_ID_API_400A;

    s_appConfig.ports[PORT_3].active   = true;
    s_appConfig.ports[PORT_3].driverId = DRIVER_ID_THERMO_42C;

    s_appConfig.ports[PORT_4].active   = true;
    s_appConfig.ports[PORT_4].driverId = DRIVER_ID_PARTISOL_2025;

    s_appConfig.ports[PORT_5].active   = true;
    s_appConfig.ports[PORT_5].driverId = DRIVER_ID_BAM1020;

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

    s_appConfig.ports[port] = *cfg;
    return true;
}

bool AppConfig_SaveToNvm(void)
{
    return ConfigNvm_Save(&s_appConfig);
}

bool AppConfig_ResetToDefaultsAndSave(void)
{
    AppConfig_LoadDefaults();
    return ConfigNvm_Save(&s_appConfig);
}
