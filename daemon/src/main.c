#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <signal.h>

#include "ps4_control.h"
#include "http_server.h"

static volatile int g_keep_running = 1;

static void on_signal(int sig) {
    (void)sig;
    g_keep_running = 0;
}

int main(void) {
    signal(SIGPIPE, SIG_IGN);
    signal(SIGTERM, on_signal);
    signal(SIGINT, on_signal);

    if (http_server_start(PS4_REMOTE_PORT) != 0) {
        ps4_send_notification("PS4 WiFi Remote Daemon: Gagal membuka port 8899 (mungkin sudah aktif).",
                              "cxml://psnotification/tex_icon_system");
        return 1;
    }

    char ip[64];
    ps4_get_ip_address(ip, sizeof(ip));

    char msg[256];
    if (strcmp(ip, "0.0.0.0") != 0) {
        snprintf(msg, sizeof(msg),
                 "PS4 WiFi Remote Daemon AKTIF!\n"
                 "Buka di HP: http://%s:%d\n"
                 "Aman & tetap aktif saat main game apa saja!",
                 ip, PS4_REMOTE_PORT);
    } else {
        snprintf(msg, sizeof(msg),
                 "PS4 WiFi Remote Daemon AKTIF di port %d!\n"
                 "Aman & tetap aktif saat main game apa saja!",
                 PS4_REMOTE_PORT);
    }
    ps4_send_notification(msg, "cxml://psnotification/tex_icon_system");

    while (g_keep_running && http_server_is_running()) {
        sleep(1);
    }

    http_server_stop();
    return 0;
}
