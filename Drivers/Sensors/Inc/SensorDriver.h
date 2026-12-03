#ifndef SENSOR_DRIVER_H
#define SENSOR_DRIVER_H

#include <stdint.h>


/* =========================================================
 * Modalidades de recepción
 * ========================================================= */

typedef enum
{
    /* Finalización mediante UART IDLE */
    SENSOR_RX_IDLE = 0,

    /* Cantidad exacta de bytes */
    SENSOR_RX_FIXED_LENGTH,

    /* Carácter de terminación */
    SENSOR_RX_TERMINATOR

} SensorRxMode_t;


/* =========================================================
 * Configuración de comandos
 * ========================================================= */

typedef struct
{
    /* Transmisión: se conserva el puntero original */

    const uint8_t *txData;
    uint16_t txLength;


    /* Planificación */

    uint32_t periodMs;

    /* Tiempo máximo de espera de respuesta.
     * 0 deshabilita este timeout.
     */
    uint32_t timeoutMs;


    /* Recepción */

    /* Capacidad máxima del buffer RX */
    uint16_t maxResponseSize;

    /* Procesamiento de respuesta.
     * port = índice 0-based del puerto UART que recibió la respuesta.
     */
    void (*ProcessResponse)(
        uint8_t port,
        const uint8_t *data,
        uint16_t length
    );


    /* Configuración de finalización */

    SensorRxMode_t rxMode;

    /* Longitud exacta para SENSOR_RX_FIXED_LENGTH */
    uint16_t responseLength;

    /* Carácter para SENSOR_RX_TERMINATOR */
    uint8_t terminator;

    /* Reservado para futura configuración de inactividad.
     * Actualmente debe permanecer en 0.
     * 0 = detección UART IDLE por hardware.
     */
    uint16_t idleTimeoutMs;

} SensorCommand_t;


/* =========================================================
 * Driver de sensor
 * ========================================================= */

typedef struct
{
    const char *family;
    const char *model;

    /* Configuración serial requerida por el sensor */
    uint32_t baudRate;
    uint32_t wordLength;
    uint32_t stopBits;
    uint32_t parity;

    const SensorCommand_t *commands;
    uint16_t commandCount;

} SensorDriver_t;


#endif
