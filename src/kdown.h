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
#define KDOWN_MAX_SUB_LANGS    16
#define KDOWN_MAX_SUB_LANG_LEN 24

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
    QUAL_2160P,
    QUAL_1440P,
    QUAL_1080P,
    QUAL_720P,
    QUAL_480P,
    QUAL_AUDIO,
    QUAL_COUNT
} kdown_quality_t;

typedef enum {
    VID_FMT_AUTO = 0,
    VID_FMT_MP4,
    VID_FMT_MKV,
    VID_FMT_WEBM,
    VID_FMT_COUNT
} kdown_video_fmt_t;

typedef enum {
    AUD_FMT_ORIG = 0,
    AUD_FMT_MP3,
    AUD_FMT_M4A,
    AUD_FMT_OPUS,
    AUD_FMT_FLAC,
    AUD_FMT_COUNT
} kdown_audio_fmt_t;

typedef enum {
    SUB_OFF = 0,
    SUB_SAVE,
    SUB_EMBED,
    SUB_COUNT
} kdown_sub_mode_t;

typedef struct {
    kdown_video_fmt_t video_fmt;
    kdown_audio_fmt_t audio_fmt;
    kdown_sub_mode_t  sub_mode;
    char              sub_lang[KDOWN_MAX_SUB_LANG_LEN]; /* "" = auto-pick best, "all", or lang key */
    bool              embed_metadata;
    bool              embed_thumbnail;
} kdown_dl_opts_t;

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
    char ext[KDOWN_MAX_EXT]; /* container ext without dot (e.g. "mp4"), "" if unknown */
    int max_height;          /* max video height in px (0 = unknown) */
    int fps;                 /* video frame rate (0 = unknown) */
    char codec[24];          /* normalized video codec label (e.g. "AV1", "VP9", "H.264") */
    uint64_t filesize_bytes; /* exact or approximate size in bytes (0 = unknown) */
    char size_str[24];       /* human-readable size (e.g. "142.3 MiB") */
    bool sub_known;          /* true if full metadata was probed (vs legacy/flat playlist) */
    bool has_manual_subs;    /* true if non-ignored manual subtitles exist */
    bool has_auto_subs;      /* true if non-ignored auto-captions exist */
    char manual_langs[KDOWN_MAX_SUB_LANGS][KDOWN_MAX_SUB_LANG_LEN];
    size_t manual_lang_count;
    size_t manual_total;
    char auto_langs[KDOWN_MAX_SUB_LANGS][KDOWN_MAX_SUB_LANG_LEN];
    size_t auto_lang_count;
    size_t auto_total;
    bool thumb_known;        /* true if thumbnail presence was probed */
    bool has_thumbnail;      /* true if thumbnail URL exists */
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
    kdown_dl_opts_t opts;
    bool sub_known;
    bool has_manual_subs;
    bool has_auto_subs;
    bool thumb_known;
    bool has_thumbnail;
    char probed_ext[KDOWN_MAX_EXT];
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
    int cand_scroll_px;
    kdown_quality_t quality;
    kdown_dl_opts_t dl_opts;
    bool picker_opts_open;
    bool has_ffmpeg;
    bool has_ffmpeg_checked;
    kdown_dl_kind_t picker_kind;
    char picker_dest_override[KDOWN_MAX_PATH];

    /* Downloads list */
    kdown_dl_t *dls;
    size_t dl_count;
    size_t dl_cap;
    size_t dl_sel;
    size_t dl_scroll;
    int dl_scroll_px;
    uint32_t next_dl_id;

    /* Settings, routing rules & privacy */
    kdown_settings_t settings;
    size_t settings_sel;
    size_t settings_scroll;
    int settings_scroll_px;
    char new_ext_pending[KDOWN_MAX_EXT];
    bool privacy_proxy_ok;
    bool tor_starting;
    int tor_bootstrap_pct;
    int64_t privacy_checked_ms;

    /* Transient status toast */
    char status_msg[KDOWN_MAX_TITLE];
    int64_t status_until_ms;

    /* Inline text editing state (caret/selection/drag managed by kbit_ui) */
    kdown_edit_target_t edit_target;
    int edit_index;
    char edit_prompt[KDOWN_MAX_STR];
    char edit_buf[KDOWN_MAX_PATH];
    char edit_suffix[KDOWN_MAX_EXT + 2]; /* locked file extension (e.g. ".pdf") */

    /* Runtime config options */
    int max_concurrent;
    bool file_dialog;
} kdown_state_t;

