#include "dl.h"
#include "config.h"
#include "rules.h"
#include "ytdlp.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

/* ---- Privacy helpers ---- */

bool dl_is_https_url(const char *url) {
    if (!ytdlp_is_valid_url(url)) return false;
    return strncasecmp(url, "https://", 8) == 0;
}

void dl_ensure_socks5h(const char *in, char *out, size_t cap) {
    if (!out || cap == 0) return;
    if (!in || !*in) {
        out[0] = '\0';
        return;
    }
    if (strncasecmp(in, "socks5://", 9) == 0) {
        snprintf(out, cap, "socks5h://%s", in + 9);
    } else if (strncasecmp(in, "socks4://", 9) == 0) {
        snprintf(out, cap, "socks4a://%s", in + 9);
    } else {
        snprintf(out, cap, "%s", in);
    }
}

bool dl_parse_proxy_host_port(const char *proxy_url,
                              char *host, size_t host_cap, uint16_t *port) {
    if (!proxy_url || !*proxy_url || !host || host_cap < 2 || !port) return false;

    const char *p = strstr(proxy_url, "://");
    if (p) p += 3;
    else p = proxy_url;

    /* Find authority end (before '/' or '?' or '#') */
    const char *auth_end = p;
    while (*auth_end && *auth_end != '/' && *auth_end != '?' && *auth_end != '#') {
        auth_end++;
    }
    if (auth_end <= p) return false;

    /* Skip optional user:pass@ */
    const char *at = memchr(p, '@', (size_t)(auth_end - p));
    if (at) p = at + 1;
    if (p >= auth_end) return false;

    const char *hstart = p;
    const char *hend = NULL;
    const char *pstart = NULL;

    if (*p == '[') {
        /* IPv6 literal: [::1]:9050 */
        hstart = p + 1;
        const char *rb = memchr(hstart, ']', (size_t)(auth_end - hstart));
        if (!rb || rb == hstart) return false;
        hend = rb;
        if (rb + 1 >= auth_end || rb[1] != ':') return false;
        pstart = rb + 2;
    } else {
        const char *colon = memchr(p, ':', (size_t)(auth_end - p));
        if (!colon || colon == p) return false;
        hend = colon;
        pstart = colon + 1;
    }

    size_t hlen = (size_t)(hend - hstart);
    if (hlen == 0 || hlen >= host_cap) return false;

    /* Parse port strictly */
    if (pstart >= auth_end) return false;
    unsigned long pv = 0;
    for (const char *q = pstart; q < auth_end; q++) {
        if (!isdigit((unsigned char)*q)) return false;
        pv = pv * 10u + (unsigned long)(*q - '0');
        if (pv > 65535u) return false;
    }
    if (pv == 0 || pv > 65535u) return false;

    memcpy(host, hstart, hlen);
    host[hlen] = '\0';
    *port = (uint16_t)pv;
    return true;
}

bool dl_probe_tcp_reachable(const char *host, uint16_t port, int timeout_ms) {
    if (!host || !*host || port == 0) return false;
    if (timeout_ms <= 0) timeout_ms = 150;

    char port_str[16];
    snprintf(port_str, sizeof(port_str), "%u", (unsigned)port);

    struct addrinfo hints;
    memset(&hints, 0, sizeof(hints));
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_family = AF_UNSPEC;
    hints.ai_flags = AI_NUMERICHOST | AI_NUMERICSERV;

    struct addrinfo *res = NULL;
    int rc = getaddrinfo(host, port_str, &hints, &res);
    if (rc != 0) {
        /* Allow hostname resolution (e.g. "localhost") */
        hints.ai_flags = AI_NUMERICSERV;
        rc = getaddrinfo(host, port_str, &hints, &res);
        if (rc != 0 || !res) return false;
    }

    bool ok = false;
    for (struct addrinfo *ai = res; ai; ai = ai->ai_next) {
        int fd = socket(ai->ai_family, ai->ai_socktype | SOCK_NONBLOCK | SOCK_CLOEXEC,
                        ai->ai_protocol);
        if (fd < 0) continue;

        int cr = connect(fd, ai->ai_addr, ai->ai_addrlen);
        if (cr == 0) {
            ok = true;
            close(fd);
            break;
        }
        if (errno == EINPROGRESS) {
            struct pollfd pfd = { .fd = fd, .events = POLLOUT, .revents = 0 };
            int pr;
            do {
                pr = poll(&pfd, 1, timeout_ms);
            } while (pr < 0 && errno == EINTR);
            if (pr > 0 && (pfd.revents & POLLOUT)) {
                int so_err = 0;
                socklen_t slen = sizeof(so_err);
                if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &so_err, &slen) == 0 && so_err == 0) {
                    ok = true;
                    close(fd);
                    break;
                }
            }
        }
        close(fd);
    }

    freeaddrinfo(res);
    return ok;
}

