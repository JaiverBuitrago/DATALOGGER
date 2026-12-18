#ifndef SENSOR_DRIVER_H
#define SENSOR_DRIVER_H

#include <stdbool.h>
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

    /* Recepción continua (streaming): si está en 1, el puerto permanece
     * recibiendo constantemente sin necesidad de enviar un comando de
     * solicitud. El DMA se rearma automáticamente tras cada recepción.
     * Útil para sensores que envían datos constantemente (ej. Partisol). */

    uint8_t continuous_rx;

    /* Si está en 1, PortManager omite AlarmManager_ReportCommError() ante
     * PORT_TIMEOUT / PORT_ERROR (útil para comandos cuya respuesta vacía es válida). */

    uint8_t ignoreCommAlarm;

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

    /* Hooks opcionales de ciclo de vida del driver (una vez al arranque y por tick).
     * AppCore los invoca de forma deduplicada solo para familias activas. */
    void (*Init)(void);
    void (*Tick)(void);

    /* Hook opcional: vaciar promedios parciales (al pausar).
     * DataSecurity lo invoca una única vez por driver registrado
     * para cerrar promedios parciales sin conocer internos. */
    void (*ForceFlush)(void);

    /* Hook opcional: indica si el comando está habilitado para el puerto.
     * Si es NULL, todos los comandos están habilitados. */
    bool (*IsCommandEnabled)(uint8_t port, uint16_t commandIndex);

    /* Hook opcional: notifica timeout o error de comunicación desde el bucle
     * principal (nunca desde ISR). Si es NULL, no se notifica. */
    void (*OnCommandError)(uint8_t port, uint16_t commandIndex, uint8_t errorType);

    /* Hook opcional: permite generar/personalizar la trama TX por puerto
     * (p. ej. ID de nodo configurable en bus multi-drop RS-485).
     * Si es NULL o retorna NULL, se usa command->txData y command->txLength. */
    const uint8_t *(*GetTxData)(
        uint8_t port,
        const SensorCommand_t *command,
        uint16_t *outLength
    );

} SensorDriver_t;


#endif /* SENSOR_DRIVER_H */
