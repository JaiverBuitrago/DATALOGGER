#include "EthTransport.h"
#include "main.h"
#include "lan8742.h"
#include <stddef.h>
#include <stdio.h>
#include <string.h>

/* ============================================================================
 * Constants & Protocol Definitions
 * ============================================================================ */

#define ETH_RX_POOL_COUNT        6U
#define ETH_FRAME_BUF_SIZE       1536U
#define ETH_RING_SIZE            1024U
#define ETH_TX_PAYLOAD_SIZE      1024U

#define ETH_PHY_POLL_MS          500U
#define ETH_ARP_TABLE_SIZE       4U
#define ETH_ARP_RETRY_MS         1000U
#define ETH_ARP_MAX_RETRIES      3U
#define ETH_TCP_SYN_TIMEOUT_MS   2000U
#define ETH_TCP_RTX_TIMEOUT_MS   1000U
#define ETH_TCP_MAX_RETRIES      3U
#define ETH_TCP_BACKOFF_MIN_MS   500U
#define ETH_TCP_BACKOFF_MAX_MS   4000U

#define ETH_HDR_LEN              14U
#define ETH_TYPE_ARP             0x0806U
#define ETH_TYPE_IPV4            0x0800U

#define ARP_PKT_LEN              28U
#define ARP_HTYPE_ETH            1U
#define ARP_PTYPE_IPV4           0x0800U
#define ARP_OP_REQUEST           1U
#define ARP_OP_REPLY             2U

#define IPV4_HDR_LEN             20U
#define IP_PROTO_ICMP            1U
#define IP_PROTO_TCP             6U
#define IP_PROTO_UDP             17U

#define ICMP_HDR_LEN             8U
#define ICMP_TYPE_ECHO_REPLY     0U
#define ICMP_TYPE_ECHO_REQUEST   8U

#define UDP_HDR_LEN              8U
#define TCP_HDR_LEN              20U

#define TCP_FLAG_FIN             0x01U
#define TCP_FLAG_SYN             0x02U
#define TCP_FLAG_RST             0x04U
#define TCP_FLAG_PSH             0x08U
#define TCP_FLAG_ACK             0x10U

#define LAN8742_PHY_ADDR         0U

/* ============================================================================
 * Internal Types
 * ============================================================================ */

typedef enum {
    TCP_STATE_CLOSED = 0,
    TCP_STATE_ARP_WAIT,
    TCP_STATE_SYN_SENT,
    TCP_STATE_ESTABLISHED
} TcpState_t;

typedef struct {
    uint8_t  ip[4];
    uint8_t  mac[6];
    uint32_t timestamp;
    bool     valid;
} ArpEntry_t;

typedef struct {
    uint8_t  *bufs[ETH_RX_DESC_CNT];
    uint16_t  lens[ETH_RX_DESC_CNT];
    uint8_t   count;
    uint16_t  totalLen;
} EthRxChain_t;

/* ============================================================================
 * Static Buffers & State (Zero malloc, 4-byte aligned DMA buffers)
 * ============================================================================ */

static uint8_t s_ethRxPool[ETH_RX_POOL_COUNT][ETH_FRAME_BUF_SIZE] __attribute__((aligned(4)));
static bool    s_ethRxPoolUsed[ETH_RX_POOL_COUNT];
static uint8_t s_ethTxBuf[ETH_FRAME_BUF_SIZE] __attribute__((aligned(4)));
static uint8_t s_ethRxRing[ETH_RING_SIZE];
static uint8_t s_ethTxPayload[ETH_TX_PAYLOAD_SIZE];

static ETH_BufferTypeDef         s_txBufferDesc;
static ETH_TxPacketConfigTypeDef s_txConfig;
static EthRxChain_t              s_rxPktChain;

/* ISR-to-main-loop volatile flags */
static volatile bool s_ethRxPending = false;
static volatile bool s_ethDmaTxDone = false;
static volatile bool s_ethDmaError  = false;

/* PHY & Link state */
static lan8742_Object_t s_lan8742;
static lan8742_IOCtx_t  s_lanIoCtx;
static bool     s_initialized    = false;
static bool     s_linkUp         = false;
static bool     s_linkError      = false;
static uint32_t s_lastPhyPollTick = 0U;

/* Network & Endpoint config */
static EthNetConfig_t      s_net;
static EthEndpointConfig_t s_ep;
static bool                s_netConfigured = false;
static bool                s_epConfigured  = false;

/* ARP table */
static ArpEntry_t s_arpTable[ETH_ARP_TABLE_SIZE];
static uint32_t   s_udpArpTick = 0U;

/* RX Ring buffer */
static uint16_t s_rxHead  = 0U;
static uint16_t s_rxTail  = 0U;
static uint16_t s_rxCount = 0U;

/* TX state */
static bool     s_dmaTxInFlight = false;
static bool     s_txBusy        = false;
static bool     s_txQueued      = false;
static bool     s_txWaitDma     = false;
static bool     s_txDone        = false;
static bool     s_txError       = false;
static uint16_t s_txPayloadLen  = 0U;

/* IPv4 ID counter */
static uint16_t s_ipIdCounter = 1U;

/* TCP Client single-socket state */
static TcpState_t s_tcpState          = TCP_STATE_CLOSED;
static uint32_t   s_tcpSeq            = 0U;
static uint32_t   s_tcpAck            = 0U;
static uint32_t   s_tcpStateTick      = 0U;
static uint32_t   s_tcpBackoffTick    = 0U;
static uint32_t   s_tcpBackoffMs      = ETH_TCP_BACKOFF_MIN_MS;
static uint8_t    s_tcpRetries        = 0U;
static bool       s_tcpUnacked        = false;
static bool       s_tcpAckPending     = false;
static uint16_t   s_tcpUnackedLen     = 0U;
static uint32_t   s_tcpRetransmitTick = 0U;

/* ============================================================================
 * Byte-order & Checksum Helpers
 * ============================================================================ */

static inline uint16_t ReadBe16(const uint8_t *p)
{
    return (uint16_t)(((uint16_t)p[0] << 8U) | (uint16_t)p[1]);
}

static inline uint32_t ReadBe32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24U) | ((uint32_t)p[1] << 16U) |
           ((uint32_t)p[2] << 8U)  | (uint32_t)p[3];
}

static inline void WriteBe16(uint8_t *p, uint16_t val)
{
    p[0] = (uint8_t)(val >> 8U);
    p[1] = (uint8_t)(val & 0xFFU);
}

static inline void WriteBe32(uint8_t *p, uint32_t val)
{
    p[0] = (uint8_t)(val >> 24U);
    p[1] = (uint8_t)((val >> 16U) & 0xFFU);
    p[2] = (uint8_t)((val >> 8U) & 0xFFU);
    p[3] = (uint8_t)(val & 0xFFU);
}

