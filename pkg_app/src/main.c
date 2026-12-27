#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>

#include <orbis/libkernel.h>
#include <orbis/SystemService.h>
#define pid_t jbc_pid_t
#include <jailbreak.h>
#undef pid_t

#include "ps4_control.h"
#include "http_server.h"

#define SRC_PRX_PATH     "/app0/assets/ps4_wifi_remote.prx"
#define GOLDHEN_DIR      "/data/GoldHEN"
#define PLUGINS_DIR      "/data/GoldHEN/plugins"
#define DST_PRX_PATH     "/data/GoldHEN/plugins/ps4_wifi_remote.prx"
#define PLUGINS_INI_PATH "/data/GoldHEN/plugins.ini"

static unsigned char *read_file_to_mem(const char *path, size_t *out_size) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz <= 0 || sz > 16 * 1024 * 1024) { fclose(f); return NULL; }
    unsigned char *buf = (unsigned char *)malloc((size_t)sz);
    if (!buf) { fclose(f); return NULL; }
    size_t rd = fread(buf, 1, (size_t)sz, f);
    fclose(f);
    *out_size = rd;
    return buf;
}

static int write_mem_to_file(const char *path, const unsigned char *buf, size_t size) {
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    size_t wr = fwrite(buf, 1, size, f);
    fclose(f);
    chmod(path, 0777);
    return (wr == size) ? 0 : -2;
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

    if (has_shellui && has_default) return 0;

    FILE *out = fopen(PLUGINS_INI_PATH, "ab");
    if (!out) return -1;

    if (!has_shellui) fprintf(out, "\n[SceShellUI]\n%s\n", DST_PRX_PATH);
    if (!has_default) fprintf(out, "\n[default]\n%s\n", DST_PRX_PATH);
    fclose(out);
    chmod(PLUGINS_INI_PATH, 0777);
    return 0;
}

static int install_goldhen_plugin_unjailed(void) {
    size_t prx_size = 0;
    unsigned char *prx_data = read_file_to_mem(SRC_PRX_PATH, &prx_size);
    if (!prx_data || prx_size == 0) return -10;

    struct jbc_cred orig_cred, jb_cred;
    int unjailed = 0;
    if (jbc_get_cred(&orig_cred) == 0) {
        jb_cred = orig_cred;
        jbc_jailbreak_cred(&jb_cred);
        if (jbc_set_cred(&jb_cred) == 0) unjailed = 1;
    }

    mkdir("/data", 0777);
    mkdir(GOLDHEN_DIR, 0777);
    mkdir(PLUGINS_DIR, 0777);

    int rc = 0;
    if (write_mem_to_file(DST_PRX_PATH, prx_data, prx_size) != 0) rc = -1;
    else if (ensure_plugins_ini_entry() != 0) rc = -2;

    free(prx_data);
    if (unjailed) jbc_set_cred(&orig_cred);
    return rc;
}

int main(void) {
    sceSystemServiceHideSplashScreen();

    char ip[64];
    ps4_get_ip_address(ip, sizeof(ip));

    int install_rc = install_goldhen_plugin_unjailed();

    struct jbc_cred cred;
    if (jbc_get_cred(&cred) == 0) {
        jbc_jailbreak_cred(&cred);
        jbc_set_cred(&cred);
    }

    int server_rc = http_server_start(PS4_REMOTE_PORT);

    char msg[512];
    if (install_rc == 0) {
        snprintf(msg, sizeof(msg),
                 "Plugin background BERHASIL dipasang!\n"
                 "Buka di HP: http://%s:%d\n"
                 "Aktifkan 'Enable Plugins Loader' di GoldHEN Settings. Setelah itu tutup app ini & mainkan game — remote tetap aktif!",
                 ip, PS4_REMOTE_PORT);
    } else if (server_rc == 0) {
        snprintf(msg, sizeof(msg),
                 "Server aktif di http://%s:%d (kode install: %d)\n"
                 "Pastikan GoldHEN aktif.",
                 ip, PS4_REMOTE_PORT, install_rc);
    } else {
        snprintf(msg, sizeof(msg),
                 "PS4 WiFi Remote sudah aktif di background!\n"
                 "Buka di HP: http://%s:%d",
                 ip, PS4_REMOTE_PORT);
    }

    ps4_send_notification(msg, "cxml://psnotification/tex_icon_system");

    for (;;) { sleep(1); }

    http_server_stop();
    return 0;
}
