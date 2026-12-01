#include "ds3231.h"

/* Dirección I2C de 7 bits (0x68) desplazada para HAL */
#define DS3231_I2C_ADDR         (0x68U << 1)
#define DS3231_I2C_TIMEOUT_MS   20U

/* Registros internos del DS3231 */
#define DS3231_REG_SECONDS      0x00U
#define DS3231_REG_CONTROL      0x0EU
#define DS3231_REG_STATUS       0x0FU
#define DS3231_REG_TEMP_MSB     0x11U

/* Máscaras de bits */
#define DS3231_STATUS_OSF       0x80U
#define DS3231_CTRL_EOSC        0x80U

static I2C_HandleTypeDef *rtc_hi2c = NULL;

static uint8_t DecToBcd(uint8_t val)
{
    return (uint8_t)(((val / 10U) << 4) | (val % 10U));
}

static uint8_t BcdToDec(uint8_t val)
{
    return (uint8_t)(((val >> 4) * 10U) + (val & 0x0FU));
}

DS3231_Status_t DS3231_Init(I2C_HandleTypeDef *hi2c)
{
    uint8_t statusReg = 0U;
    uint8_t ctrlReg = 0U;

    if (hi2c == NULL)
    {
        return DS3231_INVALID_PARAM;
    }

    rtc_hi2c = hi2c;

    /* Verificar presencia del dispositivo en el bus */
    if (HAL_I2C_IsDeviceReady(rtc_hi2c, DS3231_I2C_ADDR, 2U, DS3231_I2C_TIMEOUT_MS) != HAL_OK)
    {
        return DS3231_I2C_ERROR;
    }

    /* Asegurar que el oscilador esté habilitado (EOSC = 0) y SQW desactivado (INTCN = 1) */
    if (HAL_I2C_Mem_Read(rtc_hi2c, DS3231_I2C_ADDR, DS3231_REG_CONTROL,
                         I2C_MEMADD_SIZE_8BIT, &ctrlReg, 1U, DS3231_I2C_TIMEOUT_MS) != HAL_OK)
    {
        return DS3231_I2C_ERROR;
    }

    ctrlReg &= (uint8_t)(~DS3231_CTRL_EOSC);
    ctrlReg |= 0x04U; /* INTCN = 1 */

    if (HAL_I2C_Mem_Write(rtc_hi2c, DS3231_I2C_ADDR, DS3231_REG_CONTROL,
                          I2C_MEMADD_SIZE_8BIT, &ctrlReg, 1U, DS3231_I2C_TIMEOUT_MS) != HAL_OK)
    {
        return DS3231_I2C_ERROR;
    }

    /* Revisar bandera OSF (Oscillator Stop Flag) */
    if (HAL_I2C_Mem_Read(rtc_hi2c, DS3231_I2C_ADDR, DS3231_REG_STATUS,
                         I2C_MEMADD_SIZE_8BIT, &statusReg, 1U, DS3231_I2C_TIMEOUT_MS) != HAL_OK)
    {
        return DS3231_I2C_ERROR;
    }

    if ((statusReg & DS3231_STATUS_OSF) != 0U)
    {
        return DS3231_OSCILLATOR_STOPPED;
    }

    return DS3231_OK;
}

DS3231_Status_t DS3231_GetDateTime(DS3231_DateTime_t *dt)
{
    uint8_t raw[7];

    if ((rtc_hi2c == NULL) || (dt == NULL))
    {
        return DS3231_INVALID_PARAM;
    }

    if (HAL_I2C_Mem_Read(rtc_hi2c, DS3231_I2C_ADDR, DS3231_REG_SECONDS,
                         I2C_MEMADD_SIZE_8BIT, raw, sizeof(raw), DS3231_I2C_TIMEOUT_MS) != HAL_OK)
    {
        return DS3231_I2C_ERROR;
    }

    dt->seconds   = BcdToDec(raw[0] & 0x7FU);
    dt->minutes   = BcdToDec(raw[1] & 0x7FU);
    dt->hours     = BcdToDec(raw[2] & 0x3FU); /* Forzado a modo 24h */
    dt->dayOfWeek = BcdToDec(raw[3] & 0x07U);
    dt->day       = BcdToDec(raw[4] & 0x3FU);
    dt->month     = BcdToDec(raw[5] & 0x1FU);
    dt->year      = 2000U + (uint16_t)BcdToDec(raw[6]);

    return DS3231_OK;
}

DS3231_Status_t DS3231_SetDateTime(const DS3231_DateTime_t *dt)
{
    uint8_t raw[7];
    uint8_t statusReg = 0U;

    if ((rtc_hi2c == NULL) || (dt == NULL))
    {
        return DS3231_INVALID_PARAM;
    }

    if ((dt->seconds > 59U) || (dt->minutes > 59U) || (dt->hours > 23U) ||
        (dt->day < 1U) || (dt->day > 31U) || (dt->month < 1U) || (dt->month > 12U) ||
        (dt->year < 2000U) || (dt->year > 2099U))
    {
        return DS3231_INVALID_PARAM;
    }

    raw[0] = DecToBcd(dt->seconds);
    raw[1] = DecToBcd(dt->minutes);
    raw[2] = DecToBcd(dt->hours); /* Bit 6 en 0 = formato 24h */
    raw[3] = DecToBcd((dt->dayOfWeek >= 1U && dt->dayOfWeek <= 7U) ? dt->dayOfWeek : 1U);
    raw[4] = DecToBcd(dt->day);
    raw[5] = DecToBcd(dt->month);
    raw[6] = DecToBcd((uint8_t)(dt->year - 2000U));

    if (HAL_I2C_Mem_Write(rtc_hi2c, DS3231_I2C_ADDR, DS3231_REG_SECONDS,
                          I2C_MEMADD_SIZE_8BIT, raw, sizeof(raw), DS3231_I2C_TIMEOUT_MS) != HAL_OK)
    {
        return DS3231_I2C_ERROR;
    }

    /* Limpiar bandera OSF una vez configurada una hora válida */
    if (HAL_I2C_Mem_Read(rtc_hi2c, DS3231_I2C_ADDR, DS3231_REG_STATUS,
                         I2C_MEMADD_SIZE_8BIT, &statusReg, 1U, DS3231_I2C_TIMEOUT_MS) == HAL_OK)
    {
        statusReg &= (uint8_t)(~DS3231_STATUS_OSF);
        HAL_I2C_Mem_Write(rtc_hi2c, DS3231_I2C_ADDR, DS3231_REG_STATUS,
                          I2C_MEMADD_SIZE_8BIT, &statusReg, 1U, DS3231_I2C_TIMEOUT_MS);
    }

    return DS3231_OK;
}

DS3231_Status_t DS3231_GetTemperature(float *tempC)
{
    uint8_t raw[2];

    if ((rtc_hi2c == NULL) || (tempC == NULL))
    {
        return DS3231_INVALID_PARAM;
    }

    if (HAL_I2C_Mem_Read(rtc_hi2c, DS3231_I2C_ADDR, DS3231_REG_TEMP_MSB,
                         I2C_MEMADD_SIZE_8BIT, raw, sizeof(raw), DS3231_I2C_TIMEOUT_MS) != HAL_OK)
    {
        return DS3231_I2C_ERROR;
    }

    int8_t msb = (int8_t)raw[0];
    uint8_t lsb = raw[1] >> 6;

    *tempC = (float)msb + ((float)lsb * 0.25f);

    return DS3231_OK;
}