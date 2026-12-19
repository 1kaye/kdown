#ifndef KDOWN_YTDLP_H
#define KDOWN_YTDLP_H

#include "kdown.h"
#include <stdbool.h>
#include <stddef.h>
#include <sys/types.h>

typedef struct {
    pid_t pid;
    int pipe_fd;
    char line_buf[4096];
    size_t line_len;
    char last_err[KDOWN_MAX_TITLE];
    char extra_urls[KDOWN_MAX_EXTRA_MEDIA][KDOWN_MAX_URL];
    size_t extra_count;
    bool active;
} ytdlp_probe_t;

typedef struct {
    char *argv[48];
    int argc;
} ytdlp_argv_t;

/* Pure helpers (testable without subprocesses) */
bool ytdlp_is_valid_url(const char *url);
bool ytdlp_has_binary(const char *name);
const char *ytdlp_format_for_quality(kdown_quality_t q, bool has_ffmpeg);
int ytdlp_quality_max_height(kdown_quality_t q);
bool ytdlp_candidate_is_audio_only(const kdown_candidate_t *cand);
int ytdlp_picker_max_height(const kdown_state_t *st, bool *out_audio_only);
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