static uint32_t Sum16Words(uint32_t sum, const uint8_t *data, uint16_t len)
{
    uint16_t i = 0U;
    while ((uint16_t)(i + 1U) < len)
    {
        sum += ReadBe16(&data[i]);
        i += 2U;
    }
    if (i < len)
    {
        sum += (uint32_t)data[i] << 8U;
    }
    return sum;
}

static uint16_t FoldChecksum(uint32_t sum)
{
    while ((sum >> 16U) != 0U)
    {
        sum = (sum & 0xFFFFU) + (sum >> 16U);
    }
    return (uint16_t)(~sum & 0xFFFFU);
}

static uint16_t Ip_Checksum(const uint8_t *data, uint16_t len)
{
    return FoldChecksum(Sum16Words(0U, data, len));
}

static uint16_t Ip_TransportChecksum(const uint8_t srcIp[4], const uint8_t dstIp[4],
                                     uint8_t proto, const uint8_t *payload, uint16_t len)
{
    uint32_t sum = 0U;
    sum = Sum16Words(sum, srcIp, 4U);
    sum = Sum16Words(sum, dstIp, 4U);
    sum += (uint32_t)proto;
    sum += (uint32_t)len;
    sum = Sum16Words(sum, payload, len);
    return FoldChecksum(sum);
}

static bool Ip_IsEqual(const uint8_t a[4], const uint8_t b[4])
{
    return (memcmp(a, b, 4U) == 0);
}

static bool Ip_IsZero(const uint8_t a[4])
{
    return (a[0] == 0U && a[1] == 0U && a[2] == 0U && a[3] == 0U);
}

static void Net_GetNextHop(const uint8_t targetIp[4], uint8_t outNextHop[4])
{
    bool sameSubnet = true;
    for (uint8_t i = 0U; i < 4U; i++)
    {
        if ((targetIp[i] & s_net.netmask[i]) != (s_net.ip[i] & s_net.netmask[i]))
        {
            sameSubnet = false;
            break;
        }
    }
    memcpy(outNextHop, sameSubnet ? targetIp : s_net.gateway, 4U);
}

/* ============================================================================
 * RX Ring Buffer Helpers
 * ============================================================================ */

static uint16_t RxRing_Push(const uint8_t *data, uint16_t len)
{
    uint16_t pushed = 0U;
    while ((pushed < len) && (s_rxCount < ETH_RING_SIZE))
    {
        s_ethRxRing[s_rxHead] = data[pushed];
        s_rxHead = (uint16_t)((s_rxHead + 1U) % ETH_RING_SIZE);
        s_rxCount++;
        pushed++;
    }
    return pushed;
}

/* ============================================================================
 * LAN8742 IO Callbacks
 * ============================================================================ */

static int32_t Phy_IoInit(void)
{
    return LAN8742_STATUS_OK;
}

static int32_t Phy_IoDeInit(void)
{
    return LAN8742_STATUS_OK;
}

static int32_t Phy_IoReadReg(uint32_t devAddr, uint32_t regAddr, uint32_t *pRegVal)
{
    if (HAL_ETH_ReadPHYRegister(&heth, devAddr, regAddr, pRegVal) == HAL_OK)
    {
        return LAN8742_STATUS_OK;
    }
    return LAN8742_STATUS_READ_ERROR;
}

static int32_t Phy_IoWriteReg(uint32_t devAddr, uint32_t regAddr, uint32_t regVal)
{
    if (HAL_ETH_WritePHYRegister(&heth, devAddr, regAddr, regVal) == HAL_OK)
    {
        return LAN8742_STATUS_OK;
    }
    return LAN8742_STATUS_WRITE_ERROR;
}

static int32_t Phy_IoGetTick(void)
{
    return (int32_t)HAL_GetTick();
}

/* ============================================================================
 * HAL ETH Callbacks (ISR-safe, flags only)
 * ============================================================================ */

void HAL_ETH_RxCpltCallback(ETH_HandleTypeDef *hethPtr)
{
    if ((hethPtr != NULL) && (hethPtr->Instance == ETH))
    {
        s_ethRxPending = true;
    }
}

void HAL_ETH_TxCpltCallback(ETH_HandleTypeDef *hethPtr)
{
    if ((hethPtr != NULL) && (hethPtr->Instance == ETH))
    {
        s_ethDmaTxDone = true;
    }
}

void HAL_ETH_ErrorCallback(ETH_HandleTypeDef *hethPtr)
{
    if ((hethPtr != NULL) && (hethPtr->Instance == ETH))
    {
        s_ethDmaError = true;
    }
}

void HAL_ETH_RxAllocateCallback(uint8_t **buff)
{
    if (buff == NULL)
    {
        return;
    }
    for (uint8_t i = 0U; i < ETH_RX_POOL_COUNT; i++)
    {
        if (!s_ethRxPoolUsed[i])
        {
            s_ethRxPoolUsed[i] = true;
            *buff = s_ethRxPool[i];
            return;
        }
    }
    *buff = NULL;
}

static void Eth_ReleaseRxBuf(uint8_t *buf)
{
    if (buf == NULL)
    {
        return;
    }
    for (uint8_t idx = 0U; idx < ETH_RX_POOL_COUNT; idx++)
    {
        if (buf == s_ethRxPool[idx])
        {
            s_ethRxPoolUsed[idx] = false;
            break;
        }
    }
}

void HAL_ETH_RxLinkCallback(void **pStart, void **pEnd, uint8_t *buff, uint16_t Length)
{
    if (*pStart == NULL)
    {
        s_rxPktChain.count    = 0U;
        s_rxPktChain.totalLen = 0U;
        *pStart = &s_rxPktChain;
        *pEnd   = &s_rxPktChain;
    }
    if (s_rxPktChain.count < ETH_RX_DESC_CNT)
    {
        s_rxPktChain.bufs[s_rxPktChain.count] = buff;
        s_rxPktChain.lens[s_rxPktChain.count] = Length;
        s_rxPktChain.count++;
        s_rxPktChain.totalLen = (uint16_t)(s_rxPktChain.totalLen + Length);
    }
    else
    {
        Eth_ReleaseRxBuf(buff);
    }
}

static void Eth_ReleaseRxChain(EthRxChain_t *chain)
{
    if (chain == NULL)
    {
        return;
    }
    for (uint8_t i = 0U; i < chain->count; i++)
    {
        Eth_ReleaseRxBuf(chain->bufs[i]);
    }
    chain->count    = 0U;
    chain->totalLen = 0U;
}