typedef struct {
    int    max_height;
    bool   audio_only;
    size_t selected_count;
    size_t total_count;

    bool   sub_known;
    bool   any_subs;
    bool   any_manual_subs;
    bool   any_auto_subs;
    size_t subs_cand_count;
    char   sub_langs[KDOWN_MAX_SUB_LANGS][KDOWN_MAX_SUB_LANG_LEN];
    bool   sub_lang_is_auto[KDOWN_MAX_SUB_LANGS];
    size_t sub_lang_count;
    size_t sub_lang_total;

    bool   thumb_known;
    bool   any_thumbnail;
    size_t thumb_cand_count;
    bool   all_webm;

    bool   can_subs;
    bool   can_embed_subs;
    bool   can_meta;
    bool   can_thumb;
    bool   can_audio_transcode;
    const char *sub_disabled_reason;
    const char *meta_disabled_reason;
    const char *thumb_disabled_reason;
} kdown_picker_info_t;

typedef struct {
    kdown_video_fmt_t video_fmt;
    kdown_audio_fmt_t audio_fmt;
    kdown_sub_mode_t  sub_mode;
    char              sub_lang[KDOWN_MAX_SUB_LANG_LEN];       /* yt-dlp --sub-langs arg */
    char              sub_lang_label[KDOWN_MAX_SUB_LANG_LEN]; /* UI display label */
    bool              sub_lang_is_auto;
    bool              write_manual;
    bool              write_auto;
    bool              embed_metadata;
    bool              embed_thumbnail;
    bool              is_webm;
} kdown_effective_opts_t;

/* Pure UI hit-testing contract between src/ui.c and src/main.c */
typedef enum {
    HIT_NONE = 0,
    HIT_PRIVACY_BADGE,
    HIT_SETTINGS_BTN,
    HIT_DL_ROW,
    HIT_CAND_ROW,
    HIT_QUALITY_PILL,
    HIT_VIDEO_FMT_PILL,
    HIT_AUDIO_FMT_PILL,
    HIT_OPTIONS_TOGGLE,
    HIT_SUB_MODE_PILL,
    HIT_SUB_LANG_BTN,
    HIT_META_TOGGLE,
    HIT_THUMB_TOGGLE,
    HIT_SELECT_ALL_BTN,
    HIT_DOWNLOAD_BTN,
    HIT_CANCEL_BTN,
    HIT_SETTINGS_ROW,
    HIT_SETTINGS_DEL_BTN,
    HIT_PICKER_NAME_BTN,
    HIT_PICKER_DIR_BTN,
    HIT_EDIT_ACTIVE,
    HIT_EDIT_SUBMIT,
    HIT_EDIT_CANCEL
} kdown_hit_kind_t;

typedef struct {
    kdown_hit_kind_t kind;
    int index;
} kdown_hit_t;

/* Quality, format, options, kind, category, privacy & status helpers (pure C) */
const char *kdown_quality_label(kdown_quality_t q);
const char *kdown_quality_key(kdown_quality_t q);
bool kdown_quality_parse(const char *s, kdown_quality_t *out);
const char *kdown_video_fmt_label(kdown_video_fmt_t f);
const char *kdown_video_fmt_ext(kdown_video_fmt_t f);
const char *kdown_audio_fmt_label(kdown_audio_fmt_t f);
const char *kdown_audio_fmt_ext(kdown_audio_fmt_t f);
const char *kdown_sub_mode_label(kdown_sub_mode_t m);
void kdown_dl_opts_default(kdown_dl_opts_t *opts);
int kdown_dl_opts_active_count(const kdown_dl_opts_t *opts);
void kdown_dl_opts_summary_eff(kdown_quality_t q, const kdown_effective_opts_t *eff,
                               char *out, size_t cap);
void kdown_dl_opts_summary(kdown_quality_t q, const kdown_dl_opts_t *opts,
                           char *out, size_t cap);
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
