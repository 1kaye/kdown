#ifndef KDOWN_H
#define KDOWN_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

#define KDOWN_APP_ID           "kdown"
#define KDOWN_DEFAULT_W        780
#define KDOWN_DEFAULT_H        500

#define KDOWN_MAX_URL          2048
#define KDOWN_MAX_TITLE        256
#define KDOWN_MAX_PATH         1024
#define KDOWN_MAX_STR          64
#define KDOWN_MAX_CANDIDATES   256
#define KDOWN_MAX_DOWNLOADS    128
#define KDOWN_MAX_EXTRA_MEDIA  64
#define KDOWN_MAX_EXT_RULES    64
#define KDOWN_MAX_EXT          32
#define KDOWN_MAX_RULE_LABEL   64

typedef enum {
    MODE_DOWNLOADS = 0,
    MODE_PROBING,
    MODE_PICKER,
    MODE_SETTINGS
} kdown_mode_t;

typedef enum {
    DL_KIND_MEDIA = 0, /* yt-dlp video/audio download */
    DL_KIND_FILE       /* direct curl file download */
} kdown_dl_kind_t;

typedef enum {
    QUAL_BEST = 0,
    QUAL_1080P,
    QUAL_720P,
    QUAL_480P,
    QUAL_AUDIO,
    QUAL_COUNT
} kdown_quality_t;

typedef enum {
    DL_QUEUED = 0,
    DL_RUNNING,
    DL_DONE,
    DL_ERROR,
    DL_CANCELLED
} kdown_dl_status_t;

typedef enum {
    CAND_SRC_YTDLP = 0,
    CAND_SRC_PAGE,
    CAND_SRC_DOM,
    CAND_SRC_FILE
} kdown_cand_source_t;

typedef enum {
    PRIV_TOR = 0,      /* Tor SOCKS5h (socks5h://127.0.0.1:9050) */
    PRIV_PROXY,        /* Custom SOCKS5h / HTTP proxy */
    PRIV_DOH,          /* Direct HTTPS + DNS-over-HTTPS (--doh-url) */
    PRIV_COUNT
} kdown_privacy_mode_t;

typedef enum {
    CAT_DEFAULT = 0,   /* Fallback download_dir (~/Downloads) */
    CAT_DOCUMENTS,     /* ~/Documents */
    CAT_VIDEO,         /* ~/Videos */
    CAT_AUDIO,         /* ~/Music */
    CAT_IMAGES,        /* ~/Pictures */
    CAT_ARCHIVES,      /* ~/Downloads/Archives */
    CAT_PROGRAMS,      /* ~/Downloads/Programs */
    CAT_COUNT
} kdown_cat_t;

/* Logical interactive row indices for MODE_SETTINGS:
 *   0..4: Privacy controls
 *   5..5+CAT_COUNT-1: Default category folders
 *   SET_ROW_EXT_BASE..SET_ROW_EXT_BASE+ext_rule_count-1: Custom extension rules
 *   SET_ROW_EXT_BASE+ext_rule_count: [+ Add extension rule] */
typedef enum {
    SET_ROW_PRIV_MODE = 0,
    SET_ROW_PRIV_STRICT,
    SET_ROW_PRIV_HTTPS,
    SET_ROW_PRIV_PROXY_URL,
    SET_ROW_PRIV_DOH_URL,
    SET_ROW_CAT_BASE,
    SET_ROW_EXT_BASE = SET_ROW_CAT_BASE + CAT_COUNT
} kdown_settings_row_t;

typedef enum {
    EDIT_NONE = 0,
    EDIT_PICKER_NAME,      /* inline edit of filename in MODE_PICKER (DL_KIND_FILE) */
    EDIT_PICKER_DIR,       /* inline edit of destination folder in MODE_PICKER */
    EDIT_SET_PROXY_URL,    /* inline edit of privacy.proxy_url */
    EDIT_SET_DOH_URL,      /* inline edit of privacy.doh_url */
    EDIT_SET_CAT_DIR,      /* inline edit of category folder (edit_index = kdown_cat_t) */
    EDIT_SET_EXT_DIR,      /* inline edit of ext rule folder (edit_index = rule idx) */
    EDIT_SET_NEW_EXT,      /* step 1 of adding rule: type extension e.g. ".iso" */
    EDIT_SET_NEW_EXT_DIR   /* step 2 of adding rule: type folder path */
} kdown_edit_target_t;

