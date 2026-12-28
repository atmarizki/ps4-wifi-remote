#ifndef HTTP_SERVER_H
#define HTTP_SERVER_H

#ifdef __cplusplus
extern "C" {
#endif

#define PS4_REMOTE_PORT 8899
#define PS4_REMOTE_DATA_DIR "/data/ps4_wifi_remote"

/**
 * Start the WiFi Remote HTTP server in a background pthread.
 * Returns 0 on success, negative on error.
 */
int http_server_start(int port);
int http_server_run_blocking(int port);

/**
 * Stop the HTTP server cleanly and close listening socket.
 */
void http_server_stop(void);

/**
 * Returns 1 if server is currently running, 0 otherwise.
 */
int http_server_is_running(void);

#ifdef __cplusplus
}
#endif

#endif /* HTTP_SERVER_H */
