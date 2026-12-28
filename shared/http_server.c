#include "http_server.h"
#include "ps4_control.h"
#include "web_ui.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include <unistd.h>
#include <errno.h>
#include <time.h>
#include <pthread.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <sys/socket.h>
#include <sys/select.h>
#include <sys/time.h>
#include <fcntl.h>
#include <stdarg.h>
#include <netinet/in.h>
#include <arpa/inet.h>

static void dlog(const char *fmt, ...) {
    int fd = open(PS4_REMOTE_DATA_DIR "/daemon.log", O_WRONLY | O_CREAT | O_APPEND, 0666);
    if (fd < 0) return;
    char buf[256];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof(buf) - 2, fmt, ap);
    va_end(ap);
    if (n > 0) {
        if (n > (int)sizeof(buf) - 2) n = (int)sizeof(buf) - 2;
        buf[n++] = '\n';
        (void)write(fd, buf, (size_t)n);
    }
    close(fd);
}

#define MAX_HEADER_SIZE   4096
#define MAX_UPLOAD_SIZE   (256 * 1024)
#define MAX_ICON_SIZE     (1024 * 1024)
#define MAX_GAMES_LIST    128

static volatile int g_running = 0;
static int g_listen_fd = -1;
static int g_port = PS4_REMOTE_PORT;
static pthread_t g_server_thread;
static int g_thread_started = 0;

static pthread_mutex_t g_timer_mtx = PTHREAD_MUTEX_INITIALIZER;
static pthread_t g_timer_thread;
static int g_timer_thread_started = 0;
static int g_timer_active = 0;
static time_t g_timer_end_ts = 0;
static Ps4PowerAction g_timer_action = PS4_POWER_SHUTDOWN;
static int g_warned_5m = 0;
static int g_warned_1m = 0;
static int g_warned_15s = 0;

static volatile int g_pending_power_valid = 0;
static Ps4PowerAction g_pending_power_action = PS4_POWER_SHUTDOWN;

static void check_timer_once(void) {
    int trigger_now = 0;
    Ps4PowerAction trigger_action = PS4_POWER_SHUTDOWN;
    const char *warn_msg = NULL;

    pthread_mutex_lock(&g_timer_mtx);
    if (g_timer_active) {
        time_t now = time(NULL);
        long rem = (long)(g_timer_end_ts - now);

        if (rem <= 0) {
            g_timer_active = 0;
            trigger_now = 1;
            trigger_action = g_timer_action;
        } else if (rem <= 15 && !g_warned_15s) {
            g_warned_15s = 1;
            g_warned_1m = 1;
            g_warned_5m = 1;
            warn_msg = "Timer PS4: Menutup game & mematikan PS4 dalam 15 detik...";
        } else if (rem <= 60 && !g_warned_1m) {
            g_warned_1m = 1;
            g_warned_5m = 1;
            warn_msg = "Timer PS4: PS4 akan mati dalam 1 menit! Segera SAVE game!";
        } else if (rem <= 300 && !g_warned_5m) {
            g_warned_5m = 1;
            warn_msg = "Timer PS4: PS4 akan mati dalam 5 menit. Segera SAVE game Anda!";
        }
    }
    pthread_mutex_unlock(&g_timer_mtx);

    if (warn_msg) {
        ps4_send_notification(warn_msg, "cxml://psnotification/tex_icon_system");
    }
    if (trigger_now) {
        ps4_send_notification("Timer selesai: Menutup game lalu mematikan PS4 dengan aman...",
                              "cxml://psnotification/tex_icon_system");
        ps4_power_action_safe(trigger_action, 1);
        g_running = 0;
    }
}

static void *timer_thread_fn(void *arg) {
    (void)arg;
    while (g_running) {
        sleep(1);
        check_timer_once();
    }
    return NULL;
}

static void *async_power_thread(void *arg) {
    Ps4PowerAction act = (Ps4PowerAction)(intptr_t)arg;
    usleep(400000);
    ps4_power_action_safe(act, 1);
    return NULL;
}

