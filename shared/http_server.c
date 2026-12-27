#include "http_server.h"
#include "ps4_control.h"
#include "web_ui.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <unistd.h>
#include <errno.h>
#include <time.h>
#include <pthread.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <netinet/in.h>
#include <arpa/inet.h>

#define MAX_HEADER_SIZE   4096
#define MAX_UPLOAD_SIZE   (256 * 1024) /* 256 KB max PNG upload */

static volatile int g_running = 0;
static int g_listen_fd = -1;
static int g_port = PS4_REMOTE_PORT;
static pthread_t g_server_thread;
static int g_thread_started = 0;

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
            int hi = hex_val(src[1]);
            int lo = hex_val(src[2]);
            if (hi >= 0 && lo >= 0) {
                dst[i++] = (char)((hi << 4) | lo);
                src += 3;
                continue;
            }
        } else if (*src == '+') {
            dst[i++] = ' ';
            src++;
            continue;
        }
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

static int send_all(int fd, const void *buf, size_t len) {
    const char *p = (const char *)buf;
    size_t sent = 0;
    while (sent < len) {
        ssize_t n = send(fd, p + sent, len - sent, 0);
        if (n <= 0) {
            return -1;
        }
        sent += (size_t)n;
    }
    return 0;
}

static void send_response(int fd, int status_code, const char *status_text,
                          const char *content_type, const void *body, size_t body_len) {
    char header[512];
    int hlen = snprintf(
        header, sizeof(header),
        "HTTP/1.1 %d %s\r\n"
        "Content-Type: %s\r\n"
        "Content-Length: %zu\r\n"
        "Access-Control-Allow-Origin: *\r\n"
        "Cache-Control: no-store\r\n"
        "Connection: close\r\n"
        "\r\n",
        status_code, status_text, content_type, body_len
    );
    if (hlen > 0) {
        send_all(fd, header, (size_t)hlen);
    }
    if (body && body_len > 0) {
        send_all(fd, body, body_len);
    }
}

static void send_json(int fd, int code, const char *json) {
    send_response(fd, code, (code == 200) ? "OK" : "Bad Request",
                  "application/json; charset=utf-8", json, strlen(json));
}

static int is_safe_filename(const char *name) {
    if (!name || name[0] == '\0' || strlen(name) > 64) return 0;
    for (const char *p = name; *p; p++) {
        if (!(isalnum((unsigned char)*p) || *p == '_' || *p == '-' || *p == '.')) {
            return 0;
        }
    }
    if (strstr(name, "..") != NULL) return 0;
    return 1;
}

static void handle_serve_image(int fd, const char *path) {
    const char *fname = path + 5; /* skip "/img/" */
    if (!is_safe_filename(fname)) {
        send_json(fd, 400, "{\"ok\":false,\"error\":\"invalid filename\"}");
        return;
    }

    char fullpath[256];
    snprintf(fullpath, sizeof(fullpath), "%s/%s", PS4_REMOTE_DATA_DIR, fname);

    FILE *f = fopen(fullpath, "rb");
    if (!f) {
        send_response(fd, 404, "Not Found", "text/plain", "Not Found", 9);
        return;
    }

    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz <= 0 || sz > MAX_UPLOAD_SIZE) {
        fclose(f);
        send_response(fd, 404, "Not Found", "text/plain", "Invalid File", 12);
        return;
    }

    unsigned char *buf = (unsigned char *)malloc((size_t)sz);
    if (!buf) {
        fclose(f);
        send_response(fd, 500, "Internal Server Error", "text/plain", "OOM", 3);
        return;
    }
    size_t rd = fread(buf, 1, (size_t)sz, f);
    fclose(f);

    send_response(fd, 200, "OK", "image/png", buf, rd);
    free(buf);
}

