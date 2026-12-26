#include "AppCore.h"

#include "main.h"
#include "AppConfig.h"
#include "DriverCatalog.h"
#include "PortManager.h"
#include "storage.h"
#include "ThermoDriver.h"
#include "APIDriver.h"
#include "data_security.h"
#include "ff.h"
#include "rtc_service.h"
#include "ux_api.h"
#include "UsbTransport.h"
#include "EthTransport.h"
#include "ConsoleCli.h"
#include "Ssd1315Oled.h"
#include "UiButtons.h"
#include "OledUi.h"
#include "AlarmManager.h"
#include "EspLink.h"
#include "EspLinkDispatch.h"

#include <stddef.h>
#include <stdio.h>

/* =========================================================
 * Configuración y estado de aplicación
 * ========================================================= */

#define BUTTON_DEBOUNCE_MS    200U
#define HIL_AUTO_START        0
#define USBX_BYTE_POOL_SIZE   (16U * 1024U)

typedef void (*AppHookFn_t)(void);

extern I2C_HandleTypeDef hi2c1;

static uint8_t ux_byte_pool_buffer[USBX_BYTE_POOL_SIZE] __attribute__((aligned(4)));

/* Estado de control de adquisición (no-static para inspección GDB en debug-crash) */
#if HIL_AUTO_START
bool sdReady = true;
volatile bool acquisitionActive = true;
#else
bool sdReady = false;
volatile bool acquisitionActive = false;
#endif

static bool s_sdSafeToRemove = false;
static bool s_lastAcquisitionState = false;
static volatile uint32_t s_lastButtonPressTick = 0U;
static volatile bool s_userButtonPending = false;

static AppHookFn_t s_initHooks[TOTAL_PORTS];
static uint8_t s_initHookCount = 0U;
static AppHookFn_t s_tickHooks[TOTAL_PORTS];
static uint8_t s_tickHookCount = 0U;
static bool s_usbPortActive = false;
static bool s_ethPortActive = false;
static bool s_usbxInitialized = false;
static bool s_ethInitialized = false;

/* =========================================================
 * Helpers internos
 * ========================================================= */

DWORD get_fattime(void)
{
    Storage_DateTime_t dt;

    if (!Storage_GetDateTime(&dt))
    {
        /* Fallback válido para FatFs (1980-01-01 00:00:00) */
        return ((DWORD)0U << 25) | ((DWORD)1U << 21) | ((DWORD)1U << 16);
    }

    uint32_t year = (dt.year >= 1980U) ? (dt.year - 1980U) : 0U;

    return ((DWORD)year << 25) |
           ((DWORD)dt.month << 21) |
           ((DWORD)dt.day << 16) |
           ((DWORD)dt.hours << 11) |
           ((DWORD)dt.minutes << 5) |
           ((DWORD)(dt.seconds >> 1));
}

static void UpdateSystemStatusLeds(bool isRunning, bool isSdOk)
{
    if (isSdOk)
    {
        BSP_LED_Off(LED_RED);
    }
    else
    {
        BSP_LED_On(LED_RED);
    }

    if (isRunning)
    {
        BSP_LED_On(LED_GREEN);
        BSP_LED_Off(LED_YELLOW);
    }
    else
    {
        BSP_LED_Off(LED_GREEN);
        BSP_LED_On(LED_YELLOW);
    }
}

static void AppCore_AddUniqueHook(AppHookFn_t *list, uint8_t *count, uint8_t maxCount, AppHookFn_t fn)
{
    if (fn == NULL)
    {
        return;
    }

    for (uint8_t i = 0U; i < *count; i++)
    {
        if (list[i] == fn)
        {
            return;
        }
    }

    if (*count < maxCount)
    {
        list[*count] = fn;
        (*count)++;
    }
}

