#include "ytdlp.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

/* ---- Shared state helpers declared in kdown.h ---- */

void kdown_state_init(kdown_state_t *st) {
    if (!st) return;
    memset(st, 0, sizeof(*st));
    st->mode = MODE_DOWNLOADS;
    st->quality = QUAL_BEST;
    st->next_dl_id = 1;
    st->max_concurrent = 2;
    st->file_dialog = true;
    st->hover_quality = -1;
}

void kdown_state_free(kdown_state_t *st) {
    if (!st) return;
    for (size_t i = 0; i < st->dl_count; i++) {
        if (st->dls[i].status == DL_RUNNING) {
            ytdlp_dl_cancel(&st->dls[i]);
        } else if (st->dls[i].pipe_fd >= 0) {
            close(st->dls[i].pipe_fd);
            st->dls[i].pipe_fd = -1;
        }
    }
    free(st->cands);
    free(st->dls);
    st->cands = NULL;
    st->dls = NULL;
    st->cand_count = st->cand_cap = 0;
    st->dl_count = st->dl_cap = 0;
}

void kdown_state_clear_candidates(kdown_state_t *st) {
    if (!st) return;
    st->cand_count = 0;
    st->cand_sel = 0;
    st->cand_scroll = 0;
}

bool kdown_state_add_candidate(kdown_state_t *st, const kdown_candidate_t *cand) {
    if (!st || !cand || !cand->url[0]) return false;
    if (st->cand_count >= KDOWN_MAX_CANDIDATES) return false;

    /* Deduplicate by URL */
    for (size_t i = 0; i < st->cand_count; i++) {
        if (strcmp(st->cands[i].url, cand->url) == 0) {
            /* Prefer richer title/duration if existing was fallback */
            if (st->cands[i].source == CAND_SRC_DOM && cand->source == CAND_SRC_YTDLP) {
                bool was_sel = st->cands[i].selected;
                st->cands[i] = *cand;
                st->cands[i].selected = was_sel;
            }
            return false;
        }
    }

    if (st->cand_count == st->cand_cap) {
        size_t ncap = st->cand_cap ? st->cand_cap * 2 : 16;
        if (ncap > KDOWN_MAX_CANDIDATES) ncap = KDOWN_MAX_CANDIDATES;
        kdown_candidate_t *n = realloc(st->cands, ncap * sizeof(*n));
        if (!n) return false;
        st->cands = n;
        st->cand_cap = ncap;
    }

    st->cands[st->cand_count++] = *cand;
    return true;
}

size_t kdown_state_selected_cand_count(const kdown_state_t *st) {
    if (!st) return 0;
    size_t n = 0;
    for (size_t i = 0; i < st->cand_count; i++) {
        if (st->cands[i].selected) n++;
    }
    return n;
}

kdown_dl_t *kdown_state_add_download(kdown_state_t *st, const char *url,
                                     const char *title, const char *dest_dir,
                                     kdown_quality_t quality) {
    if (!st || !url || !*url) return NULL;
    if (st->dl_count >= KDOWN_MAX_DOWNLOADS) return NULL;

    if (st->dl_count == st->dl_cap) {
        size_t ncap = st->dl_cap ? st->dl_cap * 2 : 16;
        if (ncap > KDOWN_MAX_DOWNLOADS) ncap = KDOWN_MAX_DOWNLOADS;
        kdown_dl_t *n = realloc(st->dls, ncap * sizeof(*n));
        if (!n) return NULL;
        st->dls = n;
        st->dl_cap = ncap;
    }

    kdown_dl_t *dl = &st->dls[st->dl_count++];
    memset(dl, 0, sizeof(*dl));
    dl->id = st->next_dl_id++;
    dl->pid = 0;
    dl->pipe_fd = -1;
    snprintf(dl->url, sizeof(dl->url), "%s", url);
    if (title && *title) {
        snprintf(dl->title, sizeof(dl->title), "%s", title);
    } else {
        snprintf(dl->title, sizeof(dl->title), "%s", url);
    }
    if (dest_dir && *dest_dir) {
        snprintf(dl->dest_dir, sizeof(dl->dest_dir), "%s", dest_dir);
    } else {
        snprintf(dl->dest_dir, sizeof(dl->dest_dir), "%s", st->download_dir);
    }
    dl->quality = quality < QUAL_COUNT ? quality : QUAL_BEST;
    dl->percent = 0.0f;
    dl->status = DL_QUEUED;
    return dl;
}

