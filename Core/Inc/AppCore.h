#ifndef APP_CORE_H
#define APP_CORE_H

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

void AppCore_Init(void);
void AppCore_ApplyConfig(void);
void AppCore_Process(void);
void AppCore_OnUserButton(void);
void AppCore_RequestRunState(bool run);
bool AppCore_IsAcquisitionActive(void);
bool AppCore_IsSdReady(void);

#ifdef __cplusplus
}
#endif

#endif /* APP_CORE_H */
