#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <signal.h>

#include "ps4_control.h"
#include "http_server.h"

static void on_signal(int sig) {
    (void)sig;
    http_server_stop();
}

int main(void) {
    signal(SIGPIPE, SIG_IGN);
    signal(SIGTERM, on_signal);
    signal(SIGINT, on_signal);

    ps4_send_notification(
        "PS4 WiFi Remote Daemon AKTIF di port 8899!\n"
        "Aman & tetap aktif saat main game apa saja!",
        "cxml://psnotification/tex_icon_system"
    );

    if (http_server_run_blocking(PS4_REMOTE_PORT) != 0) {
        ps4_send_notification(
            "PS4 WiFi Remote Daemon: Gagal membuka port 8899 (mungkin sudah aktif).",
            "cxml://psnotification/tex_icon_system"
        );
        return 1;
    }

    return 0;
}