const char *dl_privacy_active_proxy(const kdown_privacy_t *priv) {
    if (!priv) return NULL;
    if (priv->mode == PRIV_TOR) {
        return priv->tor_proxy[0] ? priv->tor_proxy : "socks5h://127.0.0.1:9050";
    }
    if (priv->mode == PRIV_PROXY) {
        return priv->proxy_url[0] ? priv->proxy_url : NULL;
    }
    return NULL;
}

bool dl_privacy_check_proxy(const kdown_privacy_t *priv, int timeout_ms) {
    if (!priv) return false;
    if (priv->mode == PRIV_DOH) {
        return priv->doh_url[0] ? dl_is_https_url(priv->doh_url) : true;
    }
    const char *proxy = dl_privacy_active_proxy(priv);
    if (!proxy || !*proxy) return false;

    char host[256];
    uint16_t port = 0;
    if (!dl_parse_proxy_host_port(proxy, host, sizeof(host), &port)) {
        return false;
    }
    return dl_probe_tcp_reachable(host, port, timeout_ms > 0 ? timeout_ms : 150);
}

bool dl_privacy_validate(const kdown_privacy_t *priv, const char *url,
                         char *proxy_out, size_t proxy_cap, bool *use_proxy_out,
                         char *err_buf, size_t err_cap) {
    if (proxy_out && proxy_cap > 0) proxy_out[0] = '\0';
    if (use_proxy_out) *use_proxy_out = false;
    if (err_buf && err_cap > 0) err_buf[0] = '\0';

    if (!ytdlp_is_valid_url(url)) {
        if (err_buf && err_cap > 0) snprintf(err_buf, err_cap, "Invalid URL");
        return false;
    }

    if (!priv) return true;

    if (priv->https_only && !dl_is_https_url(url)) {
        if (err_buf && err_cap > 0) {
            snprintf(err_buf, err_cap, "Privacy block: HTTPS-only rejects http://");
        }
        return false;
    }

    if (priv->mode == PRIV_TOR || priv->mode == PRIV_PROXY) {
        const char *raw = dl_privacy_active_proxy(priv);
        if (!raw || !*raw) {
            if (priv->strict_privacy) {
                if (err_buf && err_cap > 0) {
                    snprintf(err_buf, err_cap, "Privacy block: proxy URL not configured");
                }
                return false;
            }
            return true;
        }

        char host[256];
        uint16_t port = 0;
        if (!dl_parse_proxy_host_port(raw, host, sizeof(host), &port)) {
            if (priv->strict_privacy) {
                if (err_buf && err_cap > 0) {
                    snprintf(err_buf, err_cap, "Privacy block: invalid proxy URL");
                }
                return false;
            }
            return true;
        }

        if (!dl_probe_tcp_reachable(host, port, 250)) {
            if (priv->strict_privacy) {
                if (err_buf && err_cap > 0) {
                    snprintf(err_buf, err_cap, "Privacy block: Tor/proxy unreachable");
                }
                return false;
            }
            return true;
        }

        if (proxy_out && proxy_cap > 0) {
            dl_ensure_socks5h(raw, proxy_out, proxy_cap);
        }
        if (use_proxy_out) *use_proxy_out = true;
        return true;
    }

    return true;
}

