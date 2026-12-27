#ifndef PS4_CONTROL_H
#define PS4_CONTROL_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    PS4_POWER_SHUTDOWN = 0,
    PS4_POWER_RESTMODE = 1,
    PS4_POWER_REBOOT   = 2
} Ps4PowerAction;

typedef struct {
    char title_id[16];
    char title[128];
    char category[8];
    int  has_icon;
    int  is_running;
} Ps4GameInfo;

int ps4_send_notification(const char *message, const char *icon_uri);
int ps4_power_action_safe(Ps4PowerAction action, int close_game_first);
int ps4_power_action(Ps4PowerAction action);
int ps4_get_ip_address(char *buf, size_t buf_len);
int ps4_list_games(Ps4GameInfo *out_games, int max_games);
int32_t ps4_get_running_game(char *out_title_id, size_t tid_len, char *out_title, size_t title_len);
int ps4_launch_game(const char *title_id);
int ps4_close_running_game(void);
int ps4_get_game_icon_path(const char *title_id, char *out_path, size_t path_len);

#ifdef __cplusplus
}
#endif

#endif /* PS4_CONTROL_H */