/* ============================================================================
 * Raw Frame TX & Protocol Builders
 * ============================================================================ */

static bool Eth_SendRawFrame(uint16_t len)
{
    if (!s_linkUp || s_dmaTxInFlight || (len == 0U) || (len > ETH_FRAME_BUF_SIZE))
    {
        return false;
    }

    s_txBufferDesc.buffer = s_ethTxBuf;
    s_txBufferDesc.len    = len;
    s_txBufferDesc.next   = NULL;

    memset(&s_txConfig, 0, sizeof(s_txConfig));
    s_txConfig.Attributes   = ETH_TX_PACKETS_FEATURES_CRCPAD;
    s_txConfig.Length       = len;
    s_txConfig.TxBuffer     = &s_txBufferDesc;
    s_txConfig.CRCPadCtrl   = ETH_CRC_PAD_INSERT;
    s_txConfig.ChecksumCtrl = ETH_CHECKSUM_DISABLE;
    s_txConfig.pData        = s_ethTxBuf;

    if (HAL_ETH_Transmit_IT(&heth, &s_txConfig) == HAL_OK)
    {
        s_dmaTxInFlight = true;
        return true;
    }
    return false;
}

static void Eth_FillEthHeader(uint8_t *buf, const uint8_t dstMac[6], uint16_t ethType)
{
    memcpy(&buf[0], dstMac, 6U);
    memcpy(&buf[6], s_net.mac, 6U);
    WriteBe16(&buf[12], ethType);
}

static void Eth_FillIpv4Header(uint8_t *ipHdr, uint16_t totalLen, uint8_t proto, const uint8_t dstIp[4])
{
    ipHdr[0] = 0x45U;
    ipHdr[1] = 0x00U;
    WriteBe16(&ipHdr[2], totalLen);
    WriteBe16(&ipHdr[4], s_ipIdCounter++);
    WriteBe16(&ipHdr[6], 0x4000U); /* Don't Fragment */
    ipHdr[8]  = 64U;               /* TTL */
    ipHdr[9]  = proto;
    WriteBe16(&ipHdr[10], 0U);
    memcpy(&ipHdr[12], s_net.ip, 4U);
    memcpy(&ipHdr[16], dstIp, 4U);
    WriteBe16(&ipHdr[10], Ip_Checksum(ipHdr, IPV4_HDR_LEN));
}

/* ============================================================================
 * ARP Table & Packet Handling
 * ============================================================================ */

static bool Arp_Lookup(const uint8_t ip[4], uint8_t outMac[6])
{
    for (uint8_t i = 0U; i < ETH_ARP_TABLE_SIZE; i++)
    {
        if (s_arpTable[i].valid && Ip_IsEqual(s_arpTable[i].ip, ip))
        {
            if (outMac != NULL)
            {
                memcpy(outMac, s_arpTable[i].mac, 6U);
            }
            return true;
        }
    }
    return false;
}

static void Arp_Update(const uint8_t ip[4], const uint8_t mac[6])
{
    if (Ip_IsZero(ip))
    {
        return;
    }

    uint32_t now = HAL_GetTick();
    int8_t freeIdx = -1;
    uint8_t oldestIdx = 0U;
    uint32_t oldestAge = 0U;

    for (uint8_t i = 0U; i < ETH_ARP_TABLE_SIZE; i++)
    {
        if (s_arpTable[i].valid && Ip_IsEqual(s_arpTable[i].ip, ip))
        {
            memcpy(s_arpTable[i].mac, mac, 6U);
            s_arpTable[i].timestamp = now;
            return;
        }
        if (!s_arpTable[i].valid && (freeIdx < 0))
        {
            freeIdx = (int8_t)i;
        }
        uint32_t age = (uint32_t)(now - s_arpTable[i].timestamp);
        if (age >= oldestAge)
        {
            oldestAge = age;
            oldestIdx = i;
        }
    }

    uint8_t targetIdx = (freeIdx >= 0) ? (uint8_t)freeIdx : oldestIdx;
    memcpy(s_arpTable[targetIdx].ip, ip, 4U);
    memcpy(s_arpTable[targetIdx].mac, mac, 6U);
    s_arpTable[targetIdx].timestamp = now;
    s_arpTable[targetIdx].valid     = true;
}

static bool Arp_SendRequest(const uint8_t targetIp[4])
{
    static const uint8_t bcastMac[6] = {0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU};
    if (!s_netConfigured || !s_linkUp || s_dmaTxInFlight)
    {
        return false;
    }

    Eth_FillEthHeader(s_ethTxBuf, bcastMac, ETH_TYPE_ARP);
    uint8_t *arp = &s_ethTxBuf[ETH_HDR_LEN];
    WriteBe16(&arp[0], ARP_HTYPE_ETH);
    WriteBe16(&arp[2], ARP_PTYPE_IPV4);
    arp[4] = 6U;
    arp[5] = 4U;
    WriteBe16(&arp[6], ARP_OP_REQUEST);
    memcpy(&arp[8], s_net.mac, 6U);
    memcpy(&arp[14], s_net.ip, 4U);
    memset(&arp[18], 0, 6U);
    memcpy(&arp[24], targetIp, 4U);

    return Eth_SendRawFrame(ETH_HDR_LEN + ARP_PKT_LEN);
}

static void Arp_HandleRx(const uint8_t *frame, uint16_t len)
{
    if (!s_netConfigured || (len < (ETH_HDR_LEN + ARP_PKT_LEN)))
    {
        return;
    }

    const uint8_t *arp = &frame[ETH_HDR_LEN];
    if ((ReadBe16(&arp[0]) != ARP_HTYPE_ETH) ||
        (ReadBe16(&arp[2]) != ARP_PTYPE_IPV4) ||
        (arp[4] != 6U) || (arp[5] != 4U))
    {
        return;
    }

    uint16_t op = ReadBe16(&arp[6]);
    const uint8_t *senderMac = &arp[8];
    const uint8_t *senderIp  = &arp[14];
    const uint8_t *targetIp  = &arp[24];

    Arp_Update(senderIp, senderMac);

    if ((op == ARP_OP_REQUEST) && Ip_IsEqual(targetIp, s_net.ip))
    {
        if (!s_linkUp || s_dmaTxInFlight)
        {
            return;
        }
        Eth_FillEthHeader(s_ethTxBuf, senderMac, ETH_TYPE_ARP);
        uint8_t *reply = &s_ethTxBuf[ETH_HDR_LEN];
        WriteBe16(&reply[0], ARP_HTYPE_ETH);
        WriteBe16(&reply[2], ARP_PTYPE_IPV4);
        reply[4] = 6U;
        reply[5] = 4U;
        WriteBe16(&reply[6], ARP_OP_REPLY);
        memcpy(&reply[8], s_net.mac, 6U);
        memcpy(&reply[14], s_net.ip, 4U);
        memcpy(&reply[18], senderMac, 6U);
        memcpy(&reply[24], senderIp, 4U);
        (void)Eth_SendRawFrame(ETH_HDR_LEN + ARP_PKT_LEN);
    }
}