void kdown_state_remove_download(kdown_state_t *st, size_t idx) {
    if (!st || idx >= st->dl_count) return;
    if (st->dls[idx].status == DL_RUNNING) {
        ytdlp_dl_cancel(&st->dls[idx]);
    } else if (st->dls[idx].pipe_fd >= 0) {
        close(st->dls[idx].pipe_fd);
        st->dls[idx].pipe_fd = -1;
    }
    if (idx + 1 < st->dl_count) {
        memmove(&st->dls[idx], &st->dls[idx + 1],
                (st->dl_count - idx - 1) * sizeof(*st->dls));
    }
    st->dl_count--;
    if (st->dl_count == 0) {
        st->dl_sel = 0;
        st->dl_scroll = 0;
    } else if (idx < st->dl_sel) {
        st->dl_sel--;
    } else if (st->dl_sel >= st->dl_count) {
        st->dl_sel = st->dl_count - 1;
    }
}

void kdown_state_set_status(kdown_state_t *st, const char *msg,
                            int64_t now_ms, int duration_ms) {
    if (!st) return;
    if (!msg || !*msg) {
        st->status_msg[0] = '\0';
        st->status_until_ms = 0;
        return;
    }
    snprintf(st->status_msg, sizeof(st->status_msg), "%s", msg);
    st->status_until_ms = now_ms + (int64_t)(duration_ms > 0 ? duration_ms : 3000);
}

/* ---- Pure yt-dlp helpers & parsers ---- */

bool ytdlp_is_valid_url(const char *url) {
    if (!url || !*url) return false;
    if (strncasecmp(url, "http://", 7) != 0 && strncasecmp(url, "https://", 8) != 0) {
        return false;
    }
    size_t len = strlen(url);
    if (len < 10 || len >= KDOWN_MAX_URL) return false;
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)url[i];
        if (c < 0x21 || c == 0x7f) return false;
    }
    return true;
}

bool ytdlp_has_binary(const char *name) {
    if (!name || !*name) return false;
    if (strchr(name, '/')) {
        return access(name, X_OK) == 0;
    }
    const char *path = getenv("PATH");
    if (!path || !*path) path = "/usr/local/bin:/usr/bin:/bin";
    const char *p = path;
    char full[KDOWN_MAX_PATH];
    while (*p) {
        const char *colon = strchr(p, ':');
        size_t dlen = colon ? (size_t)(colon - p) : strlen(p);
        if (dlen > 0 && dlen + 1 + strlen(name) < sizeof(full)) {
            memcpy(full, p, dlen);
            full[dlen] = '/';
            strcpy(full + dlen + 1, name);
            if (access(full, X_OK) == 0) return true;
        }
        if (!colon) break;
        p = colon + 1;
    }
    return false;
}

const char *ytdlp_format_for_quality(kdown_quality_t q, bool has_ffmpeg) {
    if (has_ffmpeg) {
        switch (q) {
            case QUAL_BEST:  return "bv*+ba/b";
            case QUAL_1080P: return "bv*[height<=1080]+ba/b[height<=1080]/b";
            case QUAL_720P:  return "bv*[height<=720]+ba/b[height<=720]/b";
            case QUAL_480P:  return "bv*[height<=480]+ba/b[height<=480]/b";
            case QUAL_AUDIO: return "ba/b";
            default:         return "bv*+ba/b";
        }
    }
    switch (q) {
        case QUAL_BEST:  return "b";
        case QUAL_1080P: return "b[height<=1080]/b";
        case QUAL_720P:  return "b[height<=720]/b";
        case QUAL_480P:  return "b[height<=480]/b";
        case QUAL_AUDIO: return "ba/b";
        default:         return "b";
    }
}

static bool is_na_field(const char *s) {
    if (!s || !*s) return true;
    return strcmp(s, "NA") == 0 || strcmp(s, "N/A") == 0 ||
           strcmp(s, "n/a") == 0 || strcmp(s, "None") == 0 ||
           strcmp(s, "null") == 0;
}

