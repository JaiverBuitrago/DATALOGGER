#ifndef WEB_SERVER_H
#define WEB_SERVER_H

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Register HTTP routes and reset server state (does not start listening).
 */
void WebServer_Init(void);

/**
 * @brief Start HTTP server on port 80 (idempotent; call only when WiFi is up).
 */
void WebServer_Start(void);

/**
 * @brief Stop HTTP server cleanly (idempotent; call when WiFi stops/resets).
 */
void WebServer_Stop(void);

/**
 * @brief Return true if the HTTP server is currently listening on port 80.
 */
bool WebServer_IsRunning(void);

/**
 * @brief Cooperative non-blocking poll: calls handleClient() when running and
 *        executes deferred WiFi/config actions after the ~300 ms flush delay.
 */
void WebServer_Poll(void);

#ifdef __cplusplus
}
#endif

#endif /* WEB_SERVER_H */
