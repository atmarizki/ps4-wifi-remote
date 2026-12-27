#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>
#include <pthread.h>

#include "ps4_control.h"
#include "http_server.h"

#define PLUGIN_NAME    "PS4 WiFi Remote"
#define PLUGIN_VERSION "1.0.0"

static void *startup_notify_thread(void *arg) {
    (void)arg;
    /* Wait briefly for network to come up after SceShellUI boots */
    sleep(4);

    char ip[64];
    ps4_get_ip_address(ip, sizeof(ip));

    char msg[256];
    if (strcmp(ip, "0.0.0.0") != 0) {
        snprintf(msg, sizeof(msg),
                 "%s v%s aktif!\nBuka di HP: http://%s:%d",
                 PLUGIN_NAME, PLUGIN_VERSION, ip, PS4_REMOTE_PORT);
    } else {
        snprintf(msg, sizeof(msg),
                 "%s v%s aktif di port %d\nHubungkan PS4 ke WiFi yang sama dengan HP",
                 PLUGIN_NAME, PLUGIN_VERSION, PS4_REMOTE_PORT);
    }

    ps4_send_notification(msg, "cxml://psnotification/tex_icon_system");
    return NULL;
}

__attribute__((visibility("default")))
int module_start(size_t argc, const void *args) {
    (void)argc;
    (void)args;

    if (http_server_start(PS4_REMOTE_PORT) == 0) {
        pthread_t tid;
        if (pthread_create(&tid, NULL, startup_notify_thread, NULL) == 0) {
            pthread_detach(tid);
        }
    }
    return 0;
}

__attribute__((visibility("default")))
int module_stop(size_t argc, const void *args) {
    (void)argc;
    (void)args;

    http_server_stop();
    return 0;
}
