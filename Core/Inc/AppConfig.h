#ifndef APP_CONFIG_H
#define APP_CONFIG_H

#include "DriverCatalog.h"
#include "EthTransport.h"
#include "PortManager.h"

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct
{
    bool                active;
    DriverId_t          driverId;
    uint16_t            nodeId;
    bool                useCustomNodeId;
    PortTransportMode_t transportMode;
    PortEthEndpoint_t   ethEndpoint;
} AppPortConfig_t;

typedef struct
{
    AppPortConfig_t ports[TOTAL_PORTS];
    EthNetConfig_t  ethNet;
} AppConfig_t;

void AppConfig_Init(void);
void AppConfig_LoadDefaults(void);
bool AppConfig_SaveToNvm(void);
bool AppConfig_ResetToDefaultsAndSave(void);

const AppConfig_t *AppConfig_Get(void);
AppConfig_t *AppConfig_GetMutable(void);

bool AppConfig_GetPort(PortIndex_t port, AppPortConfig_t *out);
bool AppConfig_SetPort(PortIndex_t port, const AppPortConfig_t *cfg);

#ifdef __cplusplus
}
#endif

#endif /* APP_CONFIG_H */