typedef struct {
    char ext[KDOWN_MAX_EXT];  /* normalized lowercase without leading dot, e.g. "pdf", "tar.gz" */
    char dir[KDOWN_MAX_PATH]; /* expanded absolute path */
} kdown_ext_rule_t;

typedef struct {
    kdown_privacy_mode_t mode;
    char tor_proxy[KDOWN_MAX_URL]; /* default "socks5h://127.0.0.1:9050" */
    char proxy_url[KDOWN_MAX_URL]; /* user custom SOCKS5h/HTTP proxy */
    char doh_url[KDOWN_MAX_URL];   /* default "https://dns.quad9.net/dns-query" */
    bool https_only;               /* default true */
    bool strict_privacy;           /* default true (fail-closed) */
} kdown_privacy_t;

typedef struct {
    kdown_privacy_t privacy;
    char cat_dirs[CAT_COUNT][KDOWN_MAX_PATH]; /* cat_dirs[CAT_DEFAULT] mirrors download_dir */
    kdown_ext_rule_t ext_rules[KDOWN_MAX_EXT_RULES];
    size_t ext_rule_count;
} kdown_settings_t;

typedef struct {
    char title[KDOWN_MAX_TITLE];
    char url[KDOWN_MAX_URL];
    char filename[KDOWN_MAX_TITLE];
    char dest_dir[KDOWN_MAX_PATH];
    char rule_label[KDOWN_MAX_RULE_LABEL];
    char duration[KDOWN_MAX_STR];
    char format_summary[KDOWN_MAX_STR];
    kdown_cand_source_t source;
    kdown_dl_kind_t kind;
    bool selected;
} kdown_candidate_t;

typedef struct {
    uint32_t id;
    pid_t pid;
    int pipe_fd;
    kdown_dl_kind_t kind;
    char title[KDOWN_MAX_TITLE];
    char url[KDOWN_MAX_URL];
    char dest_dir[KDOWN_MAX_PATH];
    char filename[KDOWN_MAX_TITLE];
    char part_path[KDOWN_MAX_PATH];       /* curl: <dest_dir>/<filename>.kdown.part */
    char tmp_dir[KDOWN_MAX_PATH];         /* yt-dlp: <dest_dir>/.kdown-tmp-<id> */
    char rule_label[KDOWN_MAX_RULE_LABEL];
    kdown_quality_t quality;
    float percent;
    char speed_str[KDOWN_MAX_STR];
    char eta_str[KDOWN_MAX_STR];
    char size_str[KDOWN_MAX_STR];
    kdown_dl_status_t status;
    char err_msg[KDOWN_MAX_TITLE];
    char line_buf[1024];
    size_t line_len;
} kdown_dl_t;

