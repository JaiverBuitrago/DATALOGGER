#ifndef ETH_TRANSPORT_H
#define ETH_TRANSPORT_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    ETH_PROTO_TCP = 0,
    ETH_PROTO_UDP = 1
} EthTransportProto_t;

typedef struct {
    uint8_t ip[4];
    uint8_t netmask[4];
    uint8_t gateway[4];
    uint8_t mac[6];
} EthNetConfig_t;

typedef struct {
    EthTransportProto_t proto;
    uint8_t remoteIp[4];
    uint16_t remotePort;
    uint16_t localPort;
} EthEndpointConfig_t;

/**
 * @brief Initialize LAN8742 PHY and EthTransport internal state.
 * @return true if PHY initialization succeeded, false otherwise.
 */
bool EthTransport_Init(void);

/**
 * @brief Apply static IPv4 network configuration (IP, netmask, gateway, MAC).
 * @param net Pointer to network configuration.
 */
void EthTransport_ConfigureNet(const EthNetConfig_t *net);

/**
 * @brief Configure remote/local endpoint and transport protocol (TCP or UDP).
 * @param ep Pointer to endpoint configuration.
 */
void EthTransport_SetEndpoint(const EthEndpointConfig_t *ep);

/**
 * @brief Non-blocking main loop processor: polls PHY link, drains RX frames,
 *        handles ARP/ICMP/UDP/TCP state machines, and drives async TX.
 */
void EthTransport_Process(void);

/**
 * @brief Check whether Ethernet physical link is currently up.
 * @return true if PHY link is up, false otherwise.
 */
bool EthTransport_IsLinkUp(void);

/**
 * @brief Check whether transport is ready for application data transfers.
 *        For TCP: true when ESTABLISHED. For UDP: true when link up and ARP resolved.
 * @return true if connected/ready, false otherwise.
 */
bool EthTransport_IsConnected(void);

/**
 * @brief Queue an asynchronous payload transmission using the static TX buffer.
 * @param data   Pointer to payload bytes.
 * @param length Number of bytes to transmit (1..1024).
 * @return true if queued, false if disconnected, busy, or invalid arguments.
 */
bool EthTransport_WriteAsync(const uint8_t *data, uint16_t length);

/**
 * @brief Poll for completion of the active asynchronous TX transfer.
 * @param outError Optional output flag set to true if the transfer failed.
 * @return true once when a transfer completes (clears done state), false if pending/idle.
 */
bool EthTransport_PollTxDone(bool *outError);

/**
 * @brief Pop received payload bytes from the static RX ring buffer.
 * @param dst       Destination buffer.
 * @param maxLength Maximum bytes to copy.
 * @return Actual number of bytes copied into dst.
 */
uint16_t EthTransport_PopRx(uint8_t *dst, uint16_t maxLength);

/**
 * @brief Discard all unread bytes in the static RX ring buffer.
 */
void EthTransport_FlushRx(void);

/**
 * @brief Abort active connection/transfer and reset socket state.
 */
void EthTransport_Abort(void);

/**
 * @brief Consume and clear any latched link down, peer RST/close, or DMA error event.
 * @return true if an error occurred since the last check.
 */
bool EthTransport_ConsumeLinkError(void);

#ifdef __cplusplus
}
#endif

#endif /* ETH_TRANSPORT_H */