/* ============================================================================
 * ICMP Echo Reply
 * ============================================================================ */

static void Icmp_HandleRx(const uint8_t *srcMac, const uint8_t *srcIp,
                          const uint8_t *icmp, uint16_t icmpLen)
{
    if (!s_linkUp || s_dmaTxInFlight)
    {
        return;
    }
    if (icmpLen < ICMP_HDR_LEN)
    {
        return;
    }
    if ((icmp[0] != ICMP_TYPE_ECHO_REQUEST) || (icmp[1] != 0U))
    {
        return;
    }

    uint32_t totalIpLen = (uint32_t)IPV4_HDR_LEN + (uint32_t)icmpLen;
    if (((uint32_t)ETH_HDR_LEN + totalIpLen) > (uint32_t)ETH_FRAME_BUF_SIZE)
    {
        return;
    }

    Eth_FillEthHeader(s_ethTxBuf, srcMac, ETH_TYPE_IPV4);
    Eth_FillIpv4Header(&s_ethTxBuf[ETH_HDR_LEN], (uint16_t)totalIpLen, IP_PROTO_ICMP, srcIp);

    uint8_t *reply = &s_ethTxBuf[ETH_HDR_LEN + IPV4_HDR_LEN];
    memcpy(reply, icmp, icmpLen);
    reply[0] = ICMP_TYPE_ECHO_REPLY;
    reply[1] = 0U;
    WriteBe16(&reply[2], 0U);
    WriteBe16(&reply[2], Ip_Checksum(reply, icmpLen));

    (void)Eth_SendRawFrame((uint16_t)((uint32_t)ETH_HDR_LEN + totalIpLen));
}

/* ============================================================================
 * UDP TX / RX
 * ============================================================================ */

static bool Udp_SendPayload(const uint8_t *payload, uint16_t len)
{
    if (!s_linkUp || s_dmaTxInFlight)
    {
        return false;
    }

    uint8_t nextHop[4];
    uint8_t dstMac[6];

    Net_GetNextHop(s_ep.remoteIp, nextHop);
    if (!Arp_Lookup(nextHop, dstMac))
    {
        return false;
    }

    uint16_t udpLen     = (uint16_t)(UDP_HDR_LEN + len);
    uint16_t totalIpLen = (uint16_t)(IPV4_HDR_LEN + udpLen);
    if ((uint16_t)(ETH_HDR_LEN + totalIpLen) > ETH_FRAME_BUF_SIZE)
    {
        return false;
    }

    Eth_FillEthHeader(s_ethTxBuf, dstMac, ETH_TYPE_IPV4);
    Eth_FillIpv4Header(&s_ethTxBuf[ETH_HDR_LEN], totalIpLen, IP_PROTO_UDP, s_ep.remoteIp);

    uint8_t *udp = &s_ethTxBuf[ETH_HDR_LEN + IPV4_HDR_LEN];
    WriteBe16(&udp[0], s_ep.localPort);
    WriteBe16(&udp[2], s_ep.remotePort);
    WriteBe16(&udp[4], udpLen);
    WriteBe16(&udp[6], 0U);
    if (len > 0U)
    {
        memcpy(&udp[UDP_HDR_LEN], payload, len);
    }
    uint16_t csum = Ip_TransportChecksum(s_net.ip, s_ep.remoteIp, IP_PROTO_UDP, udp, udpLen);
    WriteBe16(&udp[6], (csum == 0U) ? 0xFFFFU : csum);

    return Eth_SendRawFrame((uint16_t)(ETH_HDR_LEN + totalIpLen));
}

static void Udp_HandleRx(const uint8_t *srcIp, const uint8_t *udp, uint16_t udpLen)
{
    if (!s_epConfigured || (s_ep.proto != ETH_PROTO_UDP) || (udpLen < UDP_HDR_LEN))
    {
        return;
    }

    uint16_t srcPort    = ReadBe16(&udp[0]);
    uint16_t dstPort    = ReadBe16(&udp[2]);
    uint16_t dgramLen   = ReadBe16(&udp[4]);
    if ((dgramLen < UDP_HDR_LEN) || (dgramLen > udpLen))
    {
        return;
    }

    if (dstPort != s_ep.localPort)
    {
        return;
    }
    if (!Ip_IsZero(s_ep.remoteIp) && !Ip_IsEqual(srcIp, s_ep.remoteIp))
    {
        return;
    }
    if ((s_ep.remotePort != 0U) && (srcPort != s_ep.remotePort))
    {
        return;
    }

    uint16_t payloadLen = (uint16_t)(dgramLen - UDP_HDR_LEN);
    if (payloadLen > 0U)
    {
        (void)RxRing_Push(&udp[UDP_HDR_LEN], payloadLen);
    }
}

/* ============================================================================
 * TCP Client Single-Socket
 * ============================================================================ */

static void Tcp_ResetToClosed(bool setError)
{
    if (setError)
    {
        s_linkError = true;
    }
    if (s_txBusy)
    {
        s_txBusy  = false;
        s_txQueued = false;
        s_txDone  = true;
        s_txError = true;
    }
    s_tcpState      = TCP_STATE_CLOSED;
    s_tcpUnacked    = false;
    s_tcpAckPending = false;
    s_tcpUnackedLen = 0U;
    s_tcpRetries    = 0U;
    s_tcpBackoffTick = HAL_GetTick();
}

