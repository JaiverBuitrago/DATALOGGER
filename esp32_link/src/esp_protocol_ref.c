/*
 * Direct reuse of the STM32 binary protocol framing & CRC-16/CCITT-FALSE
 * implementation (zero code duplication).
 * Build flags in platformio.ini provide -I../Core/Inc.
 */
#include "../../Core/Src/EspProtocol.c"
