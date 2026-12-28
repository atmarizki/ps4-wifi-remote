#include "ps4_control.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include <unistd.h>
#include <signal.h>
#include <dirent.h>
#include <sys/stat.h>

/* Exact PS4 OrbisNotificationRequest layout (0xC30 bytes) */
typedef struct {
    int32_t  type;
    int32_t  reqId;
    int32_t  priority;
    int32_t  msgId;
    int32_t  targetId;
    int32_t  userId;
    int32_t  unk1;
    int32_t  unk2;
    int32_t  appId;
    int32_t  errorNum;
    int32_t  unk3;
    uint8_t  useIconImageUri;
    char     message[1024];
    char     iconUri[1024];
    char     unk[1024];
} Ps4NotifyReq;

extern int sceKernelSendNotificationRequest(int device, Ps4NotifyReq *req, size_t size, int blocking);
extern int sceKernelLoadStartModule(const char *name, size_t argc, const void *argv,
                                    uint32_t flags, void *opt, int *res);
extern int sceKernelDlsym(int handle, const char *symbol, void **addrp);

typedef struct {
    uint32_t size;
    int32_t  user_id;
    int32_t  app_opt;
    uint64_t crash_report;
    uint32_t check_flag;
} Ps4LncAppParam;

typedef union {
    uint32_t device;
    char ip_address[16];
    char raw[128];
} Ps4NetCtlInfo;

typedef int (*fn_void_t)(void);
typedef int (*fn_int_t)(int);
typedef int32_t (*fn_get_big_app_t)(uint32_t *app_id);
typedef int32_t (*fn_get_app_id_t)(const char *title_id);
typedef int32_t (*fn_lnc_kill_t)(uint32_t app_id);
typedef int32_t (*fn_sys_kill_t)(uint32_t app_id, int32_t opt, int32_t method, int32_t reason);
typedef uint32_t (*fn_lnc_launch_t)(const char *title_id, const char **argv, Ps4LncAppParam *param);
typedef int32_t (*fn_get_user_t)(int32_t *user_id);
typedef int (*fn_netctl_getinfo_t)(int code, Ps4NetCtlInfo *info);

static int g_sys_service_mod = -1;
static int g_user_service_mod = -1;

static int get_sys_service_module(void) {
    if (g_sys_service_mod >= 0) return g_sys_service_mod;
    g_sys_service_mod = sceKernelLoadStartModule("/system/common/lib/libSceSystemService.sprx", 0, NULL, 0, NULL, NULL);
    if (g_sys_service_mod < 0) {
        g_sys_service_mod = sceKernelLoadStartModule("libSceSystemService.sprx", 0, NULL, 0, NULL, NULL);
    }
    return g_sys_service_mod;
}

static int32_t get_active_user_id(void) {
    if (g_user_service_mod < 0) {
        g_user_service_mod = sceKernelLoadStartModule("/system/common/lib/libSceUserService.sprx", 0, NULL, 0, NULL, NULL);
        if (g_user_service_mod < 0) {
            g_user_service_mod = sceKernelLoadStartModule("libSceUserService.sprx", 0, NULL, 0, NULL, NULL);
        }
    }
    if (g_user_service_mod >= 0) {
        void *sym = NULL;
        int32_t uid = -1;
        if (sceKernelDlsym(g_user_service_mod, "sceUserServiceGetForegroundUser", &sym) == 0 && sym != NULL) {
            if (((fn_get_user_t)sym)(&uid) == 0 && uid > 0) return uid;
        }
        if (sceKernelDlsym(g_user_service_mod, "sceUserServiceGetInitialUser", &sym) == 0 && sym != NULL) {
            if (((fn_get_user_t)sym)(&uid) == 0 && uid > 0) return uid;
        }
    }
    return -1;
}

int ps4_send_notification(const char *message, const char *icon_uri) {
    if (!message || message[0] == '\0') return -1;

    Ps4NotifyReq req;
    memset(&req, 0, sizeof(req));
    req.type = 0;
    req.targetId = -1;
    req.userId = -1;
    req.useIconImageUri = 1;
    if (icon_uri && icon_uri[0] != '\0') {
        snprintf(req.iconUri, sizeof(req.iconUri), "%s", icon_uri);
    } else {
        snprintf(req.iconUri, sizeof(req.iconUri), "cxml://psnotification/tex_icon_system");
    }
    snprintf(req.message, sizeof(req.message), "%s", message);
    return sceKernelSendNotificationRequest(0, &req, sizeof(req), 0);
}

