#ifndef CONSOLE_CLI_H
#define CONSOLE_CLI_H

#include "stm32h5xx_hal.h"

#ifdef __cplusplus
extern "C" {
#endif

void ConsoleCli_Init(UART_HandleTypeDef *huart);
void ConsoleCli_UartIrqHandler(void);
void ConsoleCli_Process(void);

#ifdef __cplusplus
}
#endif

#endif /* CONSOLE_CLI_H */
