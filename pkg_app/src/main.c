#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>

#include <orbis/libkernel.h>
#include <orbis/SystemService.h>

#include "ps4_control.h"
#include "http_server.h"

#define SRC_PRX_PATH     "/app0/assets/ps4_wifi_remote.prx"
#define GOLDHEN_DIR      "/data/GoldHEN"
#define PLUGINS_DIR      "/data/GoldHEN/plugins"
#define DST_PRX_PATH     "/data/GoldHEN/plugins/ps4_wifi_remote.prx"
#define PLUGINS_INI_PATH "/data/GoldHEN/plugins.ini"

static int copy_file(const char *src_path, const char *dst_path) {
    FILE *src = fopen(src_path, "rb");
    if (!src) return -1;

    FILE *dst = fopen(dst_path, "wb");
    if (!dst) {
        fclose(src);
        return -2;
    }

    unsigned char buf[16384];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), src)) > 0) {
        if (fwrite(buf, 1, n, dst) != n) {
            fclose(src);
            fclose(dst);
            return -3;
        }
    }

    fclose(src);
    fclose(dst);
    chmod(dst_path, 0777);
    return 0;
}

static int ensure_plugins_ini_entry(void) {
    int has_shellui = 0;
    int has_default = 0;

    FILE *f = fopen(PLUGINS_INI_PATH, "rb");
    if (f) {
        fseek(f, 0, SEEK_END);
        long sz = ftell(f);
        fseek(f, 0, SEEK_SET);
        if (sz > 0 && sz < 1024 * 1024) {
            char *content = (char *)malloc((size_t)sz + 1);
            if (content) {
                size_t rd = fread(content, 1, (size_t)sz, f);
                content[rd] = '\0';
                char *p_shell = strstr(content, "[SceShellUI]");
                char *p_def   = strstr(content, "[default]");
                if (p_shell && strstr(p_shell, DST_PRX_PATH) != NULL) has_shellui = 1;
                if (p_def && strstr(p_def, DST_PRX_PATH) != NULL) has_default = 1;
                free(content);
            }
        }
        fclose(f);
    }

    if (has_shellui && has_default) {
        return 0;
    }

    FILE *out = fopen(PLUGINS_INI_PATH, "ab");
    if (!out) return -1;

    if (!has_shellui) {
        fprintf(out, "\n[SceShellUI]\n%s\n", DST_PRX_PATH);
    }
    if (!has_default) {
        fprintf(out, "\n[default]\n%s\n", DST_PRX_PATH);
    }
    fclose(out);
    chmod(PLUGINS_INI_PATH, 0777);
    return 0;
}

static int install_goldhen_plugin(void) {
    mkdir("/data", 0777);
    mkdir(GOLDHEN_DIR, 0777);
    mkdir(PLUGINS_DIR, 0777);

    if (copy_file(SRC_PRX_PATH, DST_PRX_PATH) != 0) {
        return -1;
    }
    if (ensure_plugins_ini_entry() != 0) {
        return -2;
    }
    return 0;
}

int main(void) {
    sceSystemServiceHideSplashScreen();

    char ip[64];
    ps4_get_ip_address(ip, sizeof(ip));

    int install_rc = install_goldhen_plugin();
    int server_rc = http_server_start(PS4_REMOTE_PORT);

    char msg[512];
    if (install_rc == 0) {
        snprintf(msg, sizeof(msg),
                 "PS4 WiFi Remote terpasang!\n"
                 "Buka di HP: http://%s:%d\n"
                 "Aktifkan 'Enable Plugins Loader' di GoldHEN lalu restart sekali agar jalan saat main game.",
                 ip, PS4_REMOTE_PORT);
    } else if (server_rc == 0) {
        snprintf(msg, sizeof(msg),
                 "Server aktif di http://%s:%d\n"
                 "(Gagal copy plugin otomatis ke /data/GoldHEN/plugins - pastikan GoldHEN aktif)",
                 ip, PS4_REMOTE_PORT);
    } else {
        snprintf(msg, sizeof(msg),
                 "PS4 WiFi Remote sudah aktif di background!\n"
                 "Buka di HP: http://%s:%d",
                 ip, PS4_REMOTE_PORT);
    }

    ps4_send_notification(msg, "cxml://psnotification/tex_icon_system");

    /* Keep app alive so user can test immediately or exit via PS button */
    for (;;) {
        sleep(1);
    }

    http_server_stop();
    return 0;
}