/* ---- Pure curl progress parser ---- */

static bool is_uint_0_100(const char *s, int *out_v) {
    if (!s || !*s) return false;
    int v = 0;
    for (const char *p = s; *p; p++) {
        if (!isdigit((unsigned char)*p)) return false;
        v = v * 10 + (*p - '0');
        if (v > 100) return false;
    }
    if (out_v) *out_v = v;
    return true;
}

static bool is_all_digits(const char *s) {
    if (!s || !*s) return false;
    for (; *s; s++) {
        if (!isdigit((unsigned char)*s)) return false;
    }
    return true;
}

static void format_curl_speed(const char *tok, char *out, size_t cap) {
    if (!out || cap == 0) return;
    if (!tok || !*tok || strcmp(tok, "0") == 0 || strcmp(tok, "--") == 0) {
        out[0] = '\0';
        return;
    }
    size_t len = strlen(tok);
    if (len >= 2 && tok[len - 2] == '/' && tok[len - 1] == 's') {
        snprintf(out, cap, "%s", tok);
    } else if (is_all_digits(tok)) {
        snprintf(out, cap, "%sB/s", tok);
    } else {
        snprintf(out, cap, "%s/s", tok);
    }
}

bool dl_parse_curl_line(const char *line, kdown_dl_t *dl) {
    if (!line || !dl) return false;

    while (*line == ' ' || *line == '\t') line++;
    if (!*line) return false;

    /* Capture curl error line: "curl: (N) ..." */
    if (strncmp(line, "curl:", 5) == 0) {
        const char *msg = line + 5;
        while (*msg == ' ' || *msg == '\t') msg++;
        size_t len = strlen(msg);
        while (len > 0 && (msg[len - 1] == '\r' || msg[len - 1] == '\n' ||
                           msg[len - 1] == ' ')) {
            len--;
        }
        if (len >= sizeof(dl->err_msg)) len = sizeof(dl->err_msg) - 1;
        memcpy(dl->err_msg, msg, len);
        dl->err_msg[len] = '\0';
        return true;
    }

    /* Tokenize whitespace-delimited columns of curl --progress-meter:
     * curl 8.24 known len (12 cols):
     *   45 3.00M 45 1.37M 0 0 1.37M 0 00:02 00:01 00:01 1.37M
     * curl 8.24 blank left (11 cols):
     *   87 3.00M 87 2.62M 0 0 1.30M 0 00:02 00:02 1.30M
     * curl 8.24 unknown len (10 cols):
     *   100 1.37M 0 1.37M 0 0 1.25M 0 00:01 1.25M
     * curl 8.24 initial (9 cols):
     *   0 0 0 0 0 0 0 0 0 */
    char buf[512];
    snprintf(buf, sizeof(buf), "%s", line);
    char *tok[16];
    int ntok = 0;
    char *p = buf;
    while (*p && ntok < 16) {
        while (*p && isspace((unsigned char)*p)) p++;
        if (!*p) break;
        tok[ntok++] = p;
        while (*p && !isspace((unsigned char)*p)) p++;
        if (*p) *p++ = '\0';
    }

    if (ntok < 9 || ntok > 12) return false;

    int pct_total = 0, pct_recv = 0, pct_xferd = 0;
    if (!is_uint_0_100(tok[0], &pct_total) ||
        !is_uint_0_100(tok[2], &pct_recv) ||
        !is_uint_0_100(tok[4], &pct_xferd)) {
        return false;
    }

    /* Unknown Content-Length reports %Total=100 while %Received=0 */
    bool unknown_len = (pct_total == 100 && pct_recv == 0 && strcmp(tok[3], "0") != 0);
    if (unknown_len) {
        dl->percent = 0.0f;
    } else {
        dl->percent = (float)pct_recv;
    }

    /* Size column */
    if (!unknown_len && strcmp(tok[1], "0") != 0) {
        snprintf(dl->size_str, sizeof(dl->size_str), "%s", tok[1]);
    } else if (strcmp(tok[3], "0") != 0) {
        snprintf(dl->size_str, sizeof(dl->size_str), "%s", tok[3]);
    }

    /* Current speed (last token), fallback to Average Dload (tok[6]) */
    const char *spd = tok[ntok - 1];
    if (strcmp(spd, "0") == 0 && strcmp(tok[6], "0") != 0) {
        spd = tok[6];
    }
    format_curl_speed(spd, dl->speed_str, sizeof(dl->speed_str));

    /* Time Left column only exists as tok[10] when all 12 columns are present */
    if (ntok == 12 && strchr(tok[10], ':') != NULL &&
        strcmp(tok[10], "--:--:--") != 0 &&
        strcmp(tok[10], "--:--") != 0 &&
        strcmp(tok[10], "0:00:00") != 0 &&
        strcmp(tok[10], "00:00") != 0) {
        snprintf(dl->eta_str, sizeof(dl->eta_str), "%s", tok[10]);
    } else {
        dl->eta_str[0] = '\0';
    }

    return true;
}

