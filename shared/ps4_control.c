#include "ps4_control.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <signal.h>
#include <sys/syscall.h>

#include <orbis/libkernel.h>
#include <orbis/NetCtl.h>

int ps4_send_notification(const char *message, const char *icon_uri) {
    if (!message || message[0] == '\0') {
        return -1;
    }

    OrbisNotificationRequest req;
    memset(&req, 0, sizeof(req));

    req.type = NotificationRequest;
    req.reqId = 0;
    req.priority = 0;
    req.msgId = 0;
    req.targetId = -1;
    req.userId = -1;
    req.unk1 = 0;
    req.unk2 = 0;
    req.appId = 0;
    req.errorNum = 0;
    req.unk3 = 0;

    if (icon_uri && icon_uri[0] != '\0') {
        req.useIconImageUri = 1;
        snprintf(req.iconUri, sizeof(req.iconUri), "%s", icon_uri);
    } else {
        req.useIconImageUri = 1;
        snprintf(req.iconUri, sizeof(req.iconUri), "cxml://psnotification/tex_icon_system");
    }

    snprintf(req.message, sizeof(req.message), "%s", message);

    return sceKernelSendNotificationRequest(0, &req, sizeof(req), 0);
}

typedef int (*fn_void_t)(void);
typedef int (*fn_int_t)(int);

static int call_syscore_fallback(int is_reboot) {
    /* Fallback via SceSysCoreReboot event flag + init signal */
    int evf = (int)syscall(540, "SceSysCoreReboot");
    if (evf >= 0) {
        syscall(546, evf, is_reboot ? 0x4000 : 0x4000, 0);
        syscall(541, evf);
    }
    /* SIGUSR1 (30) = reboot/shutdown depending on evf; SIGUSR2 (31) = poweroff */
    return kill(1, is_reboot ? 30 : 31);
}

int ps4_power_action(Ps4PowerAction action) {
    /* Try clean system state transition via libSceSystemService.sprx first */
    int mod = sceKernelLoadStartModule("/system/common/lib/libSceSystemService.sprx", 0, NULL, 0, NULL, NULL);
    if (mod < 0) {
        mod = sceKernelLoadStartModule("libSceSystemService.sprx", 0, NULL, 0, NULL, NULL);
    }

    if (mod >= 0) {
        void *sym = NULL;
        if (action == PS4_POWER_SHUTDOWN) {
            if (sceKernelDlsym(mod, "sceSystemStateMgrTurnOff", &sym) == 0 && sym != NULL) {
                return ((fn_void_t)sym)();
            }
        } else if (action == PS4_POWER_RESTMODE) {
            if (sceKernelDlsym(mod, "sceSystemStateMgrEnterStandby", &sym) == 0 && sym != NULL) {
                return ((fn_int_t)sym)(0);
            }
        } else if (action == PS4_POWER_REBOOT) {
            if (sceKernelDlsym(mod, "sceSystemStateMgrReboot", &sym) == 0 && sym != NULL) {
                return ((fn_void_t)sym)();
            }
        }
    }

    /* Fallback if symbol resolution failed */
    if (action == PS4_POWER_REBOOT) {
        return call_syscore_fallback(1);
    } else if (action == PS4_POWER_SHUTDOWN) {
        return call_syscore_fallback(0);
    }

    return -1;
}

int ps4_get_ip_address(char *buf, size_t buf_len) {
    if (!buf || buf_len == 0) {
        return -1;
    }
    snprintf(buf, buf_len, "0.0.0.0");

    if (sceNetCtlInit() < 0) {
        /* May already be initialized in SceShellUI; continue anyway */
    }

    OrbisNetCtlInfo info;
    memset(&info, 0, sizeof(info));
    if (sceNetCtlGetInfo(ORBIS_NET_CTL_INFO_IP_ADDRESS, &info) == 0) {
        if (info.ip_address[0] != '\0') {
            snprintf(buf, buf_len, "%s", info.ip_address);
            return 0;
        }
    }

    return -1;
}