static bool Tcp_SendSegment(uint8_t flags, const uint8_t *payload, uint16_t payloadLen)
{
    if (!s_linkUp || s_dmaTxInFlight)
    {
        return false;
    }

    uint8_t nextHop[4];
    uint8_t dstMac[6];

    Net_GetNextHop(s_ep.remoteIp, nextHop);
    if (!Arp_Lookup(nextHop, dstMac))
    {
        return false;
    }

    uint16_t tcpLen     = (uint16_t)(TCP_HDR_LEN + payloadLen);
    uint16_t totalIpLen = (uint16_t)(IPV4_HDR_LEN + tcpLen);
    if ((uint16_t)(ETH_HDR_LEN + totalIpLen) > ETH_FRAME_BUF_SIZE)
    {
        return false;
    }

    Eth_FillEthHeader(s_ethTxBuf, dstMac, ETH_TYPE_IPV4);
    Eth_FillIpv4Header(&s_ethTxBuf[ETH_HDR_LEN], totalIpLen, IP_PROTO_TCP, s_ep.remoteIp);

    uint8_t *tcp = &s_ethTxBuf[ETH_HDR_LEN + IPV4_HDR_LEN];
    WriteBe16(&tcp[0], s_ep.localPort);
    WriteBe16(&tcp[2], s_ep.remotePort);
    WriteBe32(&tcp[4], s_tcpSeq);
    WriteBe32(&tcp[8], (flags & TCP_FLAG_ACK) ? s_tcpAck : 0U);
    tcp[12] = (uint8_t)((TCP_HDR_LEN / 4U) << 4U);
    tcp[13] = flags;
    uint16_t rxWin = (uint16_t)(ETH_RING_SIZE - s_rxCount);
    WriteBe16(&tcp[14], rxWin);
    WriteBe16(&tcp[16], 0U);
    WriteBe16(&tcp[18], 0U);

    if ((payload != NULL) && (payloadLen > 0U))
    {
        memcpy(&tcp[TCP_HDR_LEN], payload, payloadLen);
    }

    uint16_t csum = Ip_TransportChecksum(s_net.ip, s_ep.remoteIp, IP_PROTO_TCP, tcp, tcpLen);
    WriteBe16(&tcp[16], csum);

    return Eth_SendRawFrame((uint16_t)(ETH_HDR_LEN + totalIpLen));
}

static void Tcp_HandleRx(const uint8_t *srcIp, const uint8_t *tcp, uint16_t tcpLen)
{
    if (!s_epConfigured || (s_ep.proto != ETH_PROTO_TCP) || (tcpLen < TCP_HDR_LEN))
    {
        return;
    }

    uint16_t srcPort = ReadBe16(&tcp[0]);
    uint16_t dstPort = ReadBe16(&tcp[2]);
    if (!Ip_IsEqual(srcIp, s_ep.remoteIp) ||
        (srcPort != s_ep.remotePort) ||
        (dstPort != s_ep.localPort))
    {
        return;
    }

    uint8_t dataOffset = (uint8_t)((tcp[12] >> 4U) * 4U);
    if ((dataOffset < TCP_HDR_LEN) || (dataOffset > tcpLen))
    {
        return;
    }

    uint32_t rxSeq      = ReadBe32(&tcp[4]);
    uint32_t rxAck      = ReadBe32(&tcp[8]);
    uint8_t  flags      = tcp[13];
    uint16_t payloadLen = (uint16_t)(tcpLen - dataOffset);
    const uint8_t *payload = &tcp[dataOffset];

    if (s_tcpState == TCP_STATE_SYN_SENT)
    {
        if ((flags & TCP_FLAG_RST) != 0U)
        {
            s_tcpBackoffMs = (s_tcpBackoffMs < ETH_TCP_BACKOFF_MAX_MS)
                           ? (s_tcpBackoffMs * 2U) : ETH_TCP_BACKOFF_MAX_MS;
            Tcp_ResetToClosed(true);
            return;
        }
        if (((flags & (TCP_FLAG_SYN | TCP_FLAG_ACK)) == (TCP_FLAG_SYN | TCP_FLAG_ACK)) &&
            (rxAck == (s_tcpSeq + 1U)))
        {
            s_tcpSeq      += 1U;
            s_tcpAck       = rxSeq + 1U;
            s_tcpRetries   = 0U;
            s_tcpBackoffMs = ETH_TCP_BACKOFF_MIN_MS;
            s_tcpState     = TCP_STATE_ESTABLISHED;
            (void)Tcp_SendSegment(TCP_FLAG_ACK, NULL, 0U);
        }
        return;
    }

    if (s_tcpState == TCP_STATE_ESTABLISHED)
    {
        if ((flags & TCP_FLAG_RST) != 0U)
        {
            Tcp_ResetToClosed(true);
            return;
        }

        if (((flags & TCP_FLAG_ACK) != 0U) && s_tcpUnacked &&
            (rxAck == (s_tcpSeq + s_tcpUnackedLen)))
        {
            s_tcpSeq        += s_tcpUnackedLen;
            s_tcpUnacked     = false;
            s_tcpUnackedLen  = 0U;
            s_txBusy         = false;
            s_txDone         = true;
            s_txError        = false;
        }

        bool needAck = false;
        if (payloadLen > 0U)
        {
            if (rxSeq == s_tcpAck)
            {
                uint16_t pushed = RxRing_Push(payload, payloadLen);
                s_tcpAck += pushed;
            }
            needAck = true;
        }

        if ((flags & TCP_FLAG_FIN) != 0U)
        {
            s_tcpAck += 1U;
            (void)Tcp_SendSegment((uint8_t)(TCP_FLAG_FIN | TCP_FLAG_ACK), NULL, 0U);
            Tcp_ResetToClosed(true);
            return;
        }

        if (needAck)
        {
            if (Tcp_SendSegment(TCP_FLAG_ACK, NULL, 0U))
            {
                s_tcpAckPending = false;
            }
            else
            {
                s_tcpAckPending = true;
            }
        }
        return;
    }
}