static void AppCore_DetectActiveModules(const AppConfig_t *cfg)
{
    s_initHookCount = 0U;
    s_tickHookCount = 0U;
    s_usbPortActive = false;
    s_ethPortActive = false;

    if (cfg == NULL)
    {
        return;
    }

    for (uint8_t i = 0U; i < TOTAL_PORTS; i++)
    {
        const AppPortConfig_t *pc = &cfg->ports[i];
        if (!pc->active)
        {
            continue;
        }

        if (!DriverCatalog_IsCompatible(pc->driverId, (PortIndex_t)i, pc->transportMode))
        {
            continue;
        }

        const SensorDriver_t *drv = DriverCatalog_GetDriver(pc->driverId);
        if (drv == NULL)
        {
            continue;
        }

        AppCore_AddUniqueHook(s_initHooks, &s_initHookCount, TOTAL_PORTS, drv->Init);
        AppCore_AddUniqueHook(s_tickHooks, &s_tickHookCount, TOTAL_PORTS, drv->Tick);

        if ((PortIndex_t)i == PORT_USB)
        {
            s_usbPortActive = true;
        }

        if ((PortIndex_t)i == PORT_ETH)
        {
            s_ethPortActive = true;
        }
    }
}

/* =========================================================
 * API pública
 * ========================================================= */

void AppCore_ApplyConfig(void)
{
    /* Garantizar transición segura a PAUSE antes de reconfigurar puertos */
    if (acquisitionActive || s_lastAcquisitionState)
    {
        acquisitionActive = false;
        s_lastAcquisitionState = false;
        PortManager_OnPause();
        DataSecurity_ForceFlushAllDrivers();
        UpdateSystemStatusLeds(false, sdReady);
    }

    const AppConfig_t *cfg = AppConfig_Get();

    AppCore_DetectActiveModules(cfg);

    PortManager_ResetAll();
    DataSecurity_ClearDriverRefs();
    for (uint8_t i = 0U; i < TOTAL_PORTS; i++)
    {
        AlarmManager_ClearPort(i);
    }

    EspLinkDispatch_NotifyWirelessCfgChanged();

    /* Inicialización selectiva y genérica de drivers activos */
    for (uint8_t i = 0U; i < s_initHookCount; i++)
    {
        s_initHooks[i]();
    }

    for (uint8_t i = 0U; i <= (uint8_t)PORT_5; i++)
    {
        if (cfg->ports[i].active &&
            DriverCatalog_IsCompatible(cfg->ports[i].driverId, (PortIndex_t)i, cfg->ports[i].transportMode))
        {
            PortManager_ConfigureTransport(
                (PortIndex_t)i,
                PORT_MODE_RS232,
                NULL,
                0U
            );
        }
    }

    const PortIndex_t rs485Ports[] = {PORT_485, PORT_485_2, PORT_485_3};
    for (size_t i = 0U; i < (sizeof(rs485Ports) / sizeof(rs485Ports[0])); i++)
    {
        PortIndex_t p = rs485Ports[i];
        PortTransportMode_t mode = cfg->ports[p].active
            ? cfg->ports[p].transportMode
            : PORT_MODE_RS485_GPIO_DE;
        PortManager_ConfigureTransport(p, mode, RS485_DE_GPIO_Port, RS485_DE_Pin);
    }

    if (s_usbPortActive)
    {
        if (!s_usbxInitialized)
        {
            if (ux_system_initialize(ux_byte_pool_buffer, USBX_BYTE_POOL_SIZE, UX_NULL, 0U) != UX_SUCCESS)
            {
                Error_Handler();
            }

            if (!UsbTransport_Init())
            {
                Error_Handler();
            }

            s_usbxInitialized = true;
        }

        PortManager_ConfigureTransport(
            PORT_USB,
            PORT_MODE_USB_CDC,
            NULL,
            0U
        );
    }

    if (s_ethPortActive)
    {
        if (!s_ethInitialized)
        {
            if (!EthTransport_Init())
            {
                Error_Handler();
            }

            s_ethInitialized = true;
        }

        EthTransport_ConfigureNet(&cfg->ethNet);

        PortManager_ConfigureTransport(
            PORT_ETH,
            cfg->ports[PORT_ETH].transportMode,
            NULL,
            0U
        );

        PortManager_ConfigureEthEndpoint(PORT_ETH, &cfg->ports[PORT_ETH].ethEndpoint);
    }

    /* Registrar puertos activos, aplicar Node ID personalizado y sincronizar DataSecurity */
    for (uint8_t i = 0U; i < TOTAL_PORTS; i++)
    {
        const AppPortConfig_t *pc = &cfg->ports[i];
        if (!pc->active)
        {
            continue;
        }

        if (!DriverCatalog_IsCompatible(pc->driverId, (PortIndex_t)i, pc->transportMode))
        {
            printf("[APP] Incompatible port %u cfg\r\n", (unsigned int)i);
            continue;
        }

        const SensorDriver_t *drv = DriverCatalog_GetDriver(pc->driverId);
        if (drv == NULL)
        {
            continue;
        }

        if (pc->useCustomNodeId)
        {
            const DriverCatalogEntry_t *entry = DriverCatalog_GetEntry(pc->driverId);
            if ((entry == NULL) || ((entry->caps & DRV_CAP_CUSTOM_NODE_ID) == 0U))
            {
                printf("[APP] Ignore custom nodeId: port=%u drv=%u lacks capability\r\n",
                       (unsigned int)i,
                       (unsigned int)pc->driverId);
            }
            else if ((pc->driverId >= DRIVER_ID_THERMO_42C) &&
                     (pc->driverId <= DRIVER_ID_THERMO_49I))
            {
                if (pc->nodeId > 127U)
                {
                    printf("[APP] Ignore invalid Thermo nodeId=%u on port=%u (max 127)\r\n",
                           (unsigned int)pc->nodeId,
                           (unsigned int)i);
                }
                else
                {
                    ThermoDriver_SetPortDeviceId(i, (uint8_t)pc->nodeId);
                }
            }
            else if ((pc->driverId >= DRIVER_ID_API_400A) &&
                     (pc->driverId <= DRIVER_ID_API_101A))
            {
                APIDriver_SetPortDeviceId(i, pc->nodeId);
            }
        }

        if (!PortManager_RegisterPort((PortIndex_t)i, drv))
        {
            Error_Handler();
        }

        DataSecurity_RegisterDriverRef(drv);
    }
}

