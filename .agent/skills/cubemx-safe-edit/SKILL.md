---
name: cubemx-safe-edit
description: Reglas de edición segura en proyectos STM32CubeMX (bloques USER CODE BEGIN/END), aborto seguro de HAL_SPI/HAL_UART en timeouts y alineación para GPDMA1 en STM32H563.
---

# CubeMX Safe Edit & HAL/DMA Best Practices (STM32H563ZI)

## 1. Regla de Bloques `USER CODE`
- En `Core/Src/main.c`, `Core/Src/stm32h5xx_it.c`, `Core/Src/stm32h5xx_hal_msp.c` y `Core/Inc/main.h`, **nunca edites fuera** de los pares `/* USER CODE BEGIN ... */` y `/* USER CODE END ... */`.
- Cualquier código fuera de esos bloques será sobrescrito al regenerar el proyecto desde `DATALOGGER.ioc` en STM32CubeMX.
- Prohibido usar asignación dinámica (`malloc`/`calloc`/`free`) en los drivers (`PortManager`, `ThermoDriver`, `sd_spi`, `storage`).
- Con `--specs=nano.specs` activo, `printf` no soporta `%f`; formatea flotantes con conversión a punto fijo antes de imprimir o escribir CSV.

## 2. Manejo Seguro de `HAL_SPI_Abort` y `HAL_UART_Abort` en Timeouts
- **SPI + GPDMA1 (`sd_spi.c`):**
  - Si `SD_WaitDMA()` vence por timeout, invocar siempre `(void)HAL_SPI_Abort(&hspi1)` antes de liberar `CS` y retornar `SD_DMA_TIMEOUT`; de lo contrario, `hspi1.State` y los canales GPDMA1 quedan bloqueados en `HAL_BUSY`.
  - Evitar `HAL_MAX_DELAY` en `HAL_SPI_TransmitReceive`; usar un timeout finito (`SD_SPI_BYTE_TIMEOUT`).
  - Acotar `SD_WaitReady()` con timeout finito y detección de MISO pegado en `0x00` (tarjeta ausente o fallo eléctrico).
- **UART + GPDMA1 (`PortManager.c`):**
  - Al abortar una transacción por `PORT_TIMEOUT`, `PORT_ERROR` o pausa (`PortManager_OnPause`), usar `HAL_UART_AbortTransmit_IT()` y `HAL_UART_AbortReceive()` y verificar su retorno antes de liberar el puerto a `PORT_IDLE`.

## 3. Alineación y Buffers para GPDMA1
- Los buffers estáticos usados en transferencias DMA de 32 bits / burst (ej. `dummy_tx_buffer`, `dummy_rx_buffer` en `sd_spi.c`) deben declararse con `__attribute__((aligned(4)))`.
- En `STM32H563` (Cortex-M33 con ICACHE y sin D-Cache), no se requiere `SCB_CleanDCache`/`InvalidateDCache`, pero sí respetar la alineación de palabra cuando GPDMA1 opere con ancho de palabra y mantener los buffers RX Ping-Pong estáticos mientras la DMA esté activa.