/* ---- Zero-garbage .kdown.part and .kdown-tmp-* cleanup ---- */

bool dl_make_part_path(const char *dest_dir, const char *filename, uint32_t id,
                       char *out, size_t cap) {
    if (!dest_dir || !*dest_dir || !filename || !*filename || !out || cap < 32) {
        return false;
    }
    int n = snprintf(out, cap, "%s/%s.kdown.part", dest_dir, filename);
    if (n <= 0 || (size_t)n >= cap) return false;

    struct stat st;
    if (lstat(out, &st) == 0) {
        n = snprintf(out, cap, "%s/%s.%u.kdown.part", dest_dir, filename, (unsigned)id);
        if (n <= 0 || (size_t)n >= cap) return false;
    }
    return true;
}

static void split_stem_ext(const char *filename, char *stem, size_t stem_cap,
                           char *ext, size_t ext_cap) {
    /* Preserve common compound tar extensions like .tar.gz, .tar.xz, .tar.zst, .tar.bz2 */
    static const char *const compound[] = {
        ".pkg.tar.zst", ".tar.gz", ".tar.xz", ".tar.zst", ".tar.bz2"
    };
    size_t flen = strlen(filename);
    for (size_t i = 0; i < sizeof(compound) / sizeof(compound[0]); i++) {
        size_t clen = strlen(compound[i]);
        if (flen > clen && strcasecmp(filename + flen - clen, compound[i]) == 0) {
            size_t slen = flen - clen;
            if (slen >= stem_cap) slen = stem_cap - 1;
            memcpy(stem, filename, slen);
            stem[slen] = '\0';
            snprintf(ext, ext_cap, "%s", filename + flen - clen);
            return;
        }
    }

    const char *dot = strrchr(filename, '.');
    if (dot && dot > filename) {
        size_t slen = (size_t)(dot - filename);
        if (slen >= stem_cap) slen = stem_cap - 1;
        memcpy(stem, filename, slen);
        stem[slen] = '\0';
        snprintf(ext, ext_cap, "%s", dot);
    } else {
        snprintf(stem, stem_cap, "%s", filename);
        if (ext_cap > 0) ext[0] = '\0';
    }
}

