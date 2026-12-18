#ifndef ALARM_MANAGER_H
#define ALARM_MANAGER_H

#include "PortManager.h"

#include <stdbool.h>
#include <stdint.h>

/* =========================================================
 * Máscara de alarmas generales del sistema
 * ========================================================= */

typedef enum
{
    ALM_GEN_SD_MISSING   = (1U << 0),
    ALM_GEN_SD_WRITE_ERR = (1U << 1),
    ALM_GEN_QUEUE_FULL   = (1U << 2),
    ALM_GEN_RTC_INVALID  = (1U << 3),
    ALM_GEN_QUEUE_HIGH   = (1U << 4)
} AlarmGenBit_t;

/* =========================================================
 * Estado de alarma por puerto lógico (0 .. TOTAL_PORTS - 1)
 * ========================================================= */

typedef struct
{
    bool commTimeout;
    uint8_t commErrorType;
    uint32_t sensorMask;
    uint32_t rawCode;
    char summary[16];
    uint32_t lastUpdateTick;
} PortAlarmState_t;

/* =========================================================
 * Elemento de lista unificado para OLED y CLI
 * ========================================================= */

typedef struct
{
    bool isGeneral;
    uint8_t port;
    char label[22];
} AlarmListItem_t;

/* =========================================================
 * API pública
 * ========================================================= */

void AlarmManager_Init(void);
void AlarmManager_ClearAll(void);
void AlarmManager_ClearPort(uint8_t port);
void AlarmManager_Process(void);

void AlarmManager_ReportCommOk(uint8_t port);
void AlarmManager_ReportCommError(uint8_t port, uint8_t errorType);
void AlarmManager_ReportSensorStatus(uint8_t port,
                                     uint32_t sensorMask,
                                     uint32_t rawCode,
                                     const char *summary);

uint32_t AlarmManager_GetGeneralMask(void);
const PortAlarmState_t *AlarmManager_GetPortState(uint8_t port);
uint8_t AlarmManager_GetActiveCount(void);
uint8_t AlarmManager_BuildList(AlarmListItem_t *outItems, uint8_t maxItems);

#endif /* ALARM_MANAGER_H */
