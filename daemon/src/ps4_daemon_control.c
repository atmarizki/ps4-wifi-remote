#include "ps4_control.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include <unistd.h>
#include <signal.h>
#include <dirent.h>
#include <fcntl.h>
#include <stdarg.h>
#include <dlfcn.h>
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
extern int sceKernelDlsym(int handle, const char *symbol, void **addrp);

typedef struct {
    uint32_t size;
    int32_t  user_id;
    int32_t  app_opt;
    uint64_t crash_report;
    uint32_t check_flag;
} Ps4LncAppParam;

typedef int (*fn_void_t)(void);
typedef int (*fn_int_t)(int);
typedef int32_t (*fn_get_big_app_void_t)(void);
typedef int32_t (*fn_get_app_id_t)(const char *title_id);
typedef int32_t (*fn_lnc_kill_t)(uint32_t app_id);
typedef int32_t (*fn_sys_kill_t)(uint32_t app_id, int32_t opt, int32_t method, int32_t reason);
typedef uint32_t (*fn_lnc_launch_t)(const char *title_id, const char **argv, Ps4LncAppParam *param);
typedef int32_t (*fn_get_user_t)(int32_t *user_id);

static void clog(const char *fmt, ...) {
    int fd = open("/data/ps4_wifi_remote/daemon.log", O_WRONLY | O_CREAT | O_APPEND, 0666);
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

static long ps4_syscall4(long num, long a1, long a2, long a3, long a4) {
    long ret;
    register long r10 __asm__("r10") = a4;
    __asm__ volatile (
        "syscall"
        : "=a"(ret)
        : "a"(num), "D"(a1), "S"(a2), "d"(a3), "r"(r10)
        : "rcx", "r11", "memory"
    );
    return ret;
}

static int dynlib_load_prx(const char *name, int *out_handle) {
    int h = -1;
    long rc = ps4_syscall4(594, (long)name, 0, (long)&h, 0);
    if (rc == 0 && h >= 0) {
        *out_handle = h;
        return 0;
    }
    return -1;
}

static int dynlib_dlsym(int handle, const char *sym, void **out_addr) {
    void *addr = NULL;
    if (sceKernelDlsym(handle, sym, &addr) == 0 && addr != NULL) {
        *out_addr = addr;
        return 0;
    }
    long rc = ps4_syscall4(591, (long)handle, (long)sym, (long)&addr, 0);
    if (rc == 0 && addr != NULL) {
        *out_addr = addr;
        return 0;
    }
    return -1;
}

static void *g_dl_sys_service = NULL;
static void *g_dl_sys_core = NULL;
static void *g_dl_user_service = NULL;
static int g_dl_inited = 0;

static int g_prx_sys_service = -1;
static int g_prx_sys_core = -1;
static int g_prx_user_service = -1;
static int g_lnc_inited = 0;

static void init_dl_handles(void) {
    if (g_dl_inited) return;
    g_dl_inited = 1;

    g_dl_sys_service = dlopen("libSceSystemService.sprx", RTLD_LAZY);
    if (!g_dl_sys_service) g_dl_sys_service = dlopen("/system/common/lib/libSceSystemService.sprx", RTLD_LAZY);

    g_dl_sys_core = dlopen("libSceSysCore.sprx", RTLD_LAZY);
    if (!g_dl_sys_core) g_dl_sys_core = dlopen("/system/common/lib/libSceSysCore.sprx", RTLD_LAZY);

    g_dl_user_service = dlopen("libSceUserService.sprx", RTLD_LAZY);
    if (!g_dl_user_service) g_dl_user_service = dlopen("/system/common/lib/libSceUserService.sprx", RTLD_LAZY);

    clog("dlopen: sys_service=%p sys_core=%p user_service=%p",
         g_dl_sys_service, g_dl_sys_core, g_dl_user_service);
}

static void *resolve_sys_sym(const char *sym_name) {
    init_dl_handles();
    void *sym = NULL;

    if (g_dl_sys_service) {
        sym = dlsym(g_dl_sys_service, sym_name);
        if (sym) return sym;
    }
    if (g_dl_sys_core) {
        sym = dlsym(g_dl_sys_core, sym_name);
        if (sym) return sym;
    }
    sym = dlsym(RTLD_DEFAULT, sym_name);
    if (sym) return sym;

    if (g_prx_sys_service < 0) {
        int h = -1;
        if (dynlib_load_prx("libSceSystemService.sprx", &h) == 0 ||
            dynlib_load_prx("/system/common/lib/libSceSystemService.sprx", &h) == 0) {
            g_prx_sys_service = h;
        }
    }
    if (g_prx_sys_service >= 0 && dynlib_dlsym(g_prx_sys_service, sym_name, &sym) == 0 && sym != NULL) {
        return sym;
    }

    if (g_prx_sys_core < 0) {
        int h = -1;
        if (dynlib_load_prx("libSceSysCore.sprx", &h) == 0 ||
            dynlib_load_prx("/system/common/lib/libSceSysCore.sprx", &h) == 0) {
            g_prx_sys_core = h;
        }
    }
    if (g_prx_sys_core >= 0 && dynlib_dlsym(g_prx_sys_core, sym_name, &sym) == 0 && sym != NULL) {
        return sym;
    }

    return NULL;
}

static void ensure_lnc_initialized(void) {
    if (g_lnc_inited) return;
    g_lnc_inited = 1;
    void *sym = resolve_sys_sym("sceLncUtilInitialize");
    if (sym) {
        int rc = ((fn_void_t)sym)();
        clog("sceLncUtilInitialize rc=0x%x", (unsigned)rc);
    }
}

static int32_t get_active_user_id(void) {
    init_dl_handles();
    int32_t uid = -1;
    void *sym = NULL;

    if (g_dl_user_service) {
        sym = dlsym(g_dl_user_service, "sceUserServiceGetForegroundUser");
        if (sym && ((fn_get_user_t)sym)(&uid) == 0 && uid > 0) return uid;
        sym = dlsym(g_dl_user_service, "sceUserServiceGetInitialUser");
        if (sym && ((fn_get_user_t)sym)(&uid) == 0 && uid > 0) return uid;
    }

    if (g_prx_user_service < 0) {
        int h = -1;
        if (dynlib_load_prx("libSceUserService.sprx", &h) == 0 ||
            dynlib_load_prx("/system/common/lib/libSceUserService.sprx", &h) == 0) {
            g_prx_user_service = h;
        }
    }
    if (g_prx_user_service >= 0) {
        if (dynlib_dlsym(g_prx_user_service, "sceUserServiceGetForegroundUser", &sym) == 0 && sym != NULL) {
            if (((fn_get_user_t)sym)(&uid) == 0 && uid > 0) return uid;
        }
        if (dynlib_dlsym(g_prx_user_service, "sceUserServiceGetInitialUser", &sym) == 0 && sym != NULL) {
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

int32_t ps4_get_running_game(char *out_title_id, size_t tid_len, char *out_title, size_t title_len) {
    if (out_title_id && tid_len) out_title_id[0] = '\0';
    if (out_title && title_len) out_title[0] = '\0';
    return 0;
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
            g.is_running = 0;

            out_games[count++] = g;
        }
        closedir(dp);
    }

    if (count > 1) qsort(out_games, (size_t)count, sizeof(Ps4GameInfo), compare_games);
    return count;
}

int ps4_launch_game(const char *title_id) {
    if (!is_valid_title_id(title_id)) return -1;
    ensure_lnc_initialized();

    void *sym = resolve_sys_sym("sceLncUtilLaunchApp");
    if (!sym) sym = resolve_sys_sym("sceSystemServiceLaunchApp");
    if (!sym) {
        clog("launch: neither sceLncUtilLaunchApp nor sceSystemServiceLaunchApp found");
        return -3;
    }

    Ps4LncAppParam param;
    memset(&param, 0, sizeof(param));
    param.size = sizeof(Ps4LncAppParam);
    param.user_id = get_active_user_id();
    param.app_opt = 0;
    param.crash_report = 0;
    param.check_flag = 2;

    uint32_t res = ((fn_lnc_launch_t)sym)(title_id, NULL, &param);
    clog("launch(%s, uid=%d) -> 0x%x", title_id, (int)param.user_id, (unsigned)res);
    return ((int32_t)res < 0) ? (int)res : 0;
}

int ps4_close_running_game(void) {
    ensure_lnc_initialized();

    int32_t app_id = 0;
    void *sym = resolve_sys_sym("sceLncUtilGetAppIdOfRunningBigApp");
    if (sym) {
        app_id = ((fn_get_big_app_void_t)sym)();
        clog("GetAppIdOfRunningBigApp -> 0x%x", (unsigned)app_id);
    } else {
        clog("close: sceLncUtilGetAppIdOfRunningBigApp not found");
    }
    if (app_id <= 0) return 0;

    sym = resolve_sys_sym("sceLncUtilKillApp");
    if (sym) {
        int rc = ((fn_lnc_kill_t)sym)((uint32_t)app_id);
        clog("sceLncUtilKillApp(0x%x) -> 0x%x", (unsigned)app_id, (unsigned)rc);
        if (rc == 0) return 1;
    }
    sym = resolve_sys_sym("sceSystemServiceKillApp");
    if (sym) {
        int rc = ((fn_sys_kill_t)sym)((uint32_t)app_id, -1, 0, 0);
        clog("sceSystemServiceKillApp(0x%x) -> 0x%x", (unsigned)app_id, (unsigned)rc);
        if (rc == 0) return 1;
    }
    return -2;
}

static int call_syscore_fallback(int is_reboot) {
    int evf = (int)ps4_syscall4(540, (long)"SceSysCoreReboot", 0, 0, 0);
    if (evf >= 0) {
        ps4_syscall4(546, (long)evf, 0x4000, 0, 0);
        ps4_syscall4(541, (long)evf, 0, 0, 0);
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

    void *sym = NULL;
    if (action == PS4_POWER_SHUTDOWN) {
        sym = resolve_sys_sym("sceSystemStateMgrTurnOff");
        if (sym) {
            int rc = ((fn_void_t)sym)();
            clog("sceSystemStateMgrTurnOff -> 0x%x", (unsigned)rc);
            return rc;
        }
    } else if (action == PS4_POWER_RESTMODE) {
        sym = resolve_sys_sym("sceSystemStateMgrEnterStandby");
        if (sym) {
            int rc = ((fn_int_t)sym)(0);
            clog("sceSystemStateMgrEnterStandby -> 0x%x", (unsigned)rc);
            return rc;
        }
    } else if (action == PS4_POWER_REBOOT) {
        sym = resolve_sys_sym("sceSystemStateMgrReboot");
        if (sym) {
            int rc = ((fn_void_t)sym)();
            clog("sceSystemStateMgrReboot -> 0x%x", (unsigned)rc);
            return rc;
        }
    }
    clog("power action %d: no StateMgr symbol found, using fallback", (int)action);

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
    return -1;
}