static void handle_upload_image(int fd, const unsigned char *body, size_t body_len) {
    if (!body || body_len == 0 || body_len > MAX_UPLOAD_SIZE) {
        send_json(fd, 400, "{\"ok\":false,\"error\":\"invalid image size\"}");
        return;
    }

    ensure_data_dir();

    static unsigned int seq = 0;
    seq++;
    unsigned long ts = (unsigned long)time(NULL);
    char fname[64];
    snprintf(fname, sizeof(fname), "img_%lu_%u.png", ts, seq);

    char fullpath[256];
    snprintf(fullpath, sizeof(fullpath), "%s/%s", PS4_REMOTE_DATA_DIR, fname);

    FILE *f = fopen(fullpath, "wb");
    if (!f) {
        send_json(fd, 500, "{\"ok\":false,\"error\":\"failed to save image\"}");
        return;
    }
    fwrite(body, 1, body_len, f);
    fclose(f);

    char resp[256];
    snprintf(resp, sizeof(resp),
             "{\"ok\":true,\"url\":\"http://127.0.0.1:%d/img/%s\"}",
             g_port, fname);
    send_json(fd, 200, resp);
}

static void handle_notify(int fd, const char *body) {
    char message[512];
    char icon[512];

    if (get_form_param(body, "message", message, sizeof(message)) != 0 || message[0] == '\0') {
        send_json(fd, 400, "{\"ok\":false,\"error\":\"missing message\"}");
        return;
    }
    if (get_form_param(body, "icon", icon, sizeof(icon)) != 0) {
        icon[0] = '\0';
    }

    int ret = ps4_send_notification(message, icon[0] ? icon : NULL);
    if (ret >= 0) {
        send_json(fd, 200, "{\"ok\":true}");
    } else {
        send_json(fd, 500, "{\"ok\":false,\"error\":\"notification failed\"}");
    }
}

static void handle_power(int fd, const char *body) {
    char action[64];
    if (get_form_param(body, "action", action, sizeof(action)) != 0) {
        send_json(fd, 400, "{\"ok\":false,\"error\":\"missing action\"}");
        return;
    }

    Ps4PowerAction act;
    const char *notice = NULL;
    if (strcmp(action, "shutdown") == 0) {
        act = PS4_POWER_SHUTDOWN;
        notice = "PS4 WiFi Remote: Mematikan PS4...";
    } else if (strcmp(action, "restmode") == 0) {
        act = PS4_POWER_RESTMODE;
        notice = "PS4 WiFi Remote: Masuk ke Mode Istirahat...";
    } else if (strcmp(action, "reboot") == 0) {
        act = PS4_POWER_REBOOT;
        notice = "PS4 WiFi Remote: Merestart PS4...";
    } else {
        send_json(fd, 400, "{\"ok\":false,\"error\":\"unknown action\"}");
        return;
    }

    send_json(fd, 200, "{\"ok\":true}");
    ps4_send_notification(notice, "cxml://psnotification/tex_icon_system");
    usleep(500000); /* 0.5s so HTTP response & notification flush cleanly */
    ps4_power_action(act);
}

static size_t parse_content_length(const char *headers) {
    const char *p = headers;
    while (p && *p) {
        if (strncasecmp(p, "Content-Length:", 15) == 0) {
            return (size_t)strtoul(p + 15, NULL, 10);
        }
        p = strchr(p, '\n');
        if (p) p++;
    }
    return 0;
}

