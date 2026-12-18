#ifndef KDOWN_H
#define KDOWN_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

#define KDOWN_APP_ID           "kdown"
#define KDOWN_DEFAULT_W        760
#define KDOWN_DEFAULT_H        480

#define KDOWN_MAX_URL          2048
#define KDOWN_MAX_TITLE        256
#define KDOWN_MAX_PATH         1024
#define KDOWN_MAX_STR          64
#define KDOWN_MAX_CANDIDATES   256
#define KDOWN_MAX_DOWNLOADS    128
#define KDOWN_MAX_EXTRA_MEDIA  64

typedef enum {
    MODE_DOWNLOADS = 0,
    MODE_PROBING,
    MODE_PICKER
} kdown_mode_t;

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
    CAND_SRC_DOM
} kdown_cand_source_t;

typedef struct {
    char title[KDOWN_MAX_TITLE];
    char url[KDOWN_MAX_URL];
    char duration[KDOWN_MAX_STR];
    char format_summary[KDOWN_MAX_STR];
    kdown_cand_source_t source;
    bool selected;
} kdown_candidate_t;

typedef struct {
    uint32_t id;
    pid_t pid;
    int pipe_fd;
    char title[KDOWN_MAX_TITLE];
    char url[KDOWN_MAX_URL];
    char dest_dir[KDOWN_MAX_PATH];
    char filename[KDOWN_MAX_TITLE];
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

    /* Video picker candidates */
    kdown_candidate_t *cands;
    size_t cand_count;
    size_t cand_cap;
    size_t cand_sel;
    size_t cand_scroll;
    kdown_quality_t quality;

    /* Downloads list */
    kdown_dl_t *dls;
    size_t dl_count;
    size_t dl_cap;
    size_t dl_sel;
    size_t dl_scroll;
    uint32_t next_dl_id;

    /* Transient status toast */
    char status_msg[KDOWN_MAX_TITLE];
    int64_t status_until_ms;

    /* Inline download_dir edit fallback */
    bool dir_editing;
    char dir_buf[KDOWN_MAX_PATH];
    size_t dir_cursor;

    /* Runtime config options */
    int max_concurrent;
    bool file_dialog;

    /* Pointer hover state (logical UI feedback, optional) */
    bool hover_dir;
    int hover_quality; /* -1 when none, else 0..QUAL_COUNT-1 */
    bool hover_dl_btn;
} kdown_state_t;

/* Pure UI hit-testing contract between src/ui.c and src/main.c */
typedef enum {
    HIT_NONE = 0,
    HIT_DIR_BAR,
    HIT_DL_ROW,
    HIT_CAND_ROW,
    HIT_QUALITY_PILL,
    HIT_DOWNLOAD_BTN,
    HIT_CANCEL_BTN
} kdown_hit_kind_t;

typedef struct {
    kdown_hit_kind_t kind;
    int index;
} kdown_hit_t;

/* Quality & status helpers (pure C, implemented in core) */
const char *kdown_quality_label(kdown_quality_t q);
const char *kdown_quality_key(kdown_quality_t q);
bool kdown_quality_parse(const char *s, kdown_quality_t *out);
const char *kdown_dl_status_label(kdown_dl_status_t st);

/* State management helpers (pure C, no Wayland deps) */
void kdown_state_init(kdown_state_t *st);
void kdown_state_free(kdown_state_t *st);
bool kdown_state_add_candidate(kdown_state_t *st, const kdown_candidate_t *cand);
void kdown_state_clear_candidates(kdown_state_t *st);
size_t kdown_state_selected_cand_count(const kdown_state_t *st);
kdown_dl_t *kdown_state_add_download(kdown_state_t *st, const char *url,
                                     const char *title, const char *dest_dir,
                                     kdown_quality_t quality);
void kdown_state_remove_download(kdown_state_t *st, size_t idx);
void kdown_state_set_status(kdown_state_t *st, const char *msg,
                            int64_t now_ms, int duration_ms);

#endif /* KDOWN_H */
