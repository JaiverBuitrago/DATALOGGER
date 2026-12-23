#ifndef ESP_LINK_DISPATCH_H
#define ESP_LINK_DISPATCH_H

#include "EspProtocol.h"
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Command dispatcher overriding weak EspLink_DispatchHook().
 *        Zero heap, no float/%f, explicit little-endian serialization.
 */
void EspLink_DispatchHook(const EspFrameHdr_t *reqHdr,
                          const uint8_t *reqPayload,
                          EspFrameHdr_t *rspHdr,
                          uint8_t *rspPayload,
                          uint16_t rspCap);

#ifdef __cplusplus
}
#endif

#endif /* ESP_LINK_DISPATCH_H */