static void ensure_data_dir(void) {
    mkdir("/data", 0777);
    mkdir(PS4_REMOTE_DATA_DIR, 0777);
}

static int hex_val(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
    if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
    return -1;
}

static void url_decode(const char *src, char *dst, size_t dst_size) {
    size_t i = 0;
    while (*src && i + 1 < dst_size) {
        if (*src == '%' && src[1] && src[2]) {
            int hi = hex_val(src[1]), lo = hex_val(src[2]);
            if (hi >= 0 && lo >= 0) { dst[i++] = (char)((hi << 4) | lo); src += 3; continue; }
        } else if (*src == '+') { dst[i++] = ' '; src++; continue; }
        dst[i++] = *src++;
    }
    dst[i] = '\0';
}

static int get_form_param(const char *body, const char *key, char *out, size_t out_size) {
    size_t key_len = strlen(key);
    const char *p = body;
    out[0] = '\0';
    while (p && *p) {
        const char *amp = strchr(p, '&');
        size_t seg_len = amp ? (size_t)(amp - p) : strlen(p);
        if (seg_len > key_len && strncmp(p, key, key_len) == 0 && p[key_len] == '=') {
            const char *val_start = p + key_len + 1;
            size_t val_len = seg_len - key_len - 1;
            char *tmp = (char *)malloc(val_len + 1);
            if (!tmp) return -1;
            memcpy(tmp, val_start, val_len);
            tmp[val_len] = '\0';
            url_decode(tmp, out, out_size);
            free(tmp);
            return 0;
        }
        p = amp ? (amp + 1) : NULL;
    }
    return -1;
}

static void json_escape(const char *src, char *dst, size_t dst_size) {
    size_t j = 0;
    for (size_t i = 0; src && src[i] && j + 2 < dst_size; i++) {
        unsigned char c = (unsigned char)src[i];
        if (c == '"' || c == '\\') { dst[j++] = '\\'; dst[j++] = (char)c; }
        else if (c < 0x20) { dst[j++] = ' '; }
        else { dst[j++] = (char)c; }
    }
    dst[j] = '\0';
}

