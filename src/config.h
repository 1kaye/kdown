#ifndef KDOWN_CONFIG_H
#define KDOWN_CONFIG_H

#include "kdown.h"
#include <stdbool.h>
#include <stddef.h>

#define KDOWN_SYS_CONFIG_PATH "/etc/kdown/config.toml"

typedef struct {
    char download_dir[KDOWN_MAX_PATH];
    kdown_quality_t default_quality;
    int max_concurrent;
    bool file_dialog;
    kdown_settings_t settings;
} kdown_config_t;

void config_default(kdown_config_t *cfg);
bool config_user_path(char *buf, size_t cap);
bool config_mkdir_p(const char *dir);
void config_expand_tilde(const char *in, char *out, size_t cap);
bool config_bootstrap(const char *dst_path, const char *sys_path);
bool config_parse_buf(const char *buf, size_t len, kdown_config_t *cfg);
bool config_load_file(const char *path, kdown_config_t *cfg);
bool config_save_file(const char *path, const kdown_config_t *cfg);

#endif /* KDOWN_CONFIG_H */