void AppCore_Init(void)
{
    /* Initialize RTC Service (DS3231) */
    RTC_Service_Init(&hi2c1);

    /* Initialize OLED SSD1315/SSD1306 (I2C1 compartido con DS3231) */
    (void)Ssd1315_Init(&hi2c1);

    /* Initialize 4 physical UI navigation buttons */
    UiButtons_Init();

    /* Initialize Central Alarm Manager */
    AlarmManager_Init();

    /* Initialize OLED UI state machine */
    OledUi_Init();

    /* Initialize Storage */
    Storage_Status_t storageStatus = Storage_Init();

    if ((storageStatus == STORAGE_SD_ERROR) ||
        (storageStatus == STORAGE_MOUNT_ERROR))
    {
        sdReady = false;
        BSP_LED_On(LED_RED);
    }
    else if (storageStatus != STORAGE_OK)
    {
        Error_Handler();
    }
    else
    {
        sdReady = true;
        BSP_LED_Off(LED_RED);
    }

    /* Initialize DataSecurity (cola CSV + SD) */
    DataSecurity_Init();

    /* Initialize PortManager */
    PortManager_Init();

    /* Initialize AppConfig (NVM con fallback a defaults) y aplicar al runtime */
    AppConfig_Init();

    acquisitionActive = false;
    s_lastAcquisitionState = false;
    AppCore_ApplyConfig();
    EspLink_Init();

    setvbuf(stdout, NULL, _IONBF, 0);
    printf("[BOOT] SD=%d RTC_Valid=%d\r\n", sdReady ? 1 : 0, RTC_Service_IsTimeValid() ? 1 : 0);

#if HIL_AUTO_START
    acquisitionActive = true;
#else
    acquisitionActive = false;
#endif
    s_lastAcquisitionState = acquisitionActive;
    s_userButtonPending = false;
    s_sdSafeToRemove = false;
    UpdateSystemStatusLeds(s_lastAcquisitionState, sdReady);
}