bool dl_finalize_part_file(const char *part_path, const char *dest_dir,
                           const char *filename,
                           char *final_name_out, size_t final_name_cap) {
    if (!part_path || !*part_path || !dest_dir || !*dest_dir || !filename || !*filename) {
        return false;
    }
    struct stat st;
    if (lstat(part_path, &st) != 0 || !S_ISREG(st.st_mode)) {
        return false;
    }

    char stem[KDOWN_MAX_TITLE];
    char ext[KDOWN_MAX_EXT];
    split_stem_ext(filename, stem, sizeof(stem), ext, sizeof(ext));

    char cand_name[KDOWN_MAX_TITLE + KDOWN_MAX_EXT + 16];
    char target[KDOWN_MAX_PATH];

    for (int attempt = 0; attempt < 1000; attempt++) {
        if (attempt == 0) {
            snprintf(cand_name, sizeof(cand_name), "%s", filename);
        } else {
            snprintf(cand_name, sizeof(cand_name), "%s (%d)%s", stem, attempt, ext);
        }
        int n = snprintf(target, sizeof(target), "%s/%s", dest_dir, cand_name);
        if (n <= 0 || (size_t)n >= sizeof(target)) return false;

        /* Atomic no-clobber link + unlink on same filesystem */
        if (link(part_path, target) == 0) {
            unlink(part_path);
            if (final_name_out && final_name_cap > 0) {
                snprintf(final_name_out, final_name_cap, "%s", cand_name);
            }
            return true;
        }
        if (errno == EEXIST) {
            continue;
        }
        /* Fallback for filesystems without hard links (e.g. vfat/exfat) */
        if (lstat(target, &st) == 0) {
            continue;
        }
        if (rename(part_path, target) == 0) {
            if (final_name_out && final_name_cap > 0) {
                snprintf(final_name_out, final_name_cap, "%s", cand_name);
            }
            return true;
        }
        return false;
    }
    return false;
}

void dl_cleanup_part_file(kdown_dl_t *dl) {
    if (!dl || !dl->part_path[0]) return;
    unlink(dl->part_path);
    dl->part_path[0] = '\0';
}

static bool rm_rf_inner(const char *path, int depth) {
    if (!path || !*path || depth > 8) return false;
    DIR *d = opendir(path);
    if (!d) {
        return errno == ENOENT;
    }

    struct dirent *ent;
    char child[KDOWN_MAX_PATH];
    while ((ent = readdir(d)) != NULL) {
        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) {
            continue;
        }
        int n = snprintf(child, sizeof(child), "%s/%s", path, ent->d_name);
        if (n <= 0 || (size_t)n >= sizeof(child)) continue;

        struct stat st;
        if (lstat(child, &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) {
            rm_rf_inner(child, depth + 1);
        } else {
            unlink(child);
        }
    }
    closedir(d);
    return rmdir(path) == 0 || errno == ENOENT;
}

bool dl_rm_rf_temp_dir(const char *dir_path) {
    if (!dir_path || !*dir_path) return true;
    /* Safety guard: ONLY recursively remove directories named ".kdown-tmp-*" */
    const char *base = strrchr(dir_path, '/');
    base = base ? base + 1 : dir_path;
    if (strncmp(base, ".kdown-tmp-", 11) != 0) {
        return false;
    }
    return rm_rf_inner(dir_path, 0);
}

static pid_t waitpid_eintr_dl(pid_t pid, int *wstatus, int options) {
    pid_t r;
    do {
        r = waitpid(pid, wstatus, options);
    } while (r < 0 && errno == EINTR);
    return r;
}

void dl_kill_and_reap(pid_t pid) {
    if (pid <= 0) return;
    kill(-pid, SIGTERM);

    int wst = 0;
    struct timespec ts = { .tv_sec = 0, .tv_nsec = 5000000L }; /* 5 ms */
    for (int i = 0; i < 10; i++) {
        pid_t r = waitpid_eintr_dl(pid, &wst, WNOHANG);
        if (r == pid || (r < 0 && errno == ECHILD)) return;
        nanosleep(&ts, NULL);
    }

    /* Escalate to SIGKILL and reap synchronously so child cannot recreate temp files */
    kill(-pid, SIGKILL);
    waitpid_eintr_dl(pid, &wst, 0);
}

/* ---- Non-blocking curl subprocess lifecycle ---- */