static void trim_copy(const char *src, char *dst, size_t cap) {
    if (!dst || cap == 0) return;
    if (!src) { dst[0] = '\0'; return; }
    while (*src && isspace((unsigned char)*src)) src++;
    size_t len = strlen(src);
    while (len > 0 && isspace((unsigned char)src[len - 1])) len--;
    if (len >= cap) len = cap - 1;
    memcpy(dst, src, len);
    dst[len] = '\0';
}

/* Split tab-separated fields in-place up to max_fields */
static size_t split_tabs(char *s, char **fields, size_t max_fields) {
    size_t n = 0;
    char *p = s;
    while (n < max_fields) {
        fields[n++] = p;
        char *tab = strchr(p, '\t');
        if (!tab) break;
        *tab = '\0';
        p = tab + 1;
    }
    return n;
}

bool ytdlp_parse_probe_line(const char *line, const char *fallback_url,
                            kdown_candidate_t *out) {
    if (!line || !out) return false;
    const char *prefix = "KDOWN_ITEM\t";
    size_t plen = strlen(prefix);
    if (strncmp(line, prefix, plen) != 0) return false;

    char buf[4096];
    snprintf(buf, sizeof(buf), "%s", line + plen);
    size_t blen = strlen(buf);
    while (blen > 0 && (buf[blen - 1] == '\n' || buf[blen - 1] == '\r')) {
        buf[--blen] = '\0';
    }

    /* Fields: title \t webpage_url \t url \t duration_string \t resolution \t id */
    char *f[6] = {0};
    size_t nf = split_tabs(buf, f, 6);
    if (nf < 2) return false;

    memset(out, 0, sizeof(*out));
    out->source = CAND_SRC_YTDLP;

    const char *raw_title = f[0];
    const char *raw_wurl  = (nf > 1) ? f[1] : "";
    const char *raw_url   = (nf > 2) ? f[2] : "";
    const char *raw_dur   = (nf > 3) ? f[3] : "";
    const char *raw_res   = (nf > 4) ? f[4] : "";
    const char *raw_id    = (nf > 5) ? f[5] : "";

    /* Choose best usable URL */
    const char *chosen_url = NULL;
    if (!is_na_field(raw_wurl) && ytdlp_is_valid_url(raw_wurl)) {
        chosen_url = raw_wurl;
    } else if (!is_na_field(raw_url) && ytdlp_is_valid_url(raw_url)) {
        chosen_url = raw_url;
    } else if (fallback_url && ytdlp_is_valid_url(fallback_url)) {
        chosen_url = fallback_url;
    }
    if (!chosen_url) return false;

    snprintf(out->url, sizeof(out->url), "%s", chosen_url);

    if (!is_na_field(raw_title)) {
        trim_copy(raw_title, out->title, sizeof(out->title));
    }
    if (!out->title[0] && !is_na_field(raw_id)) {
        trim_copy(raw_id, out->title, sizeof(out->title));
    }
    if (!out->title[0]) {
        snprintf(out->title, sizeof(out->title), "%s", chosen_url);
    }

    if (!is_na_field(raw_dur)) {
        trim_copy(raw_dur, out->duration, sizeof(out->duration));
    }
    if (!is_na_field(raw_res)) {
        trim_copy(raw_res, out->format_summary, sizeof(out->format_summary));
    }
    return true;
}

static bool parse_percent_str(const char *s, float *out_pct) {
    if (!s || !out_pct) return false;
    while (*s && isspace((unsigned char)*s)) s++;
    if (!*s) return false;
    char *end = NULL;
    errno = 0;
    double v = strtod(s, &end);
    if (end == s || errno != 0 || !isfinite(v)) return false;
    if (v < 0.0) v = 0.0;
    if (v > 100.0) v = 100.0;
    *out_pct = (float)v;
    return true;
}

