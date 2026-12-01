################################################################################
# Automatically-generated file. Do not edit!
# Toolchain: GNU Tools for STM32 (14.3.rel1)
################################################################################

# Add inputs and outputs from these tool invocations to the build variables 
C_SRCS += \
../Drivers/RTC_I2C/ds3231.c \
../Drivers/RTC_I2C/rtc_service.c 

OBJS += \
./Drivers/RTC_I2C/ds3231.o \
./Drivers/RTC_I2C/rtc_service.o 

C_DEPS += \
./Drivers/RTC_I2C/ds3231.d \
./Drivers/RTC_I2C/rtc_service.d 


# Each subdirectory must supply rules for building sources it contributes
Drivers/RTC_I2C/%.o Drivers/RTC_I2C/%.su Drivers/RTC_I2C/%.cyclo: ../Drivers/RTC_I2C/%.c Drivers/RTC_I2C/subdir.mk
	arm-none-eabi-gcc "$<" -mcpu=cortex-m33 -std=gnu11 -g3 -DDEBUG -DUSE_HAL_DRIVER -DSTM32H563xx -c -I../Core/Inc -I../Drivers/STM32H5xx_HAL_Driver/Inc -I../Drivers/STM32H5xx_HAL_Driver/Inc/Legacy -I../Drivers/BSP/STM32H5xx_Nucleo -I../Drivers/CMSIS/Device/ST/STM32H5xx/Include -I../Drivers/CMSIS/Include -I"C:/Users/josep/OneDrive/Escritorio/STMWorkSpace/PROJECTS/DATALOGGER/Drivers/FatFs" -I"C:/Users/josep/OneDrive/Escritorio/STMWorkSpace/PROJECTS/DATALOGGER/Drivers/SD_SPI" -I"C:/Users/josep/OneDrive/Escritorio/STMWorkSpace/PROJECTS/DATALOGGER/Drivers/STORAGE" -I"C:/Users/josep/OneDrive/Escritorio/STMWorkSpace/PROJECTS/DATALOGGER/Drivers/Sensors/Inc" -I"C:/Users/josep/OneDrive/Escritorio/STMWorkSpace/PROJECTS/DATALOGGER/Drivers/RTC_I2C" -O0 -ffunction-sections -fdata-sections -Wall -fstack-usage -fcyclomatic-complexity -MMD -MP -MF"$(@:%.o=%.d)" -MT"$@" --specs=nano.specs -mfpu=fpv5-sp-d16 -mfloat-abi=hard -mthumb -o "$@"

clean: clean-Drivers-2f-RTC_I2C

clean-Drivers-2f-RTC_I2C:
	-$(RM) ./Drivers/RTC_I2C/ds3231.cyclo ./Drivers/RTC_I2C/ds3231.d ./Drivers/RTC_I2C/ds3231.o ./Drivers/RTC_I2C/ds3231.su ./Drivers/RTC_I2C/rtc_service.cyclo ./Drivers/RTC_I2C/rtc_service.d ./Drivers/RTC_I2C/rtc_service.o ./Drivers/RTC_I2C/rtc_service.su

.PHONY: clean-Drivers-2f-RTC_I2C

