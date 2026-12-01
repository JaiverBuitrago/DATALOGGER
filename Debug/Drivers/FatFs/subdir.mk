################################################################################
# Automatically-generated file. Do not edit!
# Toolchain: GNU Tools for STM32 (14.3.rel1)
################################################################################

# Add inputs and outputs from these tool invocations to the build variables 
C_SRCS += \
../Drivers/FatFs/diskio.c \
../Drivers/FatFs/ff.c \
../Drivers/FatFs/ffsystem.c \
../Drivers/FatFs/ffunicode.c 

OBJS += \
./Drivers/FatFs/diskio.o \
./Drivers/FatFs/ff.o \
./Drivers/FatFs/ffsystem.o \
./Drivers/FatFs/ffunicode.o 

C_DEPS += \
./Drivers/FatFs/diskio.d \
./Drivers/FatFs/ff.d \
./Drivers/FatFs/ffsystem.d \
./Drivers/FatFs/ffunicode.d 


# Each subdirectory must supply rules for building sources it contributes
Drivers/FatFs/%.o Drivers/FatFs/%.su Drivers/FatFs/%.cyclo: ../Drivers/FatFs/%.c Drivers/FatFs/subdir.mk
	arm-none-eabi-gcc "$<" -mcpu=cortex-m33 -std=gnu11 -g3 -DDEBUG -DUSE_HAL_DRIVER -DSTM32H563xx -c -I../Core/Inc -I../Drivers/STM32H5xx_HAL_Driver/Inc -I../Drivers/STM32H5xx_HAL_Driver/Inc/Legacy -I../Drivers/BSP/STM32H5xx_Nucleo -I../Drivers/CMSIS/Device/ST/STM32H5xx/Include -I../Drivers/CMSIS/Include -I"C:/Users/josep/OneDrive/Escritorio/STMWorkSpace/PROJECTS/DATALOGGER/Drivers/FatFs" -I"C:/Users/josep/OneDrive/Escritorio/STMWorkSpace/PROJECTS/DATALOGGER/Drivers/SD_SPI" -I"C:/Users/josep/OneDrive/Escritorio/STMWorkSpace/PROJECTS/DATALOGGER/Drivers/STORAGE" -I"C:/Users/josep/OneDrive/Escritorio/STMWorkSpace/PROJECTS/DATALOGGER/Drivers/Sensors/Inc" -I"C:/Users/josep/OneDrive/Escritorio/STMWorkSpace/PROJECTS/DATALOGGER/Drivers/RTC_I2C" -O0 -ffunction-sections -fdata-sections -Wall -fstack-usage -fcyclomatic-complexity -MMD -MP -MF"$(@:%.o=%.d)" -MT"$@" --specs=nano.specs -mfpu=fpv5-sp-d16 -mfloat-abi=hard -mthumb -o "$@"

clean: clean-Drivers-2f-FatFs

clean-Drivers-2f-FatFs:
	-$(RM) ./Drivers/FatFs/diskio.cyclo ./Drivers/FatFs/diskio.d ./Drivers/FatFs/diskio.o ./Drivers/FatFs/diskio.su ./Drivers/FatFs/ff.cyclo ./Drivers/FatFs/ff.d ./Drivers/FatFs/ff.o ./Drivers/FatFs/ff.su ./Drivers/FatFs/ffsystem.cyclo ./Drivers/FatFs/ffsystem.d ./Drivers/FatFs/ffsystem.o ./Drivers/FatFs/ffsystem.su ./Drivers/FatFs/ffunicode.cyclo ./Drivers/FatFs/ffunicode.d ./Drivers/FatFs/ffunicode.o ./Drivers/FatFs/ffunicode.su

.PHONY: clean-Drivers-2f-FatFs