static int send_all(int fd, const void *buf, size_t len) {
    const char *p = (const char *)buf;
    size_t sent = 0;
    while (sent < len) {
        ssize_t n = write(fd, p + sent, len - sent);
        if (n < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (n == 0) return -1;
        sent += (size_t)n;
    }
    return 0;
}

static void send_response(int fd, int status_code, const char *status_text,
                          const char *content_type, const void *body, size_t body_len) {
    char header[512];
    int hlen = snprintf(header, sizeof(header),
        "HTTP/1.1 %d %s\r\nContent-Type: %s\r\nContent-Length: %zu\r\n"
        "Access-Control-Allow-Origin: *\r\nCache-Control: no-store\r\nConnection: close\r\n\r\n",
        status_code, status_text, content_type, body_len);
    if (hlen > 0) send_all(fd, header, (size_t)hlen);
    if (body && body_len > 0) send_all(fd, body, body_len);
}

static void send_json(int fd, int code, const char *json) {
    send_response(fd, code, (code == 200) ? "OK" : "Bad Request", "application/json; charset=utf-8", json, strlen(json));
}

static int is_safe_filename(const char *name) {
    if (!name || name[0] == '\0' || strlen(name) > 64) return 0;
    for (const char *p = name; *p; p++) {
        if (!(isalnum((unsigned char)*p) || *p == '_' || *p == '-' || *p == '.')) return 0;
    }
    return (strstr(name, "..") == NULL);
}

static void handle_status(int fd) {
    char tid[16] = {0}, title[128] = {0}, esc_title[256] = {0};
    int32_t app_id = ps4_get_running_game(tid, sizeof(tid), title, sizeof(title));
    json_escape(title, esc_title, sizeof(esc_title));

    int t_active = 0; long t_rem = 0; const char *t_act_str = "shutdown";
    pthread_mutex_lock(&g_timer_mtx);
    t_active = g_timer_active;
    if (t_active) {
        t_rem = (long)(g_timer_end_ts - time(NULL));
        if (t_rem < 0) t_rem = 0;
        t_act_str = (g_timer_action == PS4_POWER_RESTMODE) ? "restmode" : "shutdown";
    }
    pthread_mutex_unlock(&g_timer_mtx);

    char json[640];
    snprintf(json, sizeof(json),
             "{\"ok\":true,\"app\":\"PS4 WiFi Remote\",\"version\":\"2.0.0\",\"port\":%d,"
             "\"running_app_id\":%d,\"running_title_id\":\"%s\",\"running_title\":\"%s\","
             "\"timer_active\":%s,\"timer_remaining_sec\":%ld,\"timer_action\":\"%s\"}",
             g_port, (int)app_id, tid, esc_title, t_active ? "true" : "false", t_rem, t_act_str);
    send_json(fd, 200, json);
}

static void handle_list_games(int fd) {
    Ps4GameInfo *games = (Ps4GameInfo *)calloc(MAX_GAMES_LIST, sizeof(Ps4GameInfo));
    if (!games) { send_json(fd, 500, "{\"ok\":false,\"error\":\"oom\"}"); return; }
    int count = ps4_list_games(games, MAX_GAMES_LIST);
    size_t buf_cap = 32768;
    char *json = (char *)malloc(buf_cap);
    if (!json) { free(games); send_json(fd, 500, "{\"ok\":false,\"error\":\"oom\"}"); return; }

    size_t pos = (size_t)snprintf(json, buf_cap, "{\"ok\":true,\"count\":%d,\"games\":[", count);
    for (int i = 0; i < count; i++) {
        char esc_title[256];
        json_escape(games[i].title, esc_title, sizeof(esc_title));
        if (pos + 512 >= buf_cap) break;
        pos += (size_t)snprintf(json + pos, buf_cap - pos,
            "%s{\"title_id\":\"%s\",\"title\":\"%s\",\"has_icon\":%s,\"is_running\":%s}",
            (i > 0) ? "," : "", games[i].title_id, esc_title,
            games[i].has_icon ? "true" : "false", games[i].is_running ? "true" : "false");
    }
    snprintf(json + pos, buf_cap - pos, "]}");
    send_json(fd, 200, json);
    free(json);
    free(games);
}

static void handle_serve_game_icon(int fd, const char *path) {
    const char *p = path + 11;
    char tid[16] = {0};
    size_t i = 0;
    while (p[i] && p[i] != '.' && i < 15) { tid[i] = p[i]; i++; }
    tid[i] = '\0';

    char icon_path[256];
    if (ps4_get_game_icon_path(tid, icon_path, sizeof(icon_path)) != 0) {
        send_response(fd, 404, "Not Found", "text/plain", "Not Found", 9); return;
    }
    FILE *f = fopen(icon_path, "rb");
    if (!f) { send_response(fd, 404, "Not Found", "text/plain", "Not Found", 9); return; }
    fseek(f, 0, SEEK_END); long sz = ftell(f); fseek(f, 0, SEEK_SET);
    if (sz <= 0 || sz > MAX_ICON_SIZE) { fclose(f); send_response(fd, 404, "Not Found", "text/plain", "Invalid", 7); return; }
    unsigned char *buf = (unsigned char *)malloc((size_t)sz);
    if (!buf) { fclose(f); send_response(fd, 500, "Internal Server Error", "text/plain", "OOM", 3); return; }
    size_t rd = fread(buf, 1, (size_t)sz, f); fclose(f);
    send_response(fd, 200, "OK", "image/png", buf, rd);
    free(buf);
}

static void handle_game_launch(int fd, const char *body) {
    char tid[32] = {0};
    if (get_form_param(body, "title_id", tid, sizeof(tid)) != 0 || tid[0] == '\0') {
        send_json(fd, 400, "{\"ok\":false,\"error\":\"missing title_id\"}"); return;
    }
    int rc = ps4_launch_game(tid);
    if (rc == 0) {
        char msg[128];
        snprintf(msg, sizeof(msg), "PS4 WiFi Remote: Menjalankan %s...", tid);
        ps4_send_notification(msg, "cxml://psnotification/tex_icon_system");
        send_json(fd, 200, "{\"ok\":true}");
    } else {
        char err[128];
        snprintf(err, sizeof(err), "{\"ok\":false,\"error\":\"launch failed (%d)\"}", rc);
        send_json(fd, 500, err);
    }
}

static void handle_game_close(int fd) {
    int rc = ps4_close_running_game();
    if (rc == 1) {
        ps4_send_notification("PS4 WiFi Remote: Game berhasil ditutup.", "cxml://psnotification/tex_icon_system");
        send_json(fd, 200, "{\"ok\":true,\"closed\":true}");
    } else if (rc == 0) {
        send_json(fd, 200, "{\"ok\":true,\"closed\":false,\"message\":\"Tidak ada game yang sedang berjalan\"}");
    } else {
        send_json(fd, 500, "{\"ok\":false,\"error\":\"failed to close game\"}");
    }
}

static void handle_timer_start(int fd, const char *body) {
    char min_str[32] = {0}, act_str[32] = {0};
    if (get_form_param(body, "minutes", min_str, sizeof(min_str)) != 0) {
        send_json(fd, 400, "{\"ok\":false,\"error\":\"missing minutes\"}"); return;
    }
    int minutes = atoi(min_str);
    if (minutes < 1 || minutes > 360) {
        send_json(fd, 400, "{\"ok\":false,\"error\":\"minutes must be 1..360\"}"); return;
    }
    Ps4PowerAction act = PS4_POWER_SHUTDOWN;
    if (get_form_param(body, "action", act_str, sizeof(act_str)) == 0 && strcmp(act_str, "restmode") == 0) {
        act = PS4_POWER_RESTMODE;
    }
    pthread_mutex_lock(&g_timer_mtx);
    g_timer_active = 1;
    g_timer_end_ts = time(NULL) + (time_t)minutes * 60;
    g_timer_action = act;
    g_warned_5m  = (minutes <= 5) ? 1 : 0;
    g_warned_1m  = (minutes <= 1) ? 1 : 0;
    g_warned_15s = 0;
    pthread_mutex_unlock(&g_timer_mtx);

    char msg[192];
    snprintf(msg, sizeof(msg),
             "Timer PS4 aktif: PS4 akan %s otomatis dalam %d menit (game akan ditutup aman terlebih dahulu).",
             (act == PS4_POWER_RESTMODE) ? "Rest Mode" : "dimatikan", minutes);
    ps4_send_notification(msg, "cxml://psnotification/tex_icon_system");
    send_json(fd, 200, "{\"ok\":true}");
}

static void handle_timer_cancel(int fd) {
    pthread_mutex_lock(&g_timer_mtx);
    int was_active = g_timer_active;
    g_timer_active = 0;
    g_timer_end_ts = 0;
    pthread_mutex_unlock(&g_timer_mtx);
    if (was_active) ps4_send_notification("Timer PS4 dibatalkan.", "cxml://psnotification/tex_icon_system");
    send_json(fd, 200, "{\"ok\":true}");
}

static void handle_serve_image(int fd, const char *path) {
    const char *fname = path + 5;
    if (!is_safe_filename(fname)) { send_json(fd, 400, "{\"ok\":false,\"error\":\"invalid filename\"}"); return; }
    char fullpath[256];
    snprintf(fullpath, sizeof(fullpath), "%s/%s", PS4_REMOTE_DATA_DIR, fname);
    FILE *f = fopen(fullpath, "rb");
    if (!f) { send_response(fd, 404, "Not Found", "text/plain", "Not Found", 9); return; }
    fseek(f, 0, SEEK_END); long sz = ftell(f); fseek(f, 0, SEEK_SET);
    if (sz <= 0 || sz > MAX_UPLOAD_SIZE) { fclose(f); send_response(fd, 404, "Not Found", "text/plain", "Invalid File", 12); return; }
    unsigned char *buf = (unsigned char *)malloc((size_t)sz);
    if (!buf) { fclose(f); send_response(fd, 500, "Internal Server Error", "text/plain", "OOM", 3); return; }
    size_t rd = fread(buf, 1, (size_t)sz, f); fclose(f);
    send_response(fd, 200, "OK", "image/png", buf, rd);
    free(buf);
}

static void handle_upload_image(int fd, const unsigned char *body, size_t body_len) {
    if (!body || body_len == 0 || body_len > MAX_UPLOAD_SIZE) { send_json(fd, 400, "{\"ok\":false,\"error\":\"invalid image size\"}"); return; }
    ensure_data_dir();
    static unsigned int seq = 0; seq++;
    char fname[64], fullpath[256];
    snprintf(fname, sizeof(fname), "img_%lu_%u.png", (unsigned long)time(NULL), seq);
    snprintf(fullpath, sizeof(fullpath), "%s/%s", PS4_REMOTE_DATA_DIR, fname);
    FILE *f = fopen(fullpath, "wb");
    if (!f) { send_json(fd, 500, "{\"ok\":false,\"error\":\"failed to save image\"}"); return; }
    fwrite(body, 1, body_len, f); fclose(f);
    char resp[256];
    snprintf(resp, sizeof(resp), "{\"ok\":true,\"url\":\"http://127.0.0.1:%d/img/%s\"}", g_port, fname);
    send_json(fd, 200, resp);
}

static void handle_notify(int fd, const char *body) {
    char message[512], icon[512];
    if (get_form_param(body, "message", message, sizeof(message)) != 0 || message[0] == '\0') {
        send_json(fd, 400, "{\"ok\":false,\"error\":\"missing message\"}"); return;
    }
    if (get_form_param(body, "icon", icon, sizeof(icon)) != 0) icon[0] = '\0';
    int ret = ps4_send_notification(message, icon[0] ? icon : NULL);
    send_json(fd, (ret >= 0) ? 200 : 500, (ret >= 0) ? "{\"ok\":true}" : "{\"ok\":false,\"error\":\"notification failed\"}");
}

static void handle_power(int fd, const char *body) {
    char action[64];
    if (get_form_param(body, "action", action, sizeof(action)) != 0) {
        send_json(fd, 400, "{\"ok\":false,\"error\":\"missing action\"}"); return;
    }
    Ps4PowerAction act; const char *notice = NULL;
    if (strcmp(action, "shutdown") == 0) { act = PS4_POWER_SHUTDOWN; notice = "PS4 WiFi Remote: Menutup game & mematikan PS4..."; }
    else if (strcmp(action, "restmode") == 0) { act = PS4_POWER_RESTMODE; notice = "PS4 WiFi Remote: Menutup game & masuk Rest Mode..."; }
    else if (strcmp(action, "reboot") == 0) { act = PS4_POWER_REBOOT; notice = "PS4 WiFi Remote: Menutup game & restart PS4..."; }
    else { send_json(fd, 400, "{\"ok\":false,\"error\":\"unknown action\"}"); return; }

    send_json(fd, 200, "{\"ok\":true}");
    ps4_send_notification(notice, "cxml://psnotification/tex_icon_system");
    if (g_thread_started) {
        pthread_t pt;
        if (pthread_create(&pt, NULL, async_power_thread, (void *)(intptr_t)act) == 0) {
            pthread_detach(pt);
        }
    } else {
        g_pending_power_action = act;
        g_pending_power_valid = 1;
    }
}

static size_t parse_content_length(const char *headers) {
    const char *p = headers;
    while (p && *p) {
        if (strncasecmp(p, "Content-Length:", 15) == 0) return (size_t)strtoul(p + 15, NULL, 10);
        p = strchr(p, '\n'); if (p) p++;
    }
    return 0;
}

static ssize_t read_with_timeout(int fd, void *buf, size_t len, int timeout_sec) {
    fd_set rfds;
    FD_ZERO(&rfds);
    FD_SET(fd, &rfds);
    struct timeval tv;
    tv.tv_sec = timeout_sec;
    tv.tv_usec = 0;
    int sel = select(fd + 1, &rfds, NULL, NULL, &tv);
    if (sel <= 0) return sel;
    return read(fd, buf, len);
}

static void handle_client(int client_fd) {
    char *header_buf = (char *)malloc(MAX_HEADER_SIZE + 1);
    if (!header_buf) { close(client_fd); return; }

    size_t total_read = 0; char *header_end = NULL;
    while (total_read < MAX_HEADER_SIZE) {
        ssize_t n = read_with_timeout(client_fd, header_buf + total_read, MAX_HEADER_SIZE - total_read, 5);
        if (n <= 0) {
            if (total_read == 0) dlog("read_hdr n=%ld errno=%d", (long)n, errno);
            break;
        }
        total_read += (size_t)n;
        header_buf[total_read] = '\0';
        header_end = strstr(header_buf, "\r\n\r\n");
        if (header_end) break;
    }
    if (!header_end) { free(header_buf); close(client_fd); return; }

    size_t header_len = (size_t)(header_end - header_buf) + 4;
    *header_end = '\0';
    char method[16] = {0}, path[256] = {0};
    if (sscanf(header_buf, "%15s %255s", method, path) != 2) { free(header_buf); close(client_fd); return; }

    size_t content_length = parse_content_length(header_buf);
    if (content_length > MAX_UPLOAD_SIZE) {
        send_json(client_fd, 413, "{\"ok\":false,\"error\":\"payload too large\"}");
        free(header_buf); close(client_fd); return;
    }

    size_t already_have = total_read - header_len;
    unsigned char *body = NULL;
    if (content_length > 0) {
        body = (unsigned char *)malloc(content_length + 1);
        if (!body) { send_json(client_fd, 500, "{\"ok\":false,\"error\":\"oom\"}"); free(header_buf); close(client_fd); return; }
        size_t copy_len = (already_have > content_length) ? content_length : already_have;
        if (copy_len > 0) memcpy(body, header_buf + header_len, copy_len);
        size_t got = copy_len;
        while (got < content_length) {
            ssize_t n = read_with_timeout(client_fd, body + got, content_length - got, 5);
            if (n <= 0) break;
            got += (size_t)n;
        }
        body[got] = '\0';
        content_length = got;
    }

    const char *body_str = body ? (const char *)body : "";

    if (strcmp(method, "OPTIONS") == 0) send_response(client_fd, 200, "OK", "text/plain", "", 0);
    else if (strcmp(method, "GET") == 0 && (strcmp(path, "/") == 0 || strcmp(path, "/index.html") == 0)) send_response(client_fd, 200, "OK", "text/html; charset=utf-8", WEB_UI_HTML, sizeof(WEB_UI_HTML) - 1);
    else if (strcmp(method, "GET") == 0 && strcmp(path, "/api/status") == 0) handle_status(client_fd);
    else if (strcmp(method, "GET") == 0 && strcmp(path, "/api/games") == 0) handle_list_games(client_fd);
    else if (strcmp(method, "GET") == 0 && strncmp(path, "/game-icon/", 11) == 0) handle_serve_game_icon(client_fd, path);
    else if (strcmp(method, "GET") == 0 && strncmp(path, "/img/", 5) == 0) handle_serve_image(client_fd, path);
    else if (strcmp(method, "POST") == 0 && strcmp(path, "/api/upload-image") == 0) handle_upload_image(client_fd, body, content_length);
    else if (strcmp(method, "POST") == 0 && strcmp(path, "/api/notify") == 0) handle_notify(client_fd, body_str);
    else if (strcmp(method, "POST") == 0 && strcmp(path, "/api/power") == 0) handle_power(client_fd, body_str);
    else if (strcmp(method, "POST") == 0 && strcmp(path, "/api/game/launch") == 0) handle_game_launch(client_fd, body_str);
    else if (strcmp(method, "POST") == 0 && strcmp(path, "/api/game/close") == 0) handle_game_close(client_fd);
    else if (strcmp(method, "POST") == 0 && strcmp(path, "/api/timer/start") == 0) handle_timer_start(client_fd, body_str);
    else if (strcmp(method, "POST") == 0 && strcmp(path, "/api/timer/cancel") == 0) handle_timer_cancel(client_fd);
    else if (strcmp(method, "POST") == 0 && strcmp(path, "/api/quit") == 0) {
        send_json(client_fd, 200, "{\"ok\":true,\"quitting\":true}");
        g_running = 0;
    }
    else send_response(client_fd, 404, "Not Found", "text/plain", "Not Found", 9);

    if (body) free(body);
    free(header_buf);
    close(client_fd);
}

static void *server_thread_fn(void *arg) {
    (void)arg;
    ensure_data_dir();
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) { g_running = 0; return NULL; }
    int opt = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons((uint16_t)g_port);

    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) { close(fd); g_running = 0; return NULL; }
    if (listen(fd, 8) < 0) { close(fd); g_running = 0; return NULL; }
    dlog("server listening on port %d fd=%d", g_port, fd);
    g_listen_fd = fd;

    if (pthread_create(&g_timer_thread, NULL, timer_thread_fn, NULL) == 0) g_timer_thread_started = 1;

    while (g_running) {
        struct sockaddr_in client_addr;
        socklen_t client_len = sizeof(client_addr);
        int client_fd = accept(g_listen_fd, (struct sockaddr *)&client_addr, &client_len);
        if (client_fd < 0) { if (!g_running) break; usleep(50000); continue; }
        handle_client(client_fd);
    }

    if (g_listen_fd >= 0) { close(g_listen_fd); g_listen_fd = -1; }
    return NULL;
}