static void Tcp_StepStateMachine(void)
{
    uint32_t now = HAL_GetTick();
    uint8_t nextHop[4];
    Net_GetNextHop(s_ep.remoteIp, nextHop);

    switch (s_tcpState)
    {
        case TCP_STATE_CLOSED:
        {
            if ((uint32_t)(now - s_tcpBackoffTick) < s_tcpBackoffMs)
            {
                break;
            }
            if (Arp_Lookup(nextHop, NULL))
            {
                s_tcpSeq       = (now << 16U) ^ 0x13572468U;
                s_tcpAck       = 0U;
                s_tcpRetries   = 0U;
                s_tcpStateTick = now;
                if (Tcp_SendSegment(TCP_FLAG_SYN, NULL, 0U))
                {
                    s_tcpState = TCP_STATE_SYN_SENT;
                }
            }
            else
            {
                s_tcpRetries   = 0U;
                s_tcpStateTick = now;
                if (Arp_SendRequest(nextHop))
                {
                    s_tcpState = TCP_STATE_ARP_WAIT;
                }
            }
            break;
        }

        case TCP_STATE_ARP_WAIT:
        {
            if (Arp_Lookup(nextHop, NULL))
            {
                s_tcpSeq       = (now << 16U) ^ 0x13572468U;
                s_tcpAck       = 0U;
                s_tcpRetries   = 0U;
                s_tcpStateTick = now;
                if (Tcp_SendSegment(TCP_FLAG_SYN, NULL, 0U))
                {
                    s_tcpState = TCP_STATE_SYN_SENT;
                }
            }
            else if ((uint32_t)(now - s_tcpStateTick) >= ETH_ARP_RETRY_MS)
            {
                s_tcpRetries++;
                if (s_tcpRetries >= ETH_ARP_MAX_RETRIES)
                {
                    Tcp_ResetToClosed(false);
                }
                else
                {
                    s_tcpStateTick = now;
                    (void)Arp_SendRequest(nextHop);
                }
            }
            break;
        }

        case TCP_STATE_SYN_SENT:
        {
            if ((uint32_t)(now - s_tcpStateTick) >= ETH_TCP_SYN_TIMEOUT_MS)
            {
                s_tcpRetries++;
                if (s_tcpRetries >= ETH_TCP_MAX_RETRIES)
                {
                    s_tcpBackoffMs = (s_tcpBackoffMs < ETH_TCP_BACKOFF_MAX_MS)
                                   ? (s_tcpBackoffMs * 2U) : ETH_TCP_BACKOFF_MAX_MS;
                    Tcp_ResetToClosed(true);
                }
                else
                {
                    s_tcpStateTick = now;
                    (void)Tcp_SendSegment(TCP_FLAG_SYN, NULL, 0U);
                }
            }
            break;
        }

        case TCP_STATE_ESTABLISHED:
        {
            if (s_txQueued && !s_tcpUnacked && !s_dmaTxInFlight)
            {
                if (Tcp_SendSegment((uint8_t)(TCP_FLAG_PSH | TCP_FLAG_ACK),
                                    s_ethTxPayload, s_txPayloadLen))
                {
                    s_txQueued          = false;
                    s_tcpUnacked        = true;
                    s_tcpAckPending     = false;
                    s_tcpUnackedLen     = s_txPayloadLen;
                    s_tcpRetries        = 0U;
                    s_tcpRetransmitTick = now;
                }
            }
            else if (s_tcpUnacked && !s_dmaTxInFlight &&
                     ((uint32_t)(now - s_tcpRetransmitTick) >= ETH_TCP_RTX_TIMEOUT_MS))
            {
                s_tcpRetries++;
                if (s_tcpRetries >= ETH_TCP_MAX_RETRIES)
                {
                    Tcp_ResetToClosed(true);
                }
                else
                {
                    s_tcpRetransmitTick = now;
                    if (Tcp_SendSegment((uint8_t)(TCP_FLAG_PSH | TCP_FLAG_ACK),
                                        s_ethTxPayload, s_tcpUnackedLen))
                    {
                        s_tcpAckPending = false;
                    }
                }
            }
            else if (s_tcpAckPending && !s_dmaTxInFlight)
            {
                if (Tcp_SendSegment(TCP_FLAG_ACK, NULL, 0U))
                {
                    s_tcpAckPending = false;
                }
            }
            break;
        }

        default:
            Tcp_ResetToClosed(false);
            break;
    }
}

/* ============================================================================
 * IPv4 & Ethernet Frame Dispatch
 * ============================================================================ */

static void Eth_ProcessRxFrame(const uint8_t *frame, uint16_t len)
{
    if (len < ETH_HDR_LEN)
    {
        return;
    }

    uint16_t ethType = ReadBe16(&frame[12]);
    if (ethType == ETH_TYPE_ARP)
    {
        Arp_HandleRx(frame, len);
        return;
    }

    if ((ethType != ETH_TYPE_IPV4) || !s_netConfigured || (len < (ETH_HDR_LEN + IPV4_HDR_LEN)))
    {
        return;
    }

    const uint8_t *ip = &frame[ETH_HDR_LEN];
    uint8_t ihl = (uint8_t)((ip[0] & 0x0FU) * 4U);
    if (((ip[0] >> 4U) != 4U) || (ihl < IPV4_HDR_LEN))
    {
        return;
    }

    uint16_t totalIpLen = ReadBe16(&ip[2]);
    if ((((uint32_t)ETH_HDR_LEN + (uint32_t)ihl) > (uint32_t)len) ||
        (totalIpLen < ihl) ||
        (((uint32_t)ETH_HDR_LEN + (uint32_t)totalIpLen) > (uint32_t)len))
    {
        return;
    }

    /* Discard fragmented IPv4 packets and invalid IPv4 header checksums */
    if (((ReadBe16(&ip[6]) & 0x3FFFU) != 0U) || (Ip_Checksum(ip, ihl) != 0U))
    {
        return;
    }

    if (!Ip_IsEqual(&ip[16], s_net.ip))
    {
        return;
    }

    Arp_Update(&ip[12], &frame[6]);

    uint8_t proto        = ip[9];
    uint16_t payloadLen  = (uint16_t)(totalIpLen - ihl);
    const uint8_t *l4    = &ip[ihl];

    if (proto == IP_PROTO_ICMP)
    {
        if ((payloadLen < ICMP_HDR_LEN) || (Ip_Checksum(l4, payloadLen) != 0U))
        {
            return;
        }
        Icmp_HandleRx(&frame[6], &ip[12], l4, payloadLen);
    }
    else if (proto == IP_PROTO_UDP)
    {
        if (payloadLen < UDP_HDR_LEN)
        {
            return;
        }
        uint16_t dgramLen = ReadBe16(&l4[4]);
        uint16_t udpCsum  = ReadBe16(&l4[6]);
        if ((dgramLen < UDP_HDR_LEN) || (dgramLen > payloadLen))
        {
            return;
        }
        if ((udpCsum != 0U) &&
            (Ip_TransportChecksum(&ip[12], &ip[16], IP_PROTO_UDP, l4, dgramLen) != 0U))
        {
            return;
        }
        Udp_HandleRx(&ip[12], l4, payloadLen);
    }
    else if (proto == IP_PROTO_TCP)
    {
        if ((payloadLen < TCP_HDR_LEN) ||
            (Ip_TransportChecksum(&ip[12], &ip[16], IP_PROTO_TCP, l4, payloadLen) != 0U))
        {
            return;
        }
        Tcp_HandleRx(&ip[12], l4, payloadLen);
    }
}

/* ============================================================================
 * PHY Link Polling
 * ============================================================================ */

