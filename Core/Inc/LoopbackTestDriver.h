#ifndef LOOPBACK_TEST_DRIVER_H
#define LOOPBACK_TEST_DRIVER_H

#include "SensorDriver.h"
#include <stdint.h>

#define LOOPBACK_RESULT_NONE    0U
#define LOOPBACK_RESULT_PASS    1U
#define LOOPBACK_RESULT_FAIL    2U

extern const SensorDriver_t LoopbackTestDriver;

/* Variables visibles desde el debugger */
extern volatile uint8_t  LoopbackTest_LastRx[8];
extern volatile uint16_t LoopbackTest_LastRxLength;
extern volatile uint32_t LoopbackTest_ResponseCount;
extern volatile uint32_t LoopbackTest_PassCount;
extern volatile uint32_t LoopbackTest_FailCount;
extern volatile uint8_t  LoopbackTest_LastResult;

#endif /* LOOPBACK_TEST_DRIVER_H */