bool ytdlp_parse_progress_line(const char *line, kdown_dl_t *dl) {
    if (!line || !dl) return false;

    /* 1. Our structured progress template:
     * KDOWN_PROG\t<pct>\t<speed>\t<eta>\t<total>\t<total_est>\t<title> */
    const char *prefix = "KDOWN_PROG\t";
    size_t plen = strlen(prefix);
    if (strncmp(line, prefix, plen) == 0) {
        char buf[1024];
        snprintf(buf, sizeof(buf), "%s", line + plen);
        size_t blen = strlen(buf);
        while (blen > 0 && (buf[blen - 1] == '\n' || buf[blen - 1] == '\r')) {
            buf[--blen] = '\0';
        }
        char *f[6] = {0};
        size_t nf = split_tabs(buf, f, 6);
        bool changed = false;

        if (nf > 0) {
            float pct = dl->percent;
            if (parse_percent_str(f[0], &pct)) {
                dl->percent = pct;
                changed = true;
            }
        }
        if (nf > 1) {
            char tmp[KDOWN_MAX_STR];
            trim_copy(f[1], tmp, sizeof(tmp));
            if (!is_na_field(tmp) && strcmp(tmp, "Unknown B/s") != 0) {
                snprintf(dl->speed_str, sizeof(dl->speed_str), "%s", tmp);
                changed = true;
            }
        }
        if (nf > 2) {
            char tmp[KDOWN_MAX_STR];
            trim_copy(f[2], tmp, sizeof(tmp));
            if (!is_na_field(tmp) && strcmp(tmp, "Unknown") != 0) {
                snprintf(dl->eta_str, sizeof(dl->eta_str), "%s", tmp);
                changed = true;
            }
        }
        if (nf > 3) {
            char tmp[KDOWN_MAX_STR];
            trim_copy(f[3], tmp, sizeof(tmp));
            if (is_na_field(tmp) && nf > 4) {
                trim_copy(f[4], tmp, sizeof(tmp));
            }
            if (!is_na_field(tmp) && tmp[0]) {
                snprintf(dl->size_str, sizeof(dl->size_str), "%s", tmp);
                changed = true;
            }
        }
        if (nf > 5) {
            char tmp[KDOWN_MAX_TITLE];
            trim_copy(f[5], tmp, sizeof(tmp));
            if (!is_na_field(tmp) && tmp[0] &&
                (strcmp(dl->title, dl->url) == 0 || !dl->title[0])) {
                snprintf(dl->title, sizeof(dl->title), "%s", tmp);
                changed = true;
            }
        }
        return changed;
    }

    /* 2. Fallback standard yt-dlp line:
     * [download]  42.3% of   12.34MiB at    2.10MiB/s ETA 00:04 */
    if (strncmp(line, "[download]", 10) == 0) {
        const char *p = line + 10;
        while (*p && isspace((unsigned char)*p)) p++;

        if (strncmp(p, "Destination:", 12) == 0) {
            char full[KDOWN_MAX_PATH];
            trim_copy(p + 12, full, sizeof(full));
            const char *base = strrchr(full, '/');
            trim_copy(base ? base + 1 : full, dl->filename, sizeof(dl->filename));
            return true;
        }
        if (strstr(p, "has already been downloaded")) {
            dl->percent = 100.0f;
            return true;
        }

        const char *pct_pos = strchr(p, '%');
        if (pct_pos && pct_pos > p) {
            float pct = 0.0f;
            if (parse_percent_str(p, &pct)) {
                dl->percent = pct;
                const char *of_pos = strstr(pct_pos, " of ");
                if (of_pos) {
                    of_pos += 4;
                    while (*of_pos == ' ' || *of_pos == '~') of_pos++;
                    size_t i = 0;
                    while (of_pos[i] && !isspace((unsigned char)of_pos[i]) &&
                           i + 1 < sizeof(dl->size_str)) {
                        dl->size_str[i] = of_pos[i];
                        i++;
                    }
                    dl->size_str[i] = '\0';
                }
                const char *at_pos = strstr(pct_pos, " at ");
                if (at_pos) {
                    at_pos += 4;
                    while (*at_pos == ' ') at_pos++;
                    size_t i = 0;
                    while (at_pos[i] && !isspace((unsigned char)at_pos[i]) &&
                           i + 1 < sizeof(dl->speed_str)) {
                        dl->speed_str[i] = at_pos[i];
                        i++;
                    }
                    dl->speed_str[i] = '\0';
                }
                const char *eta_pos = strstr(pct_pos, " ETA ");
                if (eta_pos) {
                    eta_pos += 5;
                    while (*eta_pos == ' ') eta_pos++;
                    size_t i = 0;
                    while (eta_pos[i] && !isspace((unsigned char)eta_pos[i]) &&
                           i + 1 < sizeof(dl->eta_str)) {
                        dl->eta_str[i] = eta_pos[i];
                        i++;
                    }
                    dl->eta_str[i] = '\0';
                }
                return true;
            }
        }
    }

    /* 3. Capture merged filename */
    const char *merge_m = "[Merger] Merging formats into \"";
    if (strncmp(line, merge_m, strlen(merge_m)) == 0) {
        const char *start = line + strlen(merge_m);
        const char *end = strrchr(start, '"');
        if (end && end > start) {
            char full[KDOWN_MAX_PATH];
            size_t n = (size_t)(end - start);
            if (n >= sizeof(full)) n = sizeof(full) - 1;
            memcpy(full, start, n);
            full[n] = '\0';
            const char *base = strrchr(full, '/');
            trim_copy(base ? base + 1 : full, dl->filename, sizeof(dl->filename));
            return true;
        }
    }

    /* 4. Capture yt-dlp ERROR: line */
    if (strncmp(line, "ERROR:", 6) == 0) {
        trim_copy(line + 6, dl->err_msg, sizeof(dl->err_msg));
        return true;
    }

    return false;
}

