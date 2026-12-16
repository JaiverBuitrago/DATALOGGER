#ifndef USB_TRANSPORT_H
#define USB_TRANSPORT_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Initialize USBX host stack, CDC-ACM class driver, STM32 HCD, and start host controller.
 * @return true if initialization succeeded, false otherwise.
 */
bool UsbTransport_Init(void);

/**
 * @brief Advance USBX standalone host tasks and manage pending CDC-ACM reception/line configuration.
 *        Must be called periodically from the cooperative main loop.
 */
void UsbTransport_Process(void);

/**
 * @brief Check whether a CDC-ACM data interface is currently attached and live.
 * @return true if connected and ready for transfers, false otherwise.
 */
bool UsbTransport_IsConnected(void);

/**
 * @brief Configure CDC-ACM serial line coding parameters.
 *        If the device is not yet connected, the configuration is stored and applied upon connection.
 * @param baudRate   Baud rate in bps (e.g. 9600, 115200).
 * @param wordLength Data bits (e.g. 8).
 * @param stopBits   USBX CDC stop bits (0 = 1 stop bit, 1 = 1.5, 2 = 2).
 * @param parity     USBX CDC parity (0 = None, 1 = Odd, 2 = Even, 3 = Mark, 4 = Space).
 */
void UsbTransport_ConfigureLine(uint32_t baudRate, uint32_t wordLength, uint32_t stopBits, uint32_t parity);

/**
 * @brief Start an asynchronous USB bulk OUT transfer using the static TX buffer.
 * @param data   Pointer to payload bytes.
 * @param length Number of bytes to transmit (1..256).
 * @return true if transfer was queued, false if disconnected, busy, or invalid arguments.
 */
bool UsbTransport_WriteAsync(const uint8_t *data, uint16_t length);

/**
 * @brief Poll for completion of the active asynchronous TX transfer.
 * @param outError Optional output flag set to true if the completed transfer ended with an error.
 * @return true once when a transfer has completed (clears the done state), false if still idle/pending.
 */
bool UsbTransport_PollTxDone(bool *outError);

/**
 * @brief Pop received bytes from the static RX ring buffer.
 * @param dst       Destination buffer.
 * @param maxLength Maximum number of bytes to copy.
 * @return Actual number of bytes copied into dst.
 */
uint16_t UsbTransport_PopRx(uint8_t *dst, uint16_t maxLength);

/**
 * @brief Discard all unread bytes in the static RX ring buffer.
 */
void UsbTransport_FlushRx(void);

/**
 * @brief Abort any active CDC-ACM RX reception and pending OUT transfer.
 */
void UsbTransport_Abort(void);

/**
 * @brief Consume and clear any latched link disconnect or transfer error event.
 * @return true if a link error or unexpected disconnect occurred since the last check.
 */
bool UsbTransport_ConsumeLinkError(void);

#ifdef __cplusplus
}
#endif

#endif /* USB_TRANSPORT_H */