static void Eth_ResetRxPoolAndDescriptors(void)
{
    if (heth.Init.RxDesc != NULL)
    {
        for (uint32_t i = 0U; i < ETH_RX_DESC_CNT; i++)
        {
            ETH_DMADescTypeDef *dmarxdesc = heth.Init.RxDesc + i;
            dmarxdesc->DESC0       = 0U;
            dmarxdesc->DESC1       = 0U;
            dmarxdesc->DESC2       = 0U;
            dmarxdesc->DESC3       = 0U;
            dmarxdesc->BackupAddr0 = 0U;
            dmarxdesc->BackupAddr1 = 0U;
            heth.RxDescList.RxDesc[i] = (uint32_t)dmarxdesc;
        }

        heth.RxDescList.RxDescIdx      = 0U;
        heth.RxDescList.RxDescCnt      = 0U;
        heth.RxDescList.RxBuildDescIdx = 0U;
        heth.RxDescList.RxBuildDescCnt = 0U;
        heth.RxDescList.ItMode         = 0U;
        heth.RxDescList.pRxStart       = NULL;
        heth.RxDescList.pRxEnd         = NULL;
        heth.RxDescList.RxDataLength   = 0U;

        heth.Instance->DMACRDRLR = (uint32_t)(ETH_RX_DESC_CNT - 1U);
        heth.Instance->DMACRDLAR = (uint32_t)heth.Init.RxDesc;
        heth.Instance->DMACRDTPR = (uint32_t)(heth.Init.RxDesc + (uint32_t)(ETH_RX_DESC_CNT - 1U));
    }

    memset(s_ethRxPoolUsed, 0, sizeof(s_ethRxPoolUsed));
    s_rxPktChain.count    = 0U;
    s_rxPktChain.totalLen = 0U;
    s_ethRxPending        = false;
}

static void Eth_PollPhyLink(void)
{
    uint32_t now = HAL_GetTick();
    if ((uint32_t)(now - s_lastPhyPollTick) < ETH_PHY_POLL_MS)
    {
        return;
    }
    s_lastPhyPollTick = now;

    int32_t phyState = LAN8742_GetLinkState(&s_lan8742);
    bool newLinkUp = (phyState == LAN8742_STATUS_100MBITS_FULLDUPLEX) ||
                     (phyState == LAN8742_STATUS_100MBITS_HALFDUPLEX) ||
                     (phyState == LAN8742_STATUS_10MBITS_FULLDUPLEX)  ||
                     (phyState == LAN8742_STATUS_10MBITS_HALFDUPLEX);

    if (newLinkUp && !s_linkUp)
    {
        ETH_MACConfigTypeDef macConf;
        if (HAL_ETH_GetMACConfig(&heth, &macConf) == HAL_OK)
        {
            macConf.Speed = ((phyState == LAN8742_STATUS_100MBITS_FULLDUPLEX) ||
                             (phyState == LAN8742_STATUS_100MBITS_HALFDUPLEX))
                          ? ETH_SPEED_100M : ETH_SPEED_10M;
            macConf.DuplexMode = ((phyState == LAN8742_STATUS_100MBITS_FULLDUPLEX) ||
                                  (phyState == LAN8742_STATUS_10MBITS_FULLDUPLEX))
                               ? ETH_FULLDUPLEX_MODE : ETH_HALFDUPLEX_MODE;
            (void)HAL_ETH_SetMACConfig(&heth, &macConf);
        }

        if (HAL_ETH_Start_IT(&heth) == HAL_OK)
        {
            s_linkUp         = true;
            s_tcpBackoffMs   = ETH_TCP_BACKOFF_MIN_MS;
            s_tcpBackoffTick = now;
        }
    }
    else if (!newLinkUp && s_linkUp)
    {
        (void)HAL_ETH_Stop_IT(&heth);
        Eth_ResetRxPoolAndDescriptors();
        if (s_dmaTxInFlight)
        {
            (void)HAL_ETH_ReleaseTxPacket(&heth);
            s_dmaTxInFlight = false;
        }
        s_linkUp        = false;
        s_txWaitDma     = false;

        bool wasActive = s_txBusy || (s_tcpState != TCP_STATE_CLOSED);
        Tcp_ResetToClosed(wasActive || s_epConfigured);
    }
}

/* ============================================================================
 * Public API
 * ============================================================================ */

bool EthTransport_Init(void)
{
    memset(s_ethRxPoolUsed, 0, sizeof(s_ethRxPoolUsed));
    memset(s_arpTable, 0, sizeof(s_arpTable));
    memset(&s_net, 0, sizeof(s_net));
    memset(&s_ep, 0, sizeof(s_ep));

    s_ethRxPending  = false;
    s_ethDmaTxDone  = false;
    s_ethDmaError   = false;
    s_linkUp        = false;
    s_linkError     = false;
    s_netConfigured = false;
    s_epConfigured  = false;
    s_rxHead        = 0U;
    s_rxTail        = 0U;
    s_rxCount       = 0U;
    s_dmaTxInFlight = false;
    s_txBusy        = false;
    s_txQueued      = false;
    s_txWaitDma     = false;
    s_txDone        = false;
    s_txError       = false;
    s_tcpState      = TCP_STATE_CLOSED;
    s_tcpUnacked    = false;
    s_tcpAckPending = false;

    s_lanIoCtx.Init     = Phy_IoInit;
    s_lanIoCtx.DeInit   = Phy_IoDeInit;
    s_lanIoCtx.WriteReg = Phy_IoWriteReg;
    s_lanIoCtx.ReadReg  = Phy_IoReadReg;
    s_lanIoCtx.GetTick  = Phy_IoGetTick;

    if (LAN8742_RegisterBusIO(&s_lan8742, &s_lanIoCtx) != LAN8742_STATUS_OK)
    {
        return false;
    }
    if (LAN8742_Init(&s_lan8742) != LAN8742_STATUS_OK)
    {
        return false;
    }

    s_lastPhyPollTick = (uint32_t)(HAL_GetTick() - ETH_PHY_POLL_MS);
    s_initialized = true;
    return true;
}

void EthTransport_ConfigureNet(const EthNetConfig_t *net)
{
    if (net == NULL)
    {
        return;
    }
    memcpy(&s_net, net, sizeof(s_net));
    s_netConfigured = true;
    memset(s_arpTable, 0, sizeof(s_arpTable));

    /* Update MAC Address 0 registers in ETH peripheral to match static MAC */
    ETH->MACA0HR = ((uint32_t)s_net.mac[5] << 8U) | (uint32_t)s_net.mac[4];
    ETH->MACA0LR = ((uint32_t)s_net.mac[3] << 24U) | ((uint32_t)s_net.mac[2] << 16U) |
                   ((uint32_t)s_net.mac[1] << 8U)  | (uint32_t)s_net.mac[0];
}

void EthTransport_SetEndpoint(const EthEndpointConfig_t *ep)
{
    if (ep == NULL)
    {
        return;
    }
    EthTransport_Abort();
    memcpy(&s_ep, ep, sizeof(s_ep));
    s_epConfigured   = true;
    s_tcpBackoffMs   = ETH_TCP_BACKOFF_MIN_MS;
    s_tcpBackoffTick = (uint32_t)(HAL_GetTick() - ETH_TCP_BACKOFF_MIN_MS);
    s_udpArpTick     = (uint32_t)(HAL_GetTick() - ETH_ARP_RETRY_MS);
}