/* ---- Subprocess helpers ---- */

static pid_t spawn_with_pipe(char *const argv[], int *out_read_fd) {
    int pfd[2];
    if (pipe2(pfd, O_NONBLOCK | O_CLOEXEC) != 0) {
        return -1;
    }

    pid_t pid = fork();
    if (pid < 0) {
        close(pfd[0]);
        close(pfd[1]);
        return -1;
    }

    if (pid == 0) {
        /* Child: single-threaded parent -> async-signal-safe */
        setsid();
        signal(SIGCHLD, SIG_DFL);
        signal(SIGPIPE, SIG_DFL);

        int devnull = open("/dev/null", O_RDONLY);
        if (devnull >= 0) {
            dup2(devnull, STDIN_FILENO);
            if (devnull > STDERR_FILENO) close(devnull);
        }

        /* Make write end blocking in child so stdio writes never EAGAIN */
        int fl = fcntl(pfd[1], F_GETFL, 0);
        if (fl >= 0) fcntl(pfd[1], F_SETFL, fl & ~O_NONBLOCK);

        dup2(pfd[1], STDOUT_FILENO);
        dup2(pfd[1], STDERR_FILENO);
        close(pfd[0]);
        if (pfd[1] > STDERR_FILENO) close(pfd[1]);

        execvp(argv[0], argv);
        const char *msg = "ERROR: failed to execute yt-dlp (is yt-dlp installed in PATH?)\n";
        ssize_t unused = write(STDERR_FILENO, msg, strlen(msg));
        (void)unused;
        _exit(127);
    }

    close(pfd[1]);
    *out_read_fd = pfd[0];
    return pid;
}

/* ---- Cancelled child PID reaper ---- */

#define MAX_CANCELLED_PIDS 64
static pid_t g_cancelled_pids[MAX_CANCELLED_PIDS];
static size_t g_cancelled_count = 0;

static pid_t waitpid_eintr(pid_t pid, int *wstatus, int options) {
    pid_t r;
    do {
        r = waitpid(pid, wstatus, options);
    } while (r < 0 && errno == EINTR);
    return r;
}

void ytdlp_track_cancelled(pid_t pid) {
    if (pid <= 0) return;
    int wst = 0;
    pid_t r = waitpid_eintr(pid, &wst, WNOHANG);
    if (r == pid || (r < 0 && errno == ECHILD)) return;
    if (g_cancelled_count < MAX_CANCELLED_PIDS) {
        g_cancelled_pids[g_cancelled_count++] = pid;
    } else {
        /* Fallback: reap synchronously if table is somehow full */
        waitpid_eintr(pid, &wst, 0);
    }
}

void ytdlp_reap_cancelled(bool drain) {
    size_t i = 0;
    while (i < g_cancelled_count) {
        int wst = 0;
        pid_t r = waitpid_eintr(g_cancelled_pids[i], &wst, drain ? 0 : WNOHANG);
        if (r == g_cancelled_pids[i] || (r < 0 && errno == ECHILD)) {
            g_cancelled_pids[i] = g_cancelled_pids[--g_cancelled_count];
        } else {
            i++;
        }
    }
}

/* ---- Non-blocking Probe ---- */