static pid_t spawn_curl_pipe(char *const argv[], int *out_read_fd) {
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
        setsid();
        signal(SIGCHLD, SIG_DFL);
        signal(SIGPIPE, SIG_DFL);

        int devnull = open("/dev/null", O_RDONLY);
        if (devnull >= 0) {
            dup2(devnull, STDIN_FILENO);
            if (devnull > STDERR_FILENO) close(devnull);
        }

        int fl = fcntl(pfd[1], F_GETFL, 0);
        if (fl >= 0) fcntl(pfd[1], F_SETFL, fl & ~O_NONBLOCK);

        dup2(pfd[1], STDOUT_FILENO);
        dup2(pfd[1], STDERR_FILENO);
        close(pfd[0]);
        if (pfd[1] > STDERR_FILENO) close(pfd[1]);

        execvp(argv[0], argv);
        const char *msg = "curl: (127) failed to execute curl (is curl installed?)\n";
        ssize_t unused = write(STDERR_FILENO, msg, strlen(msg));
        (void)unused;
        _exit(127);
    }

    close(pfd[1]);
    *out_read_fd = pfd[0];
    return pid;
}

bool dl_curl_start(kdown_dl_t *dl, const kdown_privacy_t *priv) {
    if (!dl) return false;

    char proxy_buf[KDOWN_MAX_URL];
    bool use_proxy = false;
    char priv_err[KDOWN_MAX_TITLE];
    if (!dl_privacy_validate(priv, dl->url, proxy_buf, sizeof(proxy_buf),
                             &use_proxy, priv_err, sizeof(priv_err))) {
        dl->status = DL_ERROR;
        snprintf(dl->err_msg, sizeof(dl->err_msg), "%s",
                 priv_err[0] ? priv_err : "Privacy validation failed");
        return false;
    }

    const char *dir = dl->dest_dir[0] ? dl->dest_dir : ".";
    if (!config_mkdir_p(dir)) {
        dl->status = DL_ERROR;
        snprintf(dl->err_msg, sizeof(dl->err_msg), "Cannot create destination folder");
        return false;
    }

    /* Ensure sanitized filename */
    char safe_name[KDOWN_MAX_TITLE];
    if (dl->filename[0]) {
        rules_sanitize_filename(dl->filename, safe_name, sizeof(safe_name));
    } else {
        rules_filename_from_url(dl->url, safe_name, sizeof(safe_name));
    }
    snprintf(dl->filename, sizeof(dl->filename), "%s", safe_name);
    if (!dl->title[0] || strcmp(dl->title, dl->url) == 0) {
        snprintf(dl->title, sizeof(dl->title), "%s", safe_name);
    }

    if (!dl_make_part_path(dir, dl->filename, dl->id,
                           dl->part_path, sizeof(dl->part_path))) {
        dl->status = DL_ERROR;
        snprintf(dl->err_msg, sizeof(dl->err_msg), "Destination path too long");
        return false;
    }

    char *argv[32];
    int argc = 0;
    argv[argc++] = "curl";
    argv[argc++] = "-L";
    argv[argc++] = "--fail";
    argv[argc++] = "--show-error";
    argv[argc++] = "--progress-meter";
    argv[argc++] = "--connect-timeout";
    argv[argc++] = "20";
    argv[argc++] = "--referer";
    argv[argc++] = "";

    if (priv && priv->https_only) {
        argv[argc++] = "--proto";
        argv[argc++] = "=https";
        argv[argc++] = "--proto-redir";
        argv[argc++] = "=https";
    }

    if (use_proxy && proxy_buf[0]) {
        argv[argc++] = "--proxy";
        argv[argc++] = proxy_buf;
    } else if (priv && priv->doh_url[0] && dl_is_https_url(priv->doh_url)) {
        argv[argc++] = "--doh-url";
        argv[argc++] = (char *)priv->doh_url;
    }

    argv[argc++] = "-o";
    argv[argc++] = dl->part_path;
    argv[argc++] = "--";
    argv[argc++] = dl->url;
    argv[argc] = NULL;

    int fd = -1;
    pid_t pid = spawn_curl_pipe(argv, &fd);
    if (pid < 0) {
        dl_cleanup_part_file(dl);
        dl->status = DL_ERROR;
        snprintf(dl->err_msg, sizeof(dl->err_msg), "Failed to spawn curl");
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

bool dl_curl_poll(kdown_dl_t *dl) {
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
                        if (dl_parse_curl_line(dl->line_buf, dl)) {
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
            dl_parse_curl_line(dl->line_buf, dl);
            dl->line_len = 0;
        }
        close(dl->pipe_fd);
        dl->pipe_fd = -1;

        int wstatus = 0;
        pid_t r = 0;
        if (dl->pid > 0) {
            r = waitpid_eintr_dl(dl->pid, &wstatus, WNOHANG);
            if (r == 0) {
                r = waitpid_eintr_dl(dl->pid, &wstatus, 0);
            }
            dl->pid = 0;
        }

        if (r > 0 && WIFEXITED(wstatus) && WEXITSTATUS(wstatus) == 0) {
            char final_name[KDOWN_MAX_TITLE];
            if (dl_finalize_part_file(dl->part_path, dl->dest_dir, dl->filename,
                                      final_name, sizeof(final_name))) {
                dl->part_path[0] = '\0';
                snprintf(dl->filename, sizeof(dl->filename), "%s", final_name);
                snprintf(dl->title, sizeof(dl->title), "%s", final_name);
                dl->status = DL_DONE;
                dl->percent = 100.0f;
                dl->speed_str[0] = '\0';
                dl->eta_str[0] = '\0';
            } else {
                dl_cleanup_part_file(dl);
                dl->status = DL_ERROR;
                snprintf(dl->err_msg, sizeof(dl->err_msg), "Failed to finalize downloaded file");
            }
        } else {
            /* Zero-garbage guarantee on error */
            dl_cleanup_part_file(dl);
            dl->status = DL_ERROR;
            if (!dl->err_msg[0]) {
                if (r > 0 && WIFEXITED(wstatus)) {
                    snprintf(dl->err_msg, sizeof(dl->err_msg),
                             "curl exited with code %d", WEXITSTATUS(wstatus));
                } else {
                    snprintf(dl->err_msg, sizeof(dl->err_msg), "Download failed");
                }
            }
        }
        changed = true;
    }

    return changed;
}

void dl_curl_cancel(kdown_dl_t *dl) {
    if (!dl) return;
    if (dl->pipe_fd >= 0) {
        close(dl->pipe_fd);
        dl->pipe_fd = -1;
    }
    if (dl->pid > 0) {
        dl_kill_and_reap(dl->pid);
        dl->pid = 0;
    }
    /* Zero-garbage guarantee on cancel */
    dl_cleanup_part_file(dl);
    dl->status = DL_CANCELLED;
    dl->speed_str[0] = '\0';
    dl->eta_str[0] = '\0';
}

/* ---- Unified download dispatcher ---- */

bool dl_start_item(kdown_dl_t *dl, bool has_ffmpeg, const kdown_privacy_t *priv) {
    if (!dl) return false;
    if (dl->kind == DL_KIND_FILE) {
        return dl_curl_start(dl, priv);
    }
    return ytdlp_dl_start(dl, has_ffmpeg, priv);
}

bool dl_poll_item(kdown_dl_t *dl) {
    if (!dl) return false;
    if (dl->kind == DL_KIND_FILE) {
        return dl_curl_poll(dl);
    }
    return ytdlp_dl_poll(dl);
}

void dl_cancel_item(kdown_dl_t *dl) {
    if (!dl) return;
    if (dl->kind == DL_KIND_FILE) {
        dl_curl_cancel(dl);
    } else {
        ytdlp_dl_cancel(dl);
    }
}

int dl_pump_queue(kdown_state_t *st, bool has_ffmpeg) {
    if (!st) return 0;
    int max_c = st->max_concurrent > 0 ? st->max_concurrent : 2;
    int running = 0;
    for (size_t i = 0; i < st->dl_count; i++) {
        if (st->dls[i].status == DL_RUNNING) running++;
    }
    int started = 0;
    for (size_t i = 0; i < st->dl_count && running < max_c; i++) {
        if (st->dls[i].status == DL_QUEUED) {
            if (dl_start_item(&st->dls[i], has_ffmpeg, &st->settings.privacy)) {
                running++;
                started++;
            }
        }
    }
    return started;
}
