#ifndef UX_USER_H
#define UX_USER_H

#ifdef __cplusplus
extern "C" {
#endif

/* Enable USBX Standalone mode (no RTOS) and Host-only footprint */
#define UX_STANDALONE
#define UX_HOST_SIDE_ONLY

/* System tick rate matches HAL 1ms SysTick */
#define UX_PERIODIC_RATE                        1000U

/* Static host stack limits (no dynamic heap allocation) */
#define UX_MAX_CLASS_DRIVER                     2U
#define UX_MAX_HCD                              1U
#define UX_MAX_DEVICES                          2U
#define UX_MAX_ED                               16U
#define UX_MAX_TD                               32U
#define UX_MAX_ISO_TD                           1U
#define UX_MAX_SLAVE_CLASS_DRIVER               1U

#ifdef __cplusplus
}
#endif

#endif /* UX_USER_H */
