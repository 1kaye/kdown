#include "tor.h"
#include "config.h"
#include "dl.h"
#include "ytdlp.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static pid_t waitpid_eintr_tor(pid_t pid, int *wstatus, int options) {
    pid_t r;
    do {
        r = waitpid(pid, wstatus, options);
    } while (r < 0 && errno == EINTR);
    return r;
}

void tor_mgr_init(kdown_tor_t *tor) {
    if (!tor) return;
    memset(tor, 0, sizeof(*tor));
    tor->pipe_fd = -1;
}

bool tor_mgr_is_loopback_host(const char *host) {
    if (!host || !*host) return false;
    return strcmp(host, "127.0.0.1") == 0 ||
           strcasecmp(host, "localhost") == 0 ||
           strcmp(host, "::1") == 0;
}

bool tor_mgr_parse_line(const char *line, int *pct_out, bool *ready_out,
                        char *err_out, size_t err_cap) {
    if (!line || !*line) return false;

    const char *bs = strstr(line, "Bootstrapped ");
    if (bs) {
        bs += 13;
        if (isdigit((unsigned char)*bs)) {
            int pct = 0;
            while (isdigit((unsigned char)*bs)) {
                pct = pct * 10 + (*bs - '0');
                if (pct > 100) pct = 100;
                bs++;
            }
            if (*bs == '%') {
                if (pct_out) *pct_out = pct;
                if (ready_out) *ready_out = (pct >= 100);
                return true;
            }
        }
    }

    const char *err = strstr(line, "[err]");
    if (err && err_out && err_cap > 0) {
        err += 5;
        while (*err == ' ' || *err == '\t') err++;
        size_t len = strlen(err);
        while (len > 0 && (err[len - 1] == '\r' || err[len - 1] == '\n' ||
                           err[len - 1] == ' ')) {
            len--;
        }
        if (len >= err_cap) len = err_cap - 1;
        memcpy(err_out, err, len);
        err_out[len] = '\0';
        return true;
    }

    return false;
}

static bool tor_data_dir(char *out, size_t cap) {
    if (!out || cap < 32) return false;
    const char *xdg = getenv("XDG_CACHE_HOME");
    if (xdg && xdg[0] == '/') {
        int n = snprintf(out, cap, "%s/kdown/tor", xdg);
        return n > 0 && (size_t)n < cap;
    }
    const char *home = getenv("HOME");
    if (home && home[0] == '/') {
        int n = snprintf(out, cap, "%s/.cache/kdown/tor", home);
        return n > 0 && (size_t)n < cap;
    }
    const char *run = getenv("XDG_RUNTIME_DIR");
    if (run && run[0] == '/') {
        int n = snprintf(out, cap, "%s/kdown-tor", run);
        return n > 0 && (size_t)n < cap;
    }
    return false;
}

static bool ensure_tor_data_dir(char *out, size_t cap) {
    if (!tor_data_dir(out, cap)) return false;
    if (!config_mkdir_p(out)) return false;
    if (chmod(out, 0700) != 0) return false;
    return true;
}

void tor_mgr_stop(kdown_tor_t *tor) {
    if (!tor) return;
    if (tor->pipe_fd >= 0) {
        close(tor->pipe_fd);
        tor->pipe_fd = -1;
    }
    if (tor->pid > 0) {
        pid_t pid = tor->pid;
        kill(-pid, SIGTERM);

        int wst = 0;
        struct timespec ts = { .tv_sec = 0, .tv_nsec = 5000000L }; /* 5 ms */
        bool reaped = false;
        for (int i = 0; i < 80; i++) { /* up to 400 ms for clean Tor shutdown */
            pid_t r = waitpid_eintr_tor(pid, &wst, WNOHANG);
            if (r == pid || (r < 0 && errno == ECHILD)) {
                reaped = true;
                break;
            }
            nanosleep(&ts, NULL);
        }
        if (!reaped) {
            kill(-pid, SIGKILL);
            waitpid_eintr_tor(pid, &wst, 0);
        }
        tor->pid = 0;
    }
    tor->ready = false;
    tor->external = false;
    tor->bootstrap_pct = 0;
    tor->host[0] = '\0';
    tor->port = 0;
    tor->line_len = 0;
}