void ytdlp_probe_init(ytdlp_probe_t *p) {
    if (!p) return;
    memset(p, 0, sizeof(*p));
    p->pipe_fd = -1;
}

void ytdlp_probe_cancel(ytdlp_probe_t *p) {
    if (!p) return;
    if (p->pid > 0) {
        kill(-p->pid, SIGTERM);
        ytdlp_track_cancelled(p->pid);
        p->pid = 0;
    }
    if (p->pipe_fd >= 0) {
        close(p->pipe_fd);
        p->pipe_fd = -1;
    }
    p->active = false;
    p->line_len = 0;
    p->extra_count = 0;
}

static void title_from_url(const char *url, char *out, size_t cap) {
    const char *base = strrchr(url, '/');
    if (base && base[1]) {
        const char *q = strchr(base + 1, '?');
        size_t n = q ? (size_t)(q - (base + 1)) : strlen(base + 1);
        if (n > 0) {
            if (n >= cap) n = cap - 1;
            memcpy(out, base + 1, n);
            out[n] = '\0';
            return;
        }
    }
    snprintf(out, cap, "%s", url);
}

bool ytdlp_probe_start(ytdlp_probe_t *p, kdown_state_t *st,
                       const char *url, const char *page_title,
                       const char *const *extra_media, size_t extra_count) {
    if (!p || !st || !ytdlp_is_valid_url(url)) return false;

    ytdlp_probe_cancel(p);
    kdown_state_clear_candidates(st);
    st->probe_err[0] = '\0';
    snprintf(st->probe_url, sizeof(st->probe_url), "%s", url);
    if (page_title && *page_title) {
        snprintf(st->probe_title, sizeof(st->probe_title), "%s", page_title);
    } else {
        st->probe_title[0] = '\0';
    }

    p->extra_count = 0;
    p->last_err[0] = '\0';
    for (size_t i = 0; i < extra_count && p->extra_count < KDOWN_MAX_EXTRA_MEDIA; i++) {
        if (extra_media && extra_media[i] && ytdlp_is_valid_url(extra_media[i])) {
            snprintf(p->extra_urls[p->extra_count], KDOWN_MAX_URL, "%s", extra_media[i]);
            p->extra_count++;
        }
    }

    char *argv[] = {
        "yt-dlp",
        "--flat-playlist",
        "--no-warnings",
        "--no-colors",
        "--socket-timeout", "15",
        "--print", "KDOWN_ITEM\t%(title)s\t%(webpage_url)s\t%(url)s\t%(duration_string)s\t%(resolution)s\t%(id)s",
        "--",
        (char *)url,
        NULL
    };

    int fd = -1;
    pid_t pid = spawn_with_pipe(argv, &fd);
    if (pid < 0) {
        snprintf(st->probe_err, sizeof(st->probe_err), "Failed to spawn yt-dlp");
        return false;
    }

    p->pid = pid;
    p->pipe_fd = fd;
    p->line_len = 0;
    p->active = true;
    st->mode = MODE_PROBING;
    return true;
}

static void process_probe_line(ytdlp_probe_t *p, kdown_state_t *st, const char *line) {
    kdown_candidate_t cand;
    if (ytdlp_parse_probe_line(line, st->probe_url, &cand)) {
        kdown_state_add_candidate(st, &cand);
    } else if (strncmp(line, "ERROR:", 6) == 0) {
        trim_copy(line + 6, p->last_err, sizeof(p->last_err));
    }
}

