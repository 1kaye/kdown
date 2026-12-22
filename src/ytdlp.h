#ifndef KDOWN_YTDLP_H
#define KDOWN_YTDLP_H

#include "kdown.h"
#include <stdbool.h>
#include <stddef.h>
#include <sys/types.h>

typedef struct {
    bool active;
    bool is_auto;
    int  brace_depth;
    int  bracket_depth;
    bool in_string;
    bool escape;
    bool expect_key;
    bool in_key;
    bool awaiting_val;
    bool in_val_arr;
    bool val_arr_has_elem;
    char key_buf[KDOWN_MAX_SUB_LANG_LEN];
    size_t key_len;
    bool key_overflow;
    bool pending_valid;
    char pending_key[KDOWN_MAX_SUB_LANG_LEN];
} ytdlp_sub_scan_t;

typedef struct {
    pid_t pid;
    int pipe_fd;
    char line_buf[4096];
    size_t line_len;
    bool line_overflow;
    bool last_cand_valid;
    bool last_cand_is_flat;
    size_t last_cand_idx;
    ytdlp_sub_scan_t sub_scan;
    char last_err[KDOWN_MAX_TITLE];
    char extra_urls[KDOWN_MAX_EXTRA_MEDIA][KDOWN_MAX_URL];
    size_t extra_count;
    bool cand_is_gif[KDOWN_MAX_CANDIDATES];
    bool active;
} ytdlp_probe_t;

typedef struct {
    char *argv[56];
    int argc;
    char sub_lang_arg[KDOWN_MAX_SUB_LANG_LEN + 32];
} ytdlp_argv_t;

/* Pure helpers (testable without subprocesses) */
bool ytdlp_is_valid_url(const char *url);
bool ytdlp_has_binary(const char *name);
const char *ytdlp_format_for_quality(kdown_quality_t q, bool has_ffmpeg);
int ytdlp_quality_max_height(kdown_quality_t q);
bool ytdlp_candidate_is_audio_only(const kdown_candidate_t *cand);
bool ytdlp_candidate_is_gif(const kdown_candidate_t *cand);
bool ytdlp_candidate_has_subs(const kdown_candidate_t *cand);
bool ytdlp_candidate_add_sub_lang(kdown_candidate_t *cand, const char *lang, bool is_auto);
bool ytdlp_parse_subs_line(const char *line, kdown_candidate_t *cand);
int ytdlp_picker_max_height(const kdown_state_t *st, bool *out_audio_only);
void ytdlp_compute_picker_info(const kdown_state_t *st, kdown_quality_t q,
                               kdown_video_fmt_t vfmt, bool has_ffmpeg,
                               kdown_picker_info_t *out);
void ytdlp_resolve_effective_opts(kdown_quality_t q,
                                  const kdown_dl_opts_t *opts,
                                  const kdown_picker_info_t *info,
                                  bool has_ffmpeg,
                                  kdown_effective_opts_t *out);
void ytdlp_cycle_sub_lang(const kdown_picker_info_t *info,
                          char *sub_lang, size_t cap);
void ytdlp_candidate_resolve_sub_lang(const kdown_candidate_t *cand,
                                      const char *requested,
                                      char *out, size_t cap);
bool ytdlp_quality_available(kdown_quality_t q, int max_height, bool audio_only);
kdown_quality_t ytdlp_clamp_quality(kdown_quality_t q, int max_height, bool audio_only);
void ytdlp_candidate_rename_suffix_ex(const kdown_candidate_t *cand,
                                      kdown_quality_t q,
                                      const kdown_dl_opts_t *opts,
                                      char *out_ext, size_t out_cap);
void ytdlp_candidate_rename_suffix(const kdown_candidate_t *cand,
                                   kdown_quality_t q,
                                   char *out_ext, size_t out_cap);
void ytdlp_format_candidate_detail(const kdown_candidate_t *cand,
                                   char *out, size_t cap);
bool ytdlp_parse_probe_line(const char *line, const char *fallback_url,
                            kdown_candidate_t *out);
bool ytdlp_parse_progress_line(const char *line, kdown_dl_t *dl);
bool ytdlp_build_dl_argv(const kdown_dl_t *dl, bool has_ffmpeg,
                         bool use_proxy, const char *proxy_url,
                         const char *home_arg, const char *temp_arg,
                         const char *out_tmpl,
                         ytdlp_argv_t *out,
                         char *err_buf, size_t err_cap);

/* Non-blocking probe lifecycle */
void ytdlp_probe_init(ytdlp_probe_t *p);
bool ytdlp_probe_start(ytdlp_probe_t *p, kdown_state_t *st,
                       const char *url, const char *page_title,
                       const char *const *extra_media, size_t extra_count,
                       const kdown_privacy_t *priv);
/* Returns true if UI state changed; sets *finished=true when probe completed. */
bool ytdlp_probe_poll(ytdlp_probe_t *p, kdown_state_t *st, bool *finished);
void ytdlp_probe_cancel(ytdlp_probe_t *p);

/* Non-blocking download lifecycle */
bool ytdlp_dl_start(kdown_dl_t *dl, bool has_ffmpeg, const kdown_privacy_t *priv);
/* Returns true if UI state changed. */
bool ytdlp_dl_poll(kdown_dl_t *dl);
void ytdlp_dl_cancel(kdown_dl_t *dl);

/* Start queued downloads up to st->max_concurrent; returns count started. */
int ytdlp_pump_queue(kdown_state_t *st, bool has_ffmpeg);

/* Reap cancelled subprocess PIDs cleanly without stealing active download exit codes */
void ytdlp_track_cancelled(pid_t pid);
void ytdlp_reap_cancelled(bool drain);

#endif /* KDOWN_YTDLP_H */