int http_server_run_blocking(int port) {
    ensure_data_dir();
    g_port = (port > 0) ? port : PS4_REMOTE_PORT;

    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        dlog("socket failed errno=%d", errno);
        return -1;
    }

    int opt = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons((uint16_t)g_port);

    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        dlog("bind(%d) failed errno=%d", g_port, errno);
        close(fd);
        return -2;
    }

    if (listen(fd, 8) < 0) {
        dlog("listen failed errno=%d", errno);
        close(fd);
        return -3;
    }

    g_listen_fd = fd;
    g_running = 1;
    dlog("blocking server listening on port %d fd=%d", g_port, fd);

    while (g_running) {
        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(g_listen_fd, &rfds);
        struct timeval tv;
        tv.tv_sec = 1;
        tv.tv_usec = 0;

        int sel = select(g_listen_fd + 1, &rfds, NULL, NULL, &tv);
        if (sel > 0 && FD_ISSET(g_listen_fd, &rfds)) {
            struct sockaddr_in client_addr;
            socklen_t client_len = sizeof(client_addr);
            int client_fd = accept(g_listen_fd, (struct sockaddr *)&client_addr, &client_len);
            if (client_fd >= 0) {
                handle_client(client_fd);
                if (g_pending_power_valid) {
                    Ps4PowerAction act = g_pending_power_action;
                    g_pending_power_valid = 0;
                    usleep(400000);
                    if (ps4_power_action_safe(act, 1) == 0) {
                        break;
                    }
                }
            }
        }
        check_timer_once();
    }

    if (g_listen_fd >= 0) {
        close(g_listen_fd);
        g_listen_fd = -1;
    }
    g_running = 0;
    return 0;
}

int http_server_start(int port) {
    if (g_running) return 0;
    g_port = (port > 0) ? port : PS4_REMOTE_PORT;
    g_running = 1;
    if (pthread_create(&g_server_thread, NULL, server_thread_fn, NULL) != 0) { g_running = 0; return -1; }
    g_thread_started = 1;
    return 0;
}

void http_server_stop(void) {
    g_running = 0;
    if (g_listen_fd >= 0) { shutdown(g_listen_fd, SHUT_RDWR); close(g_listen_fd); g_listen_fd = -1; }
    if (g_thread_started) { pthread_join(g_server_thread, NULL); g_thread_started = 0; }
    if (g_timer_thread_started) { pthread_join(g_timer_thread, NULL); g_timer_thread_started = 0; }
}

int http_server_is_running(void) { return g_running; }