bool ytdlp_probe_poll(ytdlp_probe_t *p, kdown_state_t *st, bool *finished) {
    if (finished) *finished = false;
    if (!p || !st || !p->active || p->pipe_fd < 0) return false;

    bool changed = false;
    bool eof = false;
    char rbuf[2048];

    for (;;) {
        ssize_t n = read(p->pipe_fd, rbuf, sizeof(rbuf));
        if (n > 0) {
            for (ssize_t i = 0; i < n; i++) {
                char c = rbuf[i];
                if (c == '\n' || c == '\r') {
                    if (p->line_len > 0) {
                        p->line_buf[p->line_len] = '\0';
                        process_probe_line(p, st, p->line_buf);
                        p->line_len = 0;
                        changed = true;
                    }
                } else if (p->line_len + 1 < sizeof(p->line_buf)) {
                    p->line_buf[p->line_len++] = c;
                }
            }
        } else if (n == 0) {
            eof = true;
            break;
        } else {
            if (errno == EINTR) continue;
            if (errno == EAGAIN || errno == EWOULDBLOCK) break;
            eof = true;
            break;
        }
    }

    if (eof) {
        if (p->line_len > 0) {
            p->line_buf[p->line_len] = '\0';
            process_probe_line(p, st, p->line_buf);
            p->line_len = 0;
        }

        close(p->pipe_fd);
        p->pipe_fd = -1;
        int wstatus = 0;
        if (p->pid > 0) {
            pid_t r = waitpid_eintr(p->pid, &wstatus, WNOHANG);
            if (r == 0) {
                /* Pipe reached EOF so child is exiting; reap cleanly to avoid zombies */
                waitpid_eintr(p->pid, &wstatus, 0);
            }
            p->pid = 0;
        }
        p->active = false;

        /* Merge extra DOM media URLs sent by Firefox extension */
        for (size_t i = 0; i < p->extra_count; i++) {
            kdown_candidate_t dom;
            memset(&dom, 0, sizeof(dom));
            snprintf(dom.url, sizeof(dom.url), "%s", p->extra_urls[i]);
            title_from_url(p->extra_urls[i], dom.title, sizeof(dom.title));
            snprintf(dom.format_summary, sizeof(dom.format_summary), "page media");
            dom.source = CAND_SRC_DOM;
            kdown_state_add_candidate(st, &dom);
        }

        if (st->cand_count > 0) {
            /* Pre-select first candidate for instant Enter download */
            st->cands[0].selected = true;
            st->cand_sel = 0;
            st->cand_scroll = 0;
            st->probe_err[0] = '\0';
            st->mode = MODE_PICKER;
        } else {
            if (p->last_err[0]) {
                snprintf(st->probe_err, sizeof(st->probe_err), "%s", p->last_err);
            } else {
                snprintf(st->probe_err, sizeof(st->probe_err), "No videos found at URL");
            }
            /* Also offer direct page URL as fallback candidate if user wants to try anyway */
            if (st->probe_url[0]) {
                kdown_candidate_t page;
                memset(&page, 0, sizeof(page));
                snprintf(page.url, sizeof(page.url), "%s", st->probe_url);
                if (st->probe_title[0]) {
                    snprintf(page.title, sizeof(page.title), "%s", st->probe_title);
                } else {
                    title_from_url(st->probe_url, page.title, sizeof(page.title));
                }
                snprintf(page.format_summary, sizeof(page.format_summary), "direct URL");
                page.source = CAND_SRC_PAGE;
                page.selected = true;
                kdown_state_add_candidate(st, &page);
                st->cand_sel = 0;
                st->cand_scroll = 0;
                st->mode = MODE_PICKER;
            } else {
                st->mode = MODE_DOWNLOADS;
            }
        }

        if (finished) *finished = true;
        changed = true;
    }

    return changed;
}

/* ---- Non-blocking Downloads ---- */

bool ytdlp_dl_start(kdown_dl_t *dl, bool has_ffmpeg) {
    if (!dl || !ytdlp_is_valid_url(dl->url)) {
        if (dl) {
            dl->status = DL_ERROR;
            snprintf(dl->err_msg, sizeof(dl->err_msg), "Invalid URL");
        }
        return false;
    }

    const char *fmt = ytdlp_format_for_quality(dl->quality, has_ffmpeg);
    const char *dir = dl->dest_dir[0] ? dl->dest_dir : ".";

    /* Ensure destination directory exists */
    struct stat st_dir;
    if (stat(dir, &st_dir) != 0) {
        mkdir(dir, 0755);
    }

    char *argv[] = {
        "yt-dlp",
        "--newline",
        "--progress",
        "--no-colors",
        "--no-playlist",
        "--progress-template",
        "download:KDOWN_PROG\t%(progress._percent_str)s\t%(progress._speed_str)s\t%(progress._eta_str)s\t%(progress._total_bytes_str)s\t%(progress._total_bytes_estimate_str)s\t%(info.title)s",
        "-P", (char *)dir,
        "-f", (char *)fmt,
        "--",
        dl->url,
        NULL
    };

    int fd = -1;
    pid_t pid = spawn_with_pipe(argv, &fd);
    if (pid < 0) {
        dl->status = DL_ERROR;
        snprintf(dl->err_msg, sizeof(dl->err_msg), "Failed to spawn yt-dlp");
        return false;
    }

    dl->pid = pid;
    dl->pipe_fd = fd;
    dl->line_len = 0;
    dl->percent = 0.0f;
    dl->speed_str[0] = '\0';
    dl->eta_str[0] = '\0';
    dl->err_msg[0] = '\0';
    dl->status = DL_RUNNING;
    return true;
}