bool tor_mgr_sync(kdown_tor_t *tor, const kdown_privacy_t *priv) {
    if (!tor) return false;

    if (!priv || priv->mode != PRIV_TOR) {
        tor_mgr_stop(tor);
        tor->last_err[0] = '\0';
        return false;
    }

    const char *proxy = dl_privacy_active_proxy(priv);
    char host[256];
    uint16_t port = 0;
    if (!proxy || !dl_parse_proxy_host_port(proxy, host, sizeof(host), &port)) {
        tor_mgr_stop(tor);
        snprintf(tor->last_err, sizeof(tor->last_err), "Invalid Tor proxy endpoint");
        return false;
    }

    /* Already running our managed Tor on this exact endpoint */
    if (tor->pid > 0 && tor->port == port && strcmp(tor->host, host) == 0) {
        return true;
    }

    /* Endpoint changed -> stop previous managed Tor */
    if (tor->pid > 0) {
        tor_mgr_stop(tor);
    }

    /* If an external Tor daemon is already reachable on this endpoint, reuse it */
    if (dl_probe_tcp_reachable(host, port, 120)) {
        tor->external = true;
        tor->ready = true;
        tor->bootstrap_pct = 100;
        snprintf(tor->host, sizeof(tor->host), "%s", host);
        tor->port = port;
        tor->last_err[0] = '\0';
        return true;
    }

    tor->external = false;
    tor->ready = false;
    tor->bootstrap_pct = 0;

    if (!tor_mgr_is_loopback_host(host)) {
        snprintf(tor->last_err, sizeof(tor->last_err),
                 "Remote Tor proxy unreachable");
        return false;
    }

    if (!ytdlp_has_binary("tor")) {
        snprintf(tor->last_err, sizeof(tor->last_err),
                 "tor binary not installed");
        return false;
    }

    char data_dir[KDOWN_MAX_PATH];
    if (!ensure_tor_data_dir(data_dir, sizeof(data_dir))) {
        snprintf(tor->last_err, sizeof(tor->last_err),
                 "Cannot create Tor cache directory");
        return false;
    }

    char torrc_path[KDOWN_MAX_PATH + 16];
    int tn = snprintf(torrc_path, sizeof(torrc_path), "%s/torrc", data_dir);
    if (tn <= 0 || (size_t)tn >= sizeof(torrc_path)) {
        snprintf(tor->last_err, sizeof(tor->last_err), "Tor cache path too long");
        return false;
    }

    char socks_arg[128];
    if (strcmp(host, "::1") == 0) {
        snprintf(socks_arg, sizeof(socks_arg), "[::1]:%u", (unsigned)port);
    } else {
        snprintf(socks_arg, sizeof(socks_arg), "127.0.0.1:%u", (unsigned)port);
    }

    int pfd[2];
    if (pipe2(pfd, O_NONBLOCK | O_CLOEXEC) != 0) {
        snprintf(tor->last_err, sizeof(tor->last_err), "Failed to create pipe for tor");
        return false;
    }

    pid_t ppid_before = getpid();
    pid_t pid = fork();
    if (pid < 0) {
        close(pfd[0]);
        close(pfd[1]);
        snprintf(tor->last_err, sizeof(tor->last_err), "Failed to fork tor");
        return false;
    }

    if (pid == 0) {
        /* Guarantee Tor terminates automatically if kdown dies unexpectedly */
        prctl(PR_SET_PDEATHSIG, SIGTERM);
        if (getppid() != ppid_before) {
            _exit(1);
        }

        setsid();
        signal(SIGCHLD, SIG_DFL);
        signal(SIGPIPE, SIG_DFL);
        signal(SIGTERM, SIG_DFL);
        signal(SIGINT, SIG_DFL);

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

        char *argv[] = {
            "tor",
            "--ignore-missing-torrc",
            "-f", torrc_path,
            "--SocksPort", socks_arg,
            "--DataDirectory", data_dir,
            "--ClientOnly", "1",
            "--AvoidDiskWrites", "1",
            "--RunAsDaemon", "0",
            "--Log", "notice stdout",
            NULL
        };
        execvp("tor", argv);
        const char *msg = "[err] Failed to execute tor binary\n";
        ssize_t unused = write(STDERR_FILENO, msg, strlen(msg));
        (void)unused;
        _exit(127);
    }

    close(pfd[1]);
    tor->pid = pid;
    tor->pipe_fd = pfd[0];
    tor->ready = false;
    tor->external = false;
    tor->bootstrap_pct = 0;
    snprintf(tor->host, sizeof(tor->host), "%s", host);
    tor->port = port;
    tor->last_err[0] = '\0';
    tor->line_len = 0;
    return true;
}

bool tor_mgr_poll(kdown_tor_t *tor, bool *just_ready, bool *exited) {
    if (just_ready) *just_ready = false;
    if (exited) *exited = false;
    if (!tor || tor->pipe_fd < 0) return false;

    bool changed = false;
    bool eof = false;
    char rbuf[2048];

    for (;;) {
        ssize_t n = read(tor->pipe_fd, rbuf, sizeof(rbuf));
        if (n > 0) {
            for (ssize_t i = 0; i < n; i++) {
                char c = rbuf[i];
                if (c == '\n' || c == '\r') {
                    if (tor->line_len > 0) {
                        tor->line_buf[tor->line_len] = '\0';
                        int pct = tor->bootstrap_pct;
                        bool rdy = tor->ready;
                        if (tor_mgr_parse_line(tor->line_buf, &pct, &rdy,
                                               tor->last_err, sizeof(tor->last_err))) {
                            if (pct != tor->bootstrap_pct) {
                                tor->bootstrap_pct = pct;
                                changed = true;
                            }
                            if (rdy && !tor->ready) {
                                tor->ready = true;
                                if (just_ready) *just_ready = true;
                                changed = true;
                            }
                        }
                        tor->line_len = 0;
                    }
                } else if (tor->line_len + 1 < sizeof(tor->line_buf)) {
                    tor->line_buf[tor->line_len++] = c;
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
        if (tor->line_len > 0) {
            tor->line_buf[tor->line_len] = '\0';
            int pct = tor->bootstrap_pct;
            bool rdy = tor->ready;
            tor_mgr_parse_line(tor->line_buf, &pct, &rdy,
                               tor->last_err, sizeof(tor->last_err));
            tor->line_len = 0;
        }
        close(tor->pipe_fd);
        tor->pipe_fd = -1;

        if (tor->pid > 0) {
            int wst = 0;
            pid_t r = waitpid_eintr_tor(tor->pid, &wst, WNOHANG);
            if (r == 0) {
                r = waitpid_eintr_tor(tor->pid, &wst, 0);
            }
            (void)r;
            tor->pid = 0;
        }

        tor->ready = false;
        tor->bootstrap_pct = 0;
        if (exited) *exited = true;
        changed = true;
    }

    return changed;
}

bool tor_mgr_is_starting(const kdown_tor_t *tor) {
    return tor && tor->pid > 0 && !tor->ready;
}

bool tor_mgr_is_ready(const kdown_tor_t *tor) {
    return tor && tor->ready && (tor->pid > 0 || tor->external);
}
