#ifndef RTC_SERVICE_H
#define RTC_SERVICE_H

#include "ds3231.h"
#include <stdint.h>
#include <stdbool.h>

/* Inicializa el DS3231 y sincroniza el reloj maestro en RAM */
bool RTC_Service_Init(I2C_HandleTypeDef *hi2c);

/* Llamar en el while(1): actualiza el reloj local y resincroniza cada 1 hora */
void RTC_Service_Process(void);

/* Ajusta la hora tanto en el DS3231 físico como en la caché RAM */
bool RTC_Service_SetDateTime(const DS3231_DateTime_t *dt);

/* Lectura instantánea (0 tráfico I2C) */
void RTC_Service_GetDateTime(DS3231_DateTime_t *dt);

/* Retorna segundos Unix (Epoch desde 1970-01-01 00:00:00) para ventanas exactas */
uint32_t RTC_Service_GetEpoch(void);

/* Formatea "YYYY-MM-DD HH:MM:SS" (buffer mínimo de 20 bytes) */
void RTC_Service_FormatISO(char *buffer, uint16_t maxLen);

/* Indica si el reloj tiene hora confiable */
bool RTC_Service_IsTimeValid(void);

#endif /* RTC_SERVICE_H */