void EthTransport_Process(void)
{
    if (!s_initialized)
    {
        return;
    }

    if (s_ethDmaTxDone)
    {
        s_ethDmaTxDone  = false;
        s_dmaTxInFlight = false;
        (void)HAL_ETH_ReleaseTxPacket(&heth);
        if (s_txWaitDma)
        {
            s_txWaitDma = false;
            s_txBusy    = false;
            s_txDone    = true;
            s_txError   = false;
        }
    }

    if (s_ethDmaError)
    {
        s_ethDmaError = false;
        if (s_dmaTxInFlight)
        {
            (void)HAL_ETH_ReleaseTxPacket(&heth);
            s_dmaTxInFlight = false;
        }
        if (s_txWaitDma || s_txBusy)
        {
            s_txWaitDma = false;
            s_txBusy    = false;
            s_txQueued  = false;
            s_txDone    = true;
            s_txError   = true;
        }
        Tcp_ResetToClosed(true);
        if (heth.gState == HAL_ETH_STATE_ERROR)
        {
            s_linkUp = false;
            if (HAL_ETH_DeInit(&heth) == HAL_OK)
            {
                memset(s_ethRxPoolUsed, 0, sizeof(s_ethRxPoolUsed));
                s_rxPktChain.count    = 0U;
                s_rxPktChain.totalLen = 0U;
                if (s_netConfigured)
                {
                    heth.Init.MACAddr = s_net.mac;
                }
                if (HAL_ETH_Init(&heth) == HAL_OK)
                {
                    s_lastPhyPollTick = (uint32_t)(HAL_GetTick() - ETH_PHY_POLL_MS);
                }
                else
                {
                    s_ethDmaError = true;
                }
            }
            else
            {
                s_ethDmaError = true;
            }
        }
        return;
    }

    Eth_PollPhyLink();

    if (!s_linkUp)
    {
        return;
    }

    /* Drain all available RX descriptors */
    if (s_ethRxPending)
    {
        s_ethRxPending = false;
    }
    void *pAppBuff = NULL;
    while (HAL_ETH_ReadData(&heth, &pAppBuff) == HAL_OK)
    {
        EthRxChain_t *chain = (EthRxChain_t *)pAppBuff;
        if (chain != NULL)
        {
            if (chain->count == 1U)
            {
                Eth_ProcessRxFrame(chain->bufs[0], chain->lens[0]);
            }
            else if (chain->count > 1U)
            {
                printf("[ETH] Dropped multi-desc RX frame (count=%u len=%u)\r\n",
                       (unsigned)chain->count, (unsigned)chain->totalLen);
            }
        }
        Eth_ReleaseRxChain(chain);
        pAppBuff = NULL;
    }

    if (!s_netConfigured || !s_epConfigured)
    {
        return;
    }

    if (s_ep.proto == ETH_PROTO_TCP)
    {
        Tcp_StepStateMachine();
    }
    else
    {
        uint8_t nextHop[4];
        Net_GetNextHop(s_ep.remoteIp, nextHop);
        if (!Arp_Lookup(nextHop, NULL))
        {
            uint32_t now = HAL_GetTick();
            if ((uint32_t)(now - s_udpArpTick) >= ETH_ARP_RETRY_MS)
            {
                s_udpArpTick = now;
                (void)Arp_SendRequest(nextHop);
            }
        }
        else if (s_txQueued && !s_dmaTxInFlight)
        {
            if (Udp_SendPayload(s_ethTxPayload, s_txPayloadLen))
            {
                s_txQueued  = false;
                s_txWaitDma = true;
            }
        }
    }
}

bool EthTransport_IsLinkUp(void)
{
    return s_linkUp;
}

bool EthTransport_IsConnected(void)
{
    if (!s_linkUp || !s_netConfigured || !s_epConfigured)
    {
        return false;
    }
    if (s_ep.proto == ETH_PROTO_TCP)
    {
        return (s_tcpState == TCP_STATE_ESTABLISHED);
    }
    uint8_t nextHop[4];
    Net_GetNextHop(s_ep.remoteIp, nextHop);
    return Arp_Lookup(nextHop, NULL);
}

bool EthTransport_WriteAsync(const uint8_t *data, uint16_t length)
{
    if ((data == NULL) || (length == 0U) || (length > ETH_TX_PAYLOAD_SIZE))
    {
        return false;
    }
    if (!EthTransport_IsConnected() || s_txBusy)
    {
        return false;
    }

    memcpy(s_ethTxPayload, data, length);
    s_txPayloadLen = length;
    s_txBusy       = true;
    s_txQueued     = true;
    s_txDone       = false;
    s_txError      = false;
    return true;
}

bool EthTransport_PollTxDone(bool *outError)
{
    if (!s_txDone)
    {
        return false;
    }
    if (outError != NULL)
    {
        *outError = s_txError;
    }
    s_txDone  = false;
    s_txError = false;
    return true;
}

uint16_t EthTransport_PopRx(uint8_t *dst, uint16_t maxLength)
{
    if ((dst == NULL) || (maxLength == 0U) || (s_rxCount == 0U))
    {
        return 0U;
    }

    uint16_t toRead = (maxLength < s_rxCount) ? maxLength : s_rxCount;
    for (uint16_t i = 0U; i < toRead; i++)
    {
        dst[i] = s_ethRxRing[s_rxTail];
        s_rxTail = (uint16_t)((s_rxTail + 1U) % ETH_RING_SIZE);
    }
    s_rxCount = (uint16_t)(s_rxCount - toRead);
    return toRead;
}

void EthTransport_FlushRx(void)
{
    s_rxHead  = 0U;
    s_rxTail  = 0U;
    s_rxCount = 0U;
}

void EthTransport_Abort(void)
{
    if (s_epConfigured && (s_ep.proto == ETH_PROTO_TCP) &&
        (s_tcpState == TCP_STATE_ESTABLISHED) && s_linkUp && !s_dmaTxInFlight)
    {
        (void)Tcp_SendSegment((uint8_t)(TCP_FLAG_RST | TCP_FLAG_ACK), NULL, 0U);
    }

    s_tcpState      = TCP_STATE_CLOSED;
    s_tcpUnacked    = false;
    s_tcpAckPending = false;
    s_tcpUnackedLen = 0U;
    s_tcpRetries    = 0U;
    s_txBusy        = false;
    s_txQueued      = false;
    s_txWaitDma     = false;
    s_txDone        = false;
    s_txError       = false;
    EthTransport_FlushRx();
}

bool EthTransport_ConsumeLinkError(void)
{
    bool err = s_linkError;
    s_linkError = false;
    return err;
}
