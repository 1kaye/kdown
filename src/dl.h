#ifndef KDOWN_DL_H
#define KDOWN_DL_H

#include "kdown.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

/* ---- Privacy helpers (shared by curl downloader, yt-dlp, and UI badge) ---- */

bool dl_is_https_url(const char *url);
void dl_ensure_socks5h(const char *in, char *out, size_t cap);
bool dl_parse_proxy_host_port(const char *proxy_url,
                              char *host, size_t host_cap, uint16_t *port);
bool dl_probe_tcp_reachable(const char *host, uint16_t port, int timeout_ms);
const char *dl_privacy_active_proxy(const kdown_privacy_t *priv);
bool dl_privacy_check_proxy(const kdown_privacy_t *priv, int timeout_ms);

/* Validates URL against https_only and proxy reachability against strict_privacy.
 * On success, populates proxy_out (socks5h-normalized) and *use_proxy_out.
 * On failure (privacy block), fills err_buf and returns false. */
bool dl_privacy_validate(const kdown_privacy_t *priv, const char *url,
                         char *proxy_out, size_t proxy_cap, bool *use_proxy_out,
                         char *err_buf, size_t err_cap);

/* ---- Pure curl progress & cleanup helpers (unit/fuzz testable) ---- */

bool dl_parse_curl_line(const char *line, kdown_dl_t *dl);
bool dl_make_part_path(const char *dest_dir, const char *filename, uint32_t id,
                       char *out, size_t cap);
bool dl_finalize_part_file(const char *part_path, const char *dest_dir,
                           const char *filename,
                           char *final_name_out, size_t final_name_cap);
void dl_cleanup_part_file(kdown_dl_t *dl);

/* Safely removes a .kdown-tmp-* directory and all contents (never follows symlinks). */
bool dl_rm_rf_temp_dir(const char *dir_path);

/* Synchronously terminate process group (SIGTERM -> brief wait -> SIGKILL) and reap. */
void dl_kill_and_reap(pid_t pid);

/* ---- Non-blocking curl direct-file downloader lifecycle ---- */

bool dl_curl_start(kdown_dl_t *dl, const kdown_privacy_t *priv);
bool dl_curl_poll(kdown_dl_t *dl);
void dl_curl_cancel(kdown_dl_t *dl);

/* ---- Unified dispatcher (routes DL_KIND_FILE -> curl, DL_KIND_MEDIA -> yt-dlp) ---- */

bool dl_start_item(kdown_dl_t *dl, bool has_ffmpeg, const kdown_privacy_t *priv);
bool dl_poll_item(kdown_dl_t *dl);
void dl_cancel_item(kdown_dl_t *dl);
int  dl_pump_queue(kdown_state_t *st, bool has_ffmpeg);

#endif /* KDOWN_DL_H */