static void handle_client(int client_fd) {
    struct timeval tv;
    tv.tv_sec = 5;
    tv.tv_usec = 0;
    setsockopt(client_fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(client_fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    char *header_buf = (char *)malloc(MAX_HEADER_SIZE + 1);
    if (!header_buf) {
        close(client_fd);
        return;
    }

    size_t total_read = 0;
    char *header_end = NULL;

    while (total_read < MAX_HEADER_SIZE) {
        ssize_t n = recv(client_fd, header_buf + total_read, MAX_HEADER_SIZE - total_read, 0);
        if (n <= 0) break;
        total_read += (size_t)n;
        header_buf[total_read] = '\0';
        header_end = strstr(header_buf, "\r\n\r\n");
        if (header_end) break;
    }

    if (!header_end) {
        free(header_buf);
        close(client_fd);
        return;
    }

    size_t header_len = (size_t)(header_end - header_buf) + 4;
    *header_end = '\0';

    char method[16] = {0};
    char path[256] = {0};
    if (sscanf(header_buf, "%15s %255s", method, path) != 2) {
        free(header_buf);
        close(client_fd);
        return;
    }

    size_t content_length = parse_content_length(header_buf);
    if (content_length > MAX_UPLOAD_SIZE) {
        send_json(client_fd, 413, "{\"ok\":false,\"error\":\"payload too large\"}");
        free(header_buf);
        close(client_fd);
        return;
    }

    size_t already_have = total_read - header_len;
    unsigned char *body = NULL;
    if (content_length > 0) {
        body = (unsigned char *)malloc(content_length + 1);
        if (!body) {
            send_json(client_fd, 500, "{\"ok\":false,\"error\":\"oom\"}");
            free(header_buf);
            close(client_fd);
            return;
        }
        size_t copy_len = (already_have > content_length) ? content_length : already_have;
        if (copy_len > 0) {
            memcpy(body, header_buf + header_len, copy_len);
        }
        size_t got = copy_len;
        while (got < content_length) {
            ssize_t n = recv(client_fd, body + got, content_length - got, 0);
            if (n <= 0) break;
            got += (size_t)n;
        }
        body[got] = '\0';
        content_length = got;
    }

    if (strcmp(method, "OPTIONS") == 0) {
        send_response(client_fd, 200, "OK", "text/plain", "", 0);
    } else if (strcmp(method, "GET") == 0 && (strcmp(path, "/") == 0 || strcmp(path, "/index.html") == 0)) {
        send_response(client_fd, 200, "OK", "text/html; charset=utf-8", WEB_UI_HTML, sizeof(WEB_UI_HTML) - 1);
    } else if (strcmp(method, "GET") == 0 && strcmp(path, "/api/status") == 0) {
        char status_json[128];
        snprintf(status_json, sizeof(status_json),
                 "{\"ok\":true,\"app\":\"PS4 WiFi Remote\",\"version\":\"1.0.0\",\"port\":%d}",
                 g_port);
        send_json(client_fd, 200, status_json);
    } else if (strcmp(method, "GET") == 0 && strncmp(path, "/img/", 5) == 0) {
        handle_serve_image(client_fd, path);
    } else if (strcmp(method, "POST") == 0 && strcmp(path, "/api/upload-image") == 0) {
        handle_upload_image(client_fd, body, content_length);
    } else if (strcmp(method, "POST") == 0 && strcmp(path, "/api/notify") == 0) {
        handle_notify(client_fd, body ? (const char *)body : "");
    } else if (strcmp(method, "POST") == 0 && strcmp(path, "/api/power") == 0) {
        handle_power(client_fd, body ? (const char *)body : "");
    } else {
        send_response(client_fd, 404, "Not Found", "text/plain", "Not Found", 9);
    }

    if (body) free(body);
    free(header_buf);
    close(client_fd);
}

static void *server_thread_fn(void *arg) {
    (void)arg;

    ensure_data_dir();

    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        g_running = 0;
        return NULL;
    }

    int opt = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons((uint16_t)g_port);

    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        close(fd);
        g_running = 0;
        return NULL;
    }

    if (listen(fd, 8) < 0) {
        close(fd);
        g_running = 0;
        return NULL;
    }

    g_listen_fd = fd;

    while (g_running) {
        struct sockaddr_in client_addr;
        socklen_t client_len = sizeof(client_addr);
        int client_fd = accept(g_listen_fd, (struct sockaddr *)&client_addr, &client_len);
        if (client_fd < 0) {
            if (!g_running) break;
            usleep(50000);
            continue;
        }
        handle_client(client_fd);
    }

    if (g_listen_fd >= 0) {
        close(g_listen_fd);
        g_listen_fd = -1;
    }
    return NULL;
}

int http_server_start(int port) {
    if (g_running) return 0;
    g_port = (port > 0) ? port : PS4_REMOTE_PORT;
    g_running = 1;
    if (pthread_create(&g_server_thread, NULL, server_thread_fn, NULL) != 0) {
        g_running = 0;
        return -1;
    }
    g_thread_started = 1;
    return 0;
}

void http_server_stop(void) {
    g_running = 0;
    if (g_listen_fd >= 0) {
        shutdown(g_listen_fd, SHUT_RDWR);
        close(g_listen_fd);
        g_listen_fd = -1;
    }
    if (g_thread_started) {
        pthread_join(g_server_thread, NULL);
        g_thread_started = 0;
    }
}

int http_server_is_running(void) {
    return g_running;
}