bool ytdlp_dl_poll(kdown_dl_t *dl) {
    if (!dl || dl->status != DL_RUNNING || dl->pipe_fd < 0) return false;

    bool changed = false;
    bool eof = false;
    char rbuf[2048];

    for (;;) {
        ssize_t n = read(dl->pipe_fd, rbuf, sizeof(rbuf));
        if (n > 0) {
            for (ssize_t i = 0; i < n; i++) {
                char c = rbuf[i];
                if (c == '\n' || c == '\r') {
                    if (dl->line_len > 0) {
                        dl->line_buf[dl->line_len] = '\0';
                        if (ytdlp_parse_progress_line(dl->line_buf, dl)) {
                            changed = true;
                        }
                        dl->line_len = 0;
                    }
                } else if (dl->line_len + 1 < sizeof(dl->line_buf)) {
                    dl->line_buf[dl->line_len++] = c;
                }
            }
        } else if (n == 0) {
            eof = true;
            break;
        } else {
            if (errno == EINTR) continue;
            if (errno == EAGAIN || errno == EWOULDBLOCK) break;
            eof = true;
            break;
        }
    }

    if (eof) {
        if (dl->line_len > 0) {
            dl->line_buf[dl->line_len] = '\0';
            ytdlp_parse_progress_line(dl->line_buf, dl);
            dl->line_len = 0;
        }
        close(dl->pipe_fd);
        dl->pipe_fd = -1;

        int wstatus = 0;
        pid_t r = 0;
        if (dl->pid > 0) {
            /* Child closed stdout/stderr right before exiting; reap retrying EINTR */
            r = waitpid_eintr(dl->pid, &wstatus, WNOHANG);
            if (r == 0) {
                r = waitpid_eintr(dl->pid, &wstatus, 0);
            }
            dl->pid = 0;
        }

        if (r > 0 && WIFEXITED(wstatus) && WEXITSTATUS(wstatus) == 0) {
            dl->status = DL_DONE;
            dl->percent = 100.0f;
            dl->speed_str[0] = '\0';
            dl->eta_str[0] = '\0';
        } else {
            dl->status = DL_ERROR;
            if (!dl->err_msg[0]) {
                if (r > 0 && WIFEXITED(wstatus)) {
                    snprintf(dl->err_msg, sizeof(dl->err_msg),
                             "yt-dlp exited with code %d", WEXITSTATUS(wstatus));
                } else {
                    snprintf(dl->err_msg, sizeof(dl->err_msg), "Download failed");
                }
            }
        }
        changed = true;
    }

    return changed;
}

void ytdlp_dl_cancel(kdown_dl_t *dl) {
    if (!dl) return;
    if (dl->pid > 0) {
        kill(-dl->pid, SIGTERM);
        ytdlp_track_cancelled(dl->pid);
        dl->pid = 0;
    }
    if (dl->pipe_fd >= 0) {
        close(dl->pipe_fd);
        dl->pipe_fd = -1;
    }
    dl->status = DL_CANCELLED;
    dl->speed_str[0] = '\0';
    dl->eta_str[0] = '\0';
}

int ytdlp_pump_queue(kdown_state_t *st, bool has_ffmpeg) {
    if (!st) return 0;
    int max_c = st->max_concurrent > 0 ? st->max_concurrent : 2;
    int running = 0;
    for (size_t i = 0; i < st->dl_count; i++) {
        if (st->dls[i].status == DL_RUNNING) running++;
    }
    int started = 0;
    for (size_t i = 0; i < st->dl_count && running < max_c; i++) {
        if (st->dls[i].status == DL_QUEUED) {
            if (ytdlp_dl_start(&st->dls[i], has_ffmpeg)) {
                running++;
                started++;
            }
        }
    }
    return started;
}