typedef struct {
    char download_dir[KDOWN_MAX_PATH];
    kdown_mode_t mode;

    /* Active probe state */
    char probe_url[KDOWN_MAX_URL];
    char probe_title[KDOWN_MAX_TITLE];
    char probe_err[KDOWN_MAX_TITLE];

    /* Video picker / direct file confirmation candidates */
    kdown_candidate_t *cands;
    size_t cand_count;
    size_t cand_cap;
    size_t cand_sel;
    size_t cand_scroll;
    kdown_quality_t quality;
    kdown_dl_kind_t picker_kind;
    char picker_dest_override[KDOWN_MAX_PATH];

    /* Downloads list */
    kdown_dl_t *dls;
    size_t dl_count;
    size_t dl_cap;
    size_t dl_sel;
    size_t dl_scroll;
    uint32_t next_dl_id;

    /* Settings, routing rules & privacy */
    kdown_settings_t settings;
    size_t settings_sel;
    size_t settings_scroll;
    char new_ext_pending[KDOWN_MAX_EXT];
    bool privacy_proxy_ok;
    bool tor_starting;
    int tor_bootstrap_pct;
    int64_t privacy_checked_ms;

    /* Transient status toast */
    char status_msg[KDOWN_MAX_TITLE];
    int64_t status_until_ms;

    /* Inline text editing state */
    kdown_edit_target_t edit_target;
    int edit_index;
    char edit_prompt[KDOWN_MAX_STR];
    char edit_buf[KDOWN_MAX_PATH];
    char edit_suffix[KDOWN_MAX_EXT + 2]; /* locked file extension (e.g. ".pdf") */
    size_t edit_cursor;
    size_t edit_anchor;                  /* selection anchor (== edit_cursor when none) */

    /* Runtime config options */
    int max_concurrent;
    bool file_dialog;

    /* Pointer hover state (logical UI feedback, optional) */
    bool hover_privacy;
    bool hover_settings_btn;
    int hover_quality;      /* -1 when none, else 0..QUAL_COUNT-1 */
    bool hover_dl_btn;
    bool hover_cancel_btn;
    bool hover_picker_name;
    bool hover_picker_dir;
    int hover_settings_row; /* -1 when none, else 0..kdown_settings_row_count-1 */
    int hover_settings_del; /* -1 when none, else ext_rule index */
} kdown_state_t;

/* Pure UI hit-testing contract between src/ui.c and src/main.c */
typedef enum {
    HIT_NONE = 0,
    HIT_PRIVACY_BADGE,
    HIT_SETTINGS_BTN,
    HIT_DL_ROW,
    HIT_CAND_ROW,
    HIT_QUALITY_PILL,
    HIT_DOWNLOAD_BTN,
    HIT_CANCEL_BTN,
    HIT_SETTINGS_ROW,
    HIT_SETTINGS_DEL_BTN,
    HIT_PICKER_NAME_BTN,
    HIT_PICKER_DIR_BTN
} kdown_hit_kind_t;

typedef struct {
    kdown_hit_kind_t kind;
    int index;
} kdown_hit_t;

/* Quality, kind, category, privacy & status helpers (pure C, implemented in core) */
const char *kdown_quality_label(kdown_quality_t q);
const char *kdown_quality_key(kdown_quality_t q);
bool kdown_quality_parse(const char *s, kdown_quality_t *out);
const char *kdown_dl_status_label(kdown_dl_status_t st);
const char *kdown_dl_kind_label(kdown_dl_kind_t kind);
const char *kdown_cat_label(kdown_cat_t cat);
const char *kdown_cat_key(kdown_cat_t cat);
bool kdown_cat_parse(const char *s, kdown_cat_t *out);
const char *kdown_privacy_label(kdown_privacy_mode_t m);
const char *kdown_privacy_key(kdown_privacy_mode_t m);
bool kdown_privacy_parse(const char *s, kdown_privacy_mode_t *out);
size_t kdown_settings_row_count(const kdown_state_t *st);

/* State management helpers (pure C, no Wayland deps) */
void kdown_state_init(kdown_state_t *st);
void kdown_state_free(kdown_state_t *st);
void kdown_state_set_download_dir(kdown_state_t *st, const char *dir);
bool kdown_state_add_candidate(kdown_state_t *st, const kdown_candidate_t *cand);
void kdown_state_clear_candidates(kdown_state_t *st);
size_t kdown_state_selected_cand_count(const kdown_state_t *st);
kdown_dl_t *kdown_state_add_download(kdown_state_t *st, const char *url,
                                     const char *title, const char *dest_dir,
                                     kdown_quality_t quality);
kdown_dl_t *kdown_state_add_file_download(kdown_state_t *st, const char *url,
                                          const char *filename, const char *dest_dir,
                                          const char *rule_label);
void kdown_state_remove_download(kdown_state_t *st, size_t idx);
void kdown_state_set_status(kdown_state_t *st, const char *msg,
                            int64_t now_ms, int duration_ms);

#endif /* KDOWN_H */
