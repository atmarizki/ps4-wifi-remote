#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>
#include <pthread.h>

#include "ps4_control.h"
#include "http_server.h"

#define attr_public __attribute__((visibility("default")))

attr_public const char *g_pluginName    = "PS4 WiFi Remote";
attr_public const char *g_pluginDesc    = "WiFi Remote: Pesan, Gambar, Game & Safe Timer";
attr_public const char *g_pluginAuth    = "PS4WiFiRemote";
attr_public uint32_t    g_pluginVersion = 0x00000201;

static void *startup_notify_thread(void *arg) {
    (void)arg;
    sleep(3);

    char ip[64];
    ps4_get_ip_address(ip, sizeof(ip));

    char msg[256];
    if (strcmp(ip, "0.0.0.0") != 0) {
        snprintf(msg, sizeof(msg),
                 "%s v2.1 aktif di background!\nBuka di HP: http://%s:%d",
                 g_pluginName, ip, PS4_REMOTE_PORT);
    } else {
        snprintf(msg, sizeof(msg),
                 "%s v2.1 aktif di port %d",
                 g_pluginName, PS4_REMOTE_PORT);
    }

    ps4_send_notification(msg, "cxml://psnotification/tex_icon_system");
    return NULL;
}

attr_public int module_start(size_t argc, const void *args) {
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

attr_public int module_stop(size_t argc, const void *args) {
    (void)argc;
    (void)args;

    http_server_stop();
    return 0;
}
