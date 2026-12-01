#ifndef DS3231_H
#define DS3231_H

#include "stm32h5xx_hal.h"
#include <stdint.h>
#include <stdbool.h>

typedef struct
{
    uint8_t seconds;    /* 0 - 59 */
    uint8_t minutes;    /* 0 - 59 */
    uint8_t hours;      /* 0 - 23 (formato 24h) */
    uint8_t dayOfWeek;  /* 1 - 7 */
    uint8_t day;        /* 1 - 31 */
    uint8_t month;      /* 1 - 12 */
    uint16_t year;      /* 2000 - 2099 */

} DS3231_DateTime_t;

typedef enum
{
    DS3231_OK = 0,
    DS3231_I2C_ERROR,
    DS3231_OSCILLATOR_STOPPED, /* Batería agotada o primera inicialización */
    DS3231_INVALID_PARAM

} DS3231_Status_t;

DS3231_Status_t DS3231_Init(I2C_HandleTypeDef *hi2c);

DS3231_Status_t DS3231_GetDateTime(DS3231_DateTime_t *dt);

DS3231_Status_t DS3231_SetDateTime(const DS3231_DateTime_t *dt);

DS3231_Status_t DS3231_GetTemperature(float *tempC);

#endif /* DS3231_H */