static uint16_t rd_u16(const unsigned char *p) {
    return (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t rd_u32(const unsigned char *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static int parse_param_sfo(const char *sfo_path, char *out_title, size_t title_len,
                           char *out_tid, size_t tid_len, char *out_cat, size_t cat_len) {
    FILE *f = fopen(sfo_path, "rb");
    if (!f) return -1;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz < 20 || sz > 65536) { fclose(f); return -1; }

    unsigned char *buf = (unsigned char *)malloc((size_t)sz);
    if (!buf) { fclose(f); return -1; }
    if (fread(buf, 1, (size_t)sz, f) != (size_t)sz) { free(buf); fclose(f); return -1; }
    fclose(f);

    if (buf[0] != 0x00 || buf[1] != 'P' || buf[2] != 'S' || buf[3] != 'F') { free(buf); return -1; }

    uint32_t key_table_off  = rd_u32(buf + 8);
    uint32_t data_table_off = rd_u32(buf + 12);
    uint32_t entry_count    = rd_u32(buf + 16);

    if (out_title && title_len) out_title[0] = '\0';
    if (out_tid && tid_len) out_tid[0] = '\0';
    if (out_cat && cat_len) out_cat[0] = '\0';

    for (uint32_t i = 0; i < entry_count; i++) {
        size_t eoff = 20 + (size_t)i * 16;
        if (eoff + 16 > (size_t)sz) break;
        uint16_t key_off  = rd_u16(buf + eoff);
        uint16_t data_fmt = rd_u16(buf + eoff + 2);
        uint32_t data_len = rd_u32(buf + eoff + 4);
        uint32_t data_off = rd_u32(buf + eoff + 12);

        size_t kpos = (size_t)key_table_off + key_off;
        size_t dpos = (size_t)data_table_off + data_off;
        if (kpos >= (size_t)sz || dpos >= (size_t)sz) continue;
        if (data_fmt != 0x0204 && data_fmt != 0x0004) continue;
        if (dpos + data_len > (size_t)sz) data_len = (uint32_t)((size_t)sz - dpos);

        const char *key = (const char *)(buf + kpos);
        const char *val = (const char *)(buf + dpos);

        if (strcmp(key, "TITLE") == 0 && out_title && title_len > 1) {
            size_t n = (data_len < title_len - 1) ? data_len : (title_len - 1);
            memcpy(out_title, val, n);
            out_title[n] = '\0';
        } else if (strcmp(key, "TITLE_ID") == 0 && out_tid && tid_len > 1) {
            size_t n = (data_len < tid_len - 1) ? data_len : (tid_len - 1);
            memcpy(out_tid, val, n);
            out_tid[n] = '\0';
        } else if (strcmp(key, "CATEGORY") == 0 && out_cat && cat_len > 1) {
            size_t n = (data_len < cat_len - 1) ? data_len : (cat_len - 1);
            memcpy(out_cat, val, n);
            out_cat[n] = '\0';
        }
    }

    free(buf);
    return 0;
}

static int is_valid_title_id(const char *s) {
    if (!s || strlen(s) != 9) return 0;
    for (size_t i = 0; i < 9; i++) {
        if (!isalnum((unsigned char)s[i])) return 0;
    }
    return 1;
}

static int file_exists(const char *path) {
    struct stat st;
    return (stat(path, &st) == 0 && S_ISREG(st.st_mode));
}

int ps4_get_game_icon_path(const char *title_id, char *out_path, size_t path_len) {
    if (!is_valid_title_id(title_id) || !out_path || path_len == 0) return -1;
    const char *bases[] = {
        "/user/appmeta/%s/icon0.png",
        "/system_data/priv/appmeta/%s/icon0.png"
    };
    for (int i = 0; i < 2; i++) {
        snprintf(out_path, path_len, bases[i], title_id);
        if (file_exists(out_path)) return 0;
    }
    return -1;
}

static int32_t query_app_id_for_title(const char *title_id) {
    int mod = get_sys_service_module();
    if (mod < 0) return -1;
    void *sym = NULL;
    if (sceKernelDlsym(mod, "sceLncUtilGetAppId", &sym) == 0 && sym != NULL) {
        return ((fn_get_app_id_t)sym)(title_id);
    }
    return -1;
}

int32_t ps4_get_running_game(char *out_title_id, size_t tid_len, char *out_title, size_t title_len) {
    if (out_title_id && tid_len) out_title_id[0] = '\0';
    if (out_title && title_len) out_title[0] = '\0';

    int mod = get_sys_service_module();
    uint32_t big_app_id = 0;
    int have_big = 0;

    if (mod >= 0) {
        void *sym = NULL;
        if (sceKernelDlsym(mod, "sceLncUtilGetAppIdOfRunningBigApp", &sym) == 0 && sym != NULL) {
            if (((fn_get_big_app_t)sym)(&big_app_id) == 0 && big_app_id > 0) have_big = 1;
        }
    }

    const char *dirs[] = { "/user/appmeta", "/system_data/priv/appmeta" };
    for (int d = 0; d < 2; d++) {
        DIR *dp = opendir(dirs[d]);
        if (!dp) continue;
        struct dirent *de;
        while ((de = readdir(dp)) != NULL) {
            if (!is_valid_title_id(de->d_name)) continue;
            if (strcmp(de->d_name, "WRMT00001") == 0) continue;

            int32_t aid = query_app_id_for_title(de->d_name);
            if (aid > 0 && (!have_big || (uint32_t)aid == big_app_id)) {
                char sfo[256];
                snprintf(sfo, sizeof(sfo), "%s/%s/param.sfo", dirs[d], de->d_name);
                char t[128] = {0}, tid[16] = {0}, cat[8] = {0};
                parse_param_sfo(sfo, t, sizeof(t), tid, sizeof(tid), cat, sizeof(cat));
                if (out_title_id && tid_len) snprintf(out_title_id, tid_len, "%s", de->d_name);
                if (out_title && title_len) snprintf(out_title, title_len, "%s", t[0] ? t : de->d_name);
                closedir(dp);
                return aid;
            }
        }
        closedir(dp);
    }

    return have_big ? (int32_t)big_app_id : 0;
}

static int compare_games(const void *a, const void *b) {
    const Ps4GameInfo *ga = (const Ps4GameInfo *)a;
    const Ps4GameInfo *gb = (const Ps4GameInfo *)b;
    if (ga->is_running != gb->is_running) return gb->is_running - ga->is_running;
    return strcasecmp(ga->title, gb->title);
}

int ps4_list_games(Ps4GameInfo *out_games, int max_games) {
    if (!out_games || max_games <= 0) return 0;

    int count = 0;
    const char *dirs[] = { "/user/appmeta", "/system_data/priv/appmeta" };

    for (int d = 0; d < 2 && count < max_games; d++) {
        DIR *dp = opendir(dirs[d]);
        if (!dp) continue;
        struct dirent *de;
        while ((de = readdir(dp)) != NULL && count < max_games) {
            if (!is_valid_title_id(de->d_name)) continue;
            if (strncmp(de->d_name, "NPXS", 4) == 0) continue;
            if (strcmp(de->d_name, "WRMT00001") == 0) continue;

            int dup = 0;
            for (int k = 0; k < count; k++) {
                if (strcmp(out_games[k].title_id, de->d_name) == 0) { dup = 1; break; }
            }
            if (dup) continue;

            char sfo[256];
            snprintf(sfo, sizeof(sfo), "%s/%s/param.sfo", dirs[d], de->d_name);
            if (!file_exists(sfo)) continue;

            Ps4GameInfo g;
            memset(&g, 0, sizeof(g));
            if (parse_param_sfo(sfo, g.title, sizeof(g.title), g.title_id, sizeof(g.title_id), g.category, sizeof(g.category)) != 0) continue;
            if (g.title_id[0] == '\0') snprintf(g.title_id, sizeof(g.title_id), "%s", de->d_name);
            if (g.title[0] == '\0') snprintf(g.title, sizeof(g.title), "%s", g.title_id);
            for (char *p = g.title; *p; p++) {
                if (*p == '\r' || *p == '\n' || *p == '\t') *p = ' ';
            }

            char icon_path[256];
            g.has_icon = (ps4_get_game_icon_path(g.title_id, icon_path, sizeof(icon_path)) == 0) ? 1 : 0;
            int32_t aid = query_app_id_for_title(g.title_id);
            g.is_running = (aid > 0) ? 1 : 0;

            out_games[count++] = g;
        }
        closedir(dp);
    }

    if (count > 1) qsort(out_games, (size_t)count, sizeof(Ps4GameInfo), compare_games);
    return count;
}

int ps4_launch_game(const char *title_id) {
    if (!is_valid_title_id(title_id)) return -1;
    int mod = get_sys_service_module();
    if (mod < 0) return -2;

    void *sym = NULL;
    if (sceKernelDlsym(mod, "sceLncUtilLaunchApp", &sym) != 0 || sym == NULL) return -3;

    Ps4LncAppParam param;
    memset(&param, 0, sizeof(param));
    param.size = sizeof(Ps4LncAppParam);
    param.user_id = get_active_user_id();
    param.app_opt = 0;
    param.crash_report = 0;
    param.check_flag = 2;

    uint32_t res = ((fn_lnc_launch_t)sym)(title_id, NULL, &param);
    return ((int32_t)res < 0) ? (int)res : 0;
}

int ps4_close_running_game(void) {
    char tid[16] = {0}, title[128] = {0};
    int32_t app_id = ps4_get_running_game(tid, sizeof(tid), title, sizeof(title));
    if (app_id <= 0) return 0;

    int mod = get_sys_service_module();
    if (mod < 0) return -1;

    void *sym = NULL;
    if (sceKernelDlsym(mod, "sceLncUtilKillApp", &sym) == 0 && sym != NULL) {
        if (((fn_lnc_kill_t)sym)((uint32_t)app_id) == 0) return 1;
    }
    if (sceKernelDlsym(mod, "sceSystemServiceKillApp", &sym) == 0 && sym != NULL) {
        if (((fn_sys_kill_t)sym)((uint32_t)app_id, -1, 0, 0) == 0) return 1;
    }
    return -2;
}

static long ps4_raw_syscall(long num, long a1, long a2, long a3) {
    long ret;
    __asm__ volatile (
        "syscall"
        : "=a"(ret)
        : "a"(num), "D"(a1), "S"(a2), "d"(a3)
        : "rcx", "r11", "memory"
    );
    return ret;
}

static int call_syscore_fallback(int is_reboot) {
    int evf = (int)ps4_raw_syscall(540, (long)"SceSysCoreReboot", 0, 0);
    if (evf >= 0) {
        ps4_raw_syscall(546, (long)evf, 0x4000, 0);
        ps4_raw_syscall(541, (long)evf, 0, 0);
    }
    return kill(1, is_reboot ? 30 : 31);
}

int ps4_power_action_safe(Ps4PowerAction action, int close_game_first) {
    if (close_game_first) {
        int closed = ps4_close_running_game();
        if (closed == 1) {
            ps4_send_notification("PS4 WiFi Remote: Menutup game dengan aman...", "cxml://psnotification/tex_icon_system");
            sleep(4);
        }
    }

    int mod = get_sys_service_module();
    if (mod >= 0) {
        void *sym = NULL;
        if (action == PS4_POWER_SHUTDOWN) {
            if (sceKernelDlsym(mod, "sceSystemStateMgrTurnOff", &sym) == 0 && sym != NULL) return ((fn_void_t)sym)();
        } else if (action == PS4_POWER_RESTMODE) {
            if (sceKernelDlsym(mod, "sceSystemStateMgrEnterStandby", &sym) == 0 && sym != NULL) return ((fn_int_t)sym)(0);
        } else if (action == PS4_POWER_REBOOT) {
            if (sceKernelDlsym(mod, "sceSystemStateMgrReboot", &sym) == 0 && sym != NULL) return ((fn_void_t)sym)();
        }
    }

    if (action == PS4_POWER_REBOOT) return call_syscore_fallback(1);
    if (action == PS4_POWER_SHUTDOWN) return call_syscore_fallback(0);
    return -1;
}

int ps4_power_action(Ps4PowerAction action) {
    return ps4_power_action_safe(action, 1);
}

int ps4_get_ip_address(char *buf, size_t buf_len) {
    if (!buf || buf_len == 0) return -1;
    snprintf(buf, buf_len, "0.0.0.0");

    int mod = sceKernelLoadStartModule("/system/common/lib/libSceNetCtl.sprx", 0, NULL, 0, NULL, NULL);
    if (mod < 0) mod = sceKernelLoadStartModule("libSceNetCtl.sprx", 0, NULL, 0, NULL, NULL);
    if (mod < 0) return -1;

    void *sym_init = NULL, *sym_info = NULL;
    if (sceKernelDlsym(mod, "sceNetCtlInit", &sym_init) == 0 && sym_init != NULL) {
        ((fn_void_t)sym_init)();
    }
    if (sceKernelDlsym(mod, "sceNetCtlGetInfo", &sym_info) == 0 && sym_info != NULL) {
        Ps4NetCtlInfo info;
        memset(&info, 0, sizeof(info));
        if (((fn_netctl_getinfo_t)sym_info)(14, &info) == 0 && info.ip_address[0] != '\0') {
            snprintf(buf, buf_len, "%s", info.ip_address);
            return 0;
        }
    }
    return -1;
}
