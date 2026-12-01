################################################################################
# Automatically-generated file. Do not edit!
# Toolchain: GNU Tools for STM32 (14.3.rel1)
################################################################################

# Add inputs and outputs from these tool invocations to the build variables 
C_SRCS += \
../Drivers/SD_SPI/sd_spi.c 

OBJS += \
./Drivers/SD_SPI/sd_spi.o 

C_DEPS += \
./Drivers/SD_SPI/sd_spi.d 


# Each subdirectory must supply rules for building sources it contributes
Drivers/SD_SPI/%.o Drivers/SD_SPI/%.su Drivers/SD_SPI/%.cyclo: ../Drivers/SD_SPI/%.c Drivers/SD_SPI/subdir.mk
	arm-none-eabi-gcc "$<" -mcpu=cortex-m33 -std=gnu11 -g3 -DDEBUG -DUSE_HAL_DRIVER -DSTM32H563xx -c -I../Core/Inc -I../Drivers/STM32H5xx_HAL_Driver/Inc -I../Drivers/STM32H5xx_HAL_Driver/Inc/Legacy -I../Drivers/BSP/STM32H5xx_Nucleo -I../Drivers/CMSIS/Device/ST/STM32H5xx/Include -I../Drivers/CMSIS/Include -I"C:/Users/josep/OneDrive/Escritorio/STMWorkSpace/PROJECTS/DATALOGGER/Drivers/FatFs" -I"C:/Users/josep/OneDrive/Escritorio/STMWorkSpace/PROJECTS/DATALOGGER/Drivers/SD_SPI" -I"C:/Users/josep/OneDrive/Escritorio/STMWorkSpace/PROJECTS/DATALOGGER/Drivers/STORAGE" -I"C:/Users/josep/OneDrive/Escritorio/STMWorkSpace/PROJECTS/DATALOGGER/Drivers/Sensors/Inc" -I"C:/Users/josep/OneDrive/Escritorio/STMWorkSpace/PROJECTS/DATALOGGER/Drivers/RTC_I2C" -O0 -ffunction-sections -fdata-sections -Wall -fstack-usage -fcyclomatic-complexity -MMD -MP -MF"$(@:%.o=%.d)" -MT"$@" --specs=nano.specs -mfpu=fpv5-sp-d16 -mfloat-abi=hard -mthumb -o "$@"

clean: clean-Drivers-2f-SD_SPI

clean-Drivers-2f-SD_SPI:
	-$(RM) ./Drivers/SD_SPI/sd_spi.cyclo ./Drivers/SD_SPI/sd_spi.d ./Drivers/SD_SPI/sd_spi.o ./Drivers/SD_SPI/sd_spi.su

.PHONY: clean-Drivers-2f-SD_SPI