void AppCore_Process(void)
{
    ConsoleCli_Process();
    EspLink_Process();
    RTC_Service_Process();
    UiButtons_Process();
    OledUi_Process();
    Ssd1315_FlushStep();

    if (s_userButtonPending)
    {
        uint32_t primask = __get_PRIMASK();
        __disable_irq();
        bool userButtonPressed = s_userButtonPending;
        s_userButtonPending = false;
        __set_PRIMASK(primask);

        if (userButtonPressed)
        {
            acquisitionActive = !acquisitionActive;
        }
    }

    bool currentAcquisitionState = acquisitionActive;

    if (currentAcquisitionState != s_lastAcquisitionState)
    {
        if (currentAcquisitionState)
        {
            /* Transición PAUSA -> ACTIVO: remontar solo si estaba desmontada o en error */
            if (!sdReady || s_sdSafeToRemove || DataSecurity_HasStorageAlarm())
            {
                Storage_Status_t remountStatus = Storage_Remount();

                if ((remountStatus == STORAGE_SD_ERROR) ||
                    (remountStatus == STORAGE_MOUNT_ERROR))
                {
                    sdReady = false;
                    acquisitionActive = false;
                    currentAcquisitionState = false;
                    printf("[STATE] PAUSE -> RUN failed (remount=%d)\r\n", (int)remountStatus);
                }
                else if (remountStatus == STORAGE_OK)
                {
                    sdReady = true;
                    s_sdSafeToRemove = false;
                    DataSecurity_InvalidateHeaderCache();
                    PortManager_OnResume();
                    printf("[STATE] PAUSE -> RUN (remount OK)\r\n");
                }
            }
            else
            {
                PortManager_OnResume();
                printf("[STATE] PAUSE -> RUN\r\n");
            }
        }
        else
        {
            /* Transición ACTIVO -> PAUSA: abortar UART activas y guardar promedio parcial */
            PortManager_OnPause();
            DataSecurity_ForceFlushAllDrivers();
            printf("[STATE] RUN -> PAUSE\r\n");
        }

        s_lastAcquisitionState = currentAcquisitionState;
        UpdateSystemStatusLeds(currentAcquisitionState, sdReady);
    }

    if (currentAcquisitionState && sdReady)
    {
        PortManager_Process();
    }
    else
    {
        PortManager_ProcessCustomCmd();
    }

    if (s_usbPortActive && !(currentAcquisitionState && sdReady))
    {
        UsbTransport_Process();
    }

    if (s_ethPortActive && !(currentAcquisitionState && sdReady))
    {
        EthTransport_Process();
    }

    for (uint8_t i = 0U; i < s_tickHookCount; i++)
    {
        s_tickHooks[i]();
    }

    /* En RUN (flushAll == false) se acumula y se escribe por lotes;
       en PAUSE (flushAll == true) se vacía toda la cola de inmediato. */
    DataSecurity_Process(!currentAcquisitionState);
    {
        DataSecurity_Status_t ds = DataSecurity_GetStatus();
        if (!ds.sd_ready)
        {
            sdReady = false;
        }
    }
    AlarmManager_Process();

    /* Forzar pausa automática solo si la cola sigue llena tras intentar guardar */
    if (acquisitionActive && DataSecurity_IsQueueFull())
    {
        acquisitionActive = false;
        printf("[SD] Auto-pause (queue full)\r\n");
    }

    /* Desmontar limpiamente cuando entra en pausa y se vacía la cola */
    if (!currentAcquisitionState && sdReady && !s_sdSafeToRemove && DataSecurity_IsQueueEmpty())
    {
        Storage_DeInit();
        DataSecurity_InvalidateHeaderCache();
        s_sdSafeToRemove = true;
        printf("[SD] Safe to remove (unmounted)\r\n");
    }

    if (!sdReady || DataSecurity_HasStorageAlarm())
    {
        BSP_LED_On(LED_RED);
    }
    else
    {
        BSP_LED_Off(LED_RED);
    }
}

void AppCore_OnUserButton(void)
{
    uint32_t now = HAL_GetTick();

    if ((uint32_t)(now - s_lastButtonPressTick) >= BUTTON_DEBOUNCE_MS)
    {
        s_lastButtonPressTick = now;
        s_userButtonPending = true;
    }
}

void AppCore_RequestRunState(bool run)
{
    acquisitionActive = run;
}

bool AppCore_IsAcquisitionActive(void)
{
    return acquisitionActive;
}

bool AppCore_IsSdReady(void)
{
    return sdReady;
}
