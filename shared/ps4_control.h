#ifndef PS4_CONTROL_H
#define PS4_CONTROL_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    PS4_POWER_SHUTDOWN = 0,
    PS4_POWER_RESTMODE = 1,
    PS4_POWER_REBOOT   = 2
} Ps4PowerAction;

/**
 * Send a PS4 system notification with optional custom icon URI.
 * icon_uri can be:
 *   - NULL or "" (uses default system icon)
 *   - "cxml://psnotification/tex_icon_system" (built-in PS4 texture)
 *   - "http://127.0.0.1:8899/img/xxx.png" (custom uploaded image)
 */
int ps4_send_notification(const char *message, const char *icon_uri);

/**
 * Execute power action (shutdown, rest mode, or reboot).
 * Returns 0 if initiated, negative on error.
 */
int ps4_power_action(Ps4PowerAction action);

/**
 * Get the PS4's current IPv4 address string (e.g. "192.168.1.50").
 * Writes "0.0.0.0" if unavailable.
 */
int ps4_get_ip_address(char *buf, size_t buf_len);

#ifdef __cplusplus
}
#endif

#endif /* PS4_CONTROL_H */
