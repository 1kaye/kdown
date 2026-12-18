#include "picker.h"
#include "ytdlp.h"

#include <ctype.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

/* ---- Pure URI decoder ---- */

static int hex_val(unsigned char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

bool picker_decode_uri(const char *uri, char *out, size_t cap) {
    if (!uri || !out || cap < 2) return false;

    /* Trim leading whitespace */
    while (*uri && isspace((unsigned char)*uri)) uri++;
    size_t len = strlen(uri);
    while (len > 0 && isspace((unsigned char)uri[len - 1])) len--;
    if (len == 0) return false;
    if (len == 1 && uri[0] == '-') return false; /* Never treat "-" as a path */

    const char *p = uri;
    const char *end = uri + len;
    bool is_uri = false;

    if (len >= 7 && strncmp(p, "file://", 7) == 0) {
        is_uri = true;
        p += 7;
        if ((size_t)(end - p) >= 10 && strncmp(p, "localhost/", 10) == 0) {
            p += 9; /* Keep leading '/' */
        }
        if (p >= end || *p != '/') return false;
    }

    size_t o = 0;
    while (p < end && o + 1 < cap) {
        if (is_uri && *p == '%' && p + 2 < end &&
            isxdigit((unsigned char)p[1]) && isxdigit((unsigned char)p[2])) {
            int hi = hex_val((unsigned char)p[1]);
            int lo = hex_val((unsigned char)p[2]);
            int ch = (hi << 4) | lo;
            if (ch == 0) return false; /* Reject embedded NUL */
            out[o++] = (char)ch;
            p += 3;
        } else {
            out[o++] = *p++;
        }
    }
    if (p < end) return false; /* Truncated */
    out[o] = '\0';

    /* Strip trailing slash unless root "/" */
    while (o > 1 && out[o - 1] == '/') {
        out[--o] = '\0';
    }
    return o > 0;
}

/* ---- Child-side dlopen(libsystemd/libelogind/libbasu) XDG Portal OpenFile ---- */

typedef struct sd_bus sd_bus;
typedef struct sd_bus_message sd_bus_message;
typedef struct sd_bus_slot sd_bus_slot;
typedef struct {
    const char *name;
    const char *message;
    int _need_free;
} sd_bus_error_compat;
typedef int (*sd_bus_message_handler_t)(sd_bus_message *m, void *userdata,
                                        sd_bus_error_compat *ret_error);

typedef struct {
    int (*open_user)(sd_bus **ret);
    sd_bus *(*unref)(sd_bus *bus);
    int (*get_unique_name)(sd_bus *bus, const char **unique);
    int (*match_signal)(sd_bus *bus, sd_bus_slot **ret, const char *sender,
                        const char *path, const char *interface,
                        const char *member, sd_bus_message_handler_t cb,
                        void *userdata);
    sd_bus_slot *(*slot_unref)(sd_bus_slot *slot);
    int (*msg_new_method_call)(sd_bus *bus, sd_bus_message **m,
                               const char *dest, const char *path,
                               const char *iface, const char *member);
    int (*msg_append)(sd_bus_message *m, const char *types, ...);
    int (*msg_open_container)(sd_bus_message *m, char type, const char *contents);
    int (*msg_close_container)(sd_bus_message *m);
    int (*msg_append_array)(sd_bus_message *m, char type, const void *ptr, size_t size);
    int (*call)(sd_bus *bus, sd_bus_message *m, uint64_t usec,
                sd_bus_error_compat *error, sd_bus_message **reply);
    sd_bus_message *(*msg_unref)(sd_bus_message *m);
    int (*msg_read)(sd_bus_message *m, const char *types, ...);
    int (*msg_enter_container)(sd_bus_message *m, char type, const char *contents);
    int (*msg_exit_container)(sd_bus_message *m);
    int (*msg_skip)(sd_bus_message *m, const char *types);
    int (*get_fd)(sd_bus *bus);
    int (*process)(sd_bus *bus, sd_bus_message **r);
    int (*get_timeout)(sd_bus *bus, uint64_t *timeout_usec);
} sdbus_api_t;

typedef struct {
    sdbus_api_t *api;
    int pipe_w;
    bool done;
} portal_ctx_t;

static bool load_sdbus(sdbus_api_t *api, void **out_handle) {
    static const char *const libs[] = {
        "libsystemd.so.0",
        "libelogind.so.0",
        "libbasu.so.0"
    };
    void *h = NULL;
    for (size_t i = 0; i < sizeof(libs) / sizeof(libs[0]); i++) {
        h = dlopen(libs[i], RTLD_LAZY | RTLD_LOCAL);
        if (h) break;
    }
    if (!h) return false;

#define LOAD_SYM(field, sym) \
    do { \
        *(void **)(&api->field) = dlsym(h, sym); \
        if (!api->field) { dlclose(h); return false; } \
    } while (0)

    LOAD_SYM(open_user,           "sd_bus_open_user");
    LOAD_SYM(unref,               "sd_bus_unref");
    LOAD_SYM(get_unique_name,     "sd_bus_get_unique_name");
    LOAD_SYM(match_signal,        "sd_bus_match_signal");
    LOAD_SYM(slot_unref,          "sd_bus_slot_unref");
    LOAD_SYM(msg_new_method_call, "sd_bus_message_new_method_call");
    LOAD_SYM(msg_append,          "sd_bus_message_append");
    LOAD_SYM(msg_open_container,  "sd_bus_message_open_container");
    LOAD_SYM(msg_close_container, "sd_bus_message_close_container");
    LOAD_SYM(msg_append_array,    "sd_bus_message_append_array");
    LOAD_SYM(call,                "sd_bus_call");
    LOAD_SYM(msg_unref,           "sd_bus_message_unref");
    LOAD_SYM(msg_read,            "sd_bus_message_read");
    LOAD_SYM(msg_enter_container, "sd_bus_message_enter_container");
    LOAD_SYM(msg_exit_container,  "sd_bus_message_exit_container");
    LOAD_SYM(msg_skip,            "sd_bus_message_skip");
    LOAD_SYM(get_fd,              "sd_bus_get_fd");
    LOAD_SYM(process,             "sd_bus_process");
    LOAD_SYM(get_timeout,         "sd_bus_get_timeout");
#undef LOAD_SYM

    *out_handle = h;
    return true;
}

static int on_portal_response(sd_bus_message *m, void *userdata,
                              sd_bus_error_compat *ret_error) {
    (void)ret_error;
    portal_ctx_t *ctx = (portal_ctx_t *)userdata;
    sdbus_api_t *api = ctx->api;

    uint32_t response = 2;
    if (api->msg_read(m, "u", &response) < 0) {
        ctx->done = true;
        return 0;
    }
    if (response == 0 && api->msg_enter_container(m, 'a', "{sv}") >= 0) {
        while (api->msg_enter_container(m, 'e', "sv") > 0) {
            const char *key = NULL;
            if (api->msg_read(m, "s", &key) >= 0 && key && strcmp(key, "uris") == 0) {
                if (api->msg_enter_container(m, 'v', "as") >= 0) {
                    if (api->msg_enter_container(m, 'a', "s") >= 0) {
                        const char *uri = NULL;
                        if (api->msg_read(m, "s", &uri) > 0 && uri && *uri) {
                            ssize_t u1 = write(ctx->pipe_w, uri, strlen(uri));
                            ssize_t u2 = write(ctx->pipe_w, "\n", 1);
                            (void)u1;
                            (void)u2;
                        }
                        api->msg_exit_container(m);
                    }
                    api->msg_exit_container(m);
                }
            } else {
                api->msg_skip(m, "v");
            }
            api->msg_exit_container(m);
        }
        api->msg_exit_container(m);
    }

    ctx->done = true;
    return 0;
}

static bool run_portal_dir_picker(int pipe_w, const char *initial_dir) {
    sdbus_api_t api;
    void *dlh = NULL;
    if (!load_sdbus(&api, &dlh)) return false;

    sd_bus *bus = NULL;
    if (api.open_user(&bus) < 0 || !bus) {
        dlclose(dlh);
        return false;
    }

    const char *uniq = NULL;
    if (api.get_unique_name(bus, &uniq) < 0 || !uniq) {
        api.unref(bus);
        dlclose(dlh);
        return false;
    }

    char clean_uniq[128];
    size_t uo = 0;
    for (const char *p = (*uniq == ':' ? uniq + 1 : uniq);
         *p && uo + 1 < sizeof(clean_uniq); p++) {
        clean_uniq[uo++] = (*p == '.') ? '_' : *p;
    }
    clean_uniq[uo] = '\0';

    char token[64];
    snprintf(token, sizeof(token), "kdown_%ld", (long)getpid());

    char req_path[256];
    snprintf(req_path, sizeof(req_path),
             "/org/freedesktop/portal/desktop/request/%s/%s",
             clean_uniq, token);

    portal_ctx_t ctx = { .api = &api, .pipe_w = pipe_w, .done = false };
    sd_bus_slot *slot = NULL;
    if (api.match_signal(bus, &slot,
                         "org.freedesktop.portal.Desktop",
                         req_path,
                         "org.freedesktop.portal.Request",
                         "Response",
                         on_portal_response, &ctx) < 0) {
        api.unref(bus);
        dlclose(dlh);
        return false;
    }

    sd_bus_message *msg = NULL;
    int r = api.msg_new_method_call(bus, &msg,
                                    "org.freedesktop.portal.Desktop",
                                    "/org/freedesktop/portal/desktop",
                                    "org.freedesktop.portal.FileChooser",
                                    "OpenFile");
    if (r >= 0) r = api.msg_append(msg, "ss", "", "Select Download Folder");
    if (r >= 0) r = api.msg_open_container(msg, 'a', "{sv}");

    /* handle_token */
    if (r >= 0) {
        r = api.msg_open_container(msg, 'e', "sv");
        if (r >= 0) r = api.msg_append(msg, "s", "handle_token");
        if (r >= 0) r = api.msg_open_container(msg, 'v', "s");
        if (r >= 0) r = api.msg_append(msg, "s", token);
        if (r >= 0) r = api.msg_close_container(msg);
        if (r >= 0) r = api.msg_close_container(msg);
    }

    /* directory = true */
    if (r >= 0) {
        int dir_true = 1;
        r = api.msg_open_container(msg, 'e', "sv");
        if (r >= 0) r = api.msg_append(msg, "s", "directory");
        if (r >= 0) r = api.msg_open_container(msg, 'v', "b");
        if (r >= 0) r = api.msg_append(msg, "b", dir_true);
        if (r >= 0) r = api.msg_close_container(msg);
        if (r >= 0) r = api.msg_close_container(msg);
    }

    /* multiple = false */
    if (r >= 0) {
        int mult_false = 0;
        r = api.msg_open_container(msg, 'e', "sv");
        if (r >= 0) r = api.msg_append(msg, "s", "multiple");
        if (r >= 0) r = api.msg_open_container(msg, 'v', "b");
        if (r >= 0) r = api.msg_append(msg, "b", mult_false);
        if (r >= 0) r = api.msg_close_container(msg);
        if (r >= 0) r = api.msg_close_container(msg);
    }

    /* current_folder (ay, NUL-terminated realpath) */
    char resolved[KDOWN_MAX_PATH];
    if (r >= 0 && initial_dir && *initial_dir && realpath(initial_dir, resolved)) {
        r = api.msg_open_container(msg, 'e', "sv");
        if (r >= 0) r = api.msg_append(msg, "s", "current_folder");
        if (r >= 0) r = api.msg_open_container(msg, 'v', "ay");
        if (r >= 0) r = api.msg_append_array(msg, 'y', resolved, strlen(resolved) + 1);
        if (r >= 0) r = api.msg_close_container(msg);
        if (r >= 0) r = api.msg_close_container(msg);
    }

    if (r >= 0) r = api.msg_close_container(msg);

    sd_bus_message *reply = NULL;
    if (r >= 0) {
        r = api.call(bus, msg, 15000000ULL, NULL, &reply);
    }
    if (msg) api.msg_unref(msg);
    if (reply) api.msg_unref(reply);

    if (r < 0) {
        api.slot_unref(slot);
        api.unref(bus);
        dlclose(dlh);
        return false;
    }

    /* Event loop watching both D-Bus fd and parent pipe_w (POLLERR/POLLHUP auto-cancel) */
    while (!ctx.done) {
        while ((r = api.process(bus, NULL)) > 0) {
            if (ctx.done) break;
        }
        if (r < 0 || ctx.done) break;

        int bfd = api.get_fd(bus);
        if (bfd < 0) break;

        struct pollfd pfds[2] = {
            { .fd = bfd,    .events = POLLIN, .revents = 0 },
            { .fd = pipe_w, .events = 0,      .revents = 0 }
        };
        int pr = poll(pfds, 2, 1000);
        if (pr < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (pfds[1].revents & (POLLERR | POLLHUP | POLLNVAL)) {
            /* Parent closed picker_fd -> exit to auto-cancel portal dialog */
            break;
        }
    }

    api.slot_unref(slot);
    api.unref(bus);
    dlclose(dlh);
    return true;
}

static void run_fallback_dir_picker(int pipe_w, const char *initial_dir) {
    int devnull = open("/dev/null", O_RDWR);
    if (devnull >= 0) {
        dup2(devnull, STDIN_FILENO);
        dup2(devnull, STDERR_FILENO);
        if (devnull > STDERR_FILENO) close(devnull);
    }
    dup2(pipe_w, STDOUT_FILENO);
    if (pipe_w > STDERR_FILENO) close(pipe_w);

    const char *dir = (initial_dir && *initial_dir) ? initial_dir : ".";
    char zdir[KDOWN_MAX_PATH + 2];
    snprintf(zdir, sizeof(zdir), "%s/", dir);

    execlp("zenity", "zenity", "--file-selection", "--directory",
           "--title=Select Download Folder", "--filename", zdir, (char *)NULL);
    execlp("kdialog", "kdialog", "--getexistingdirectory", dir, (char *)NULL);
    execlp("yad", "yad", "--file", "--directory",
           "--title=Select Download Folder", "--filename", zdir, (char *)NULL);
    _exit(1);
}

/* ---- Parent-side lifecycle ---- */

void picker_init(kdown_picker_t *pk) {
    if (!pk) return;
    memset(pk, 0, sizeof(*pk));
    pk->pipe_fd = -1;
}

bool picker_open_dir(kdown_picker_t *pk, const char *initial_dir) {
    if (!pk || pk->pipe_fd >= 0) return false; /* Guard against duplicate open */

    int pfd[2];
    if (pipe2(pfd, O_NONBLOCK | O_CLOEXEC) != 0) return false;

    pid_t pid = fork();
    if (pid < 0) {
        close(pfd[0]);
        close(pfd[1]);
        return false;
    }

    if (pid == 0) {
        signal(SIGCHLD, SIG_DFL);
        signal(SIGPIPE, SIG_DFL);
        close(pfd[0]);

        /* Make write end blocking in child */
        int fl = fcntl(pfd[1], F_GETFL, 0);
        if (fl >= 0) fcntl(pfd[1], F_SETFL, fl & ~O_NONBLOCK);

        if (run_portal_dir_picker(pfd[1], initial_dir)) {
            close(pfd[1]);
            _exit(0);
        }
        run_fallback_dir_picker(pfd[1], initial_dir);
        _exit(1);
    }

    close(pfd[1]);
    pk->pipe_fd = pfd[0];
    pk->pid = pid;
    pk->len = 0;
    return true;
}

bool picker_poll(kdown_picker_t *pk, char *out_dir, size_t out_cap) {
    if (out_dir && out_cap > 0) out_dir[0] = '\0';
    if (!pk || pk->pipe_fd < 0) return false;

    bool eof = false;
    for (;;) {
        size_t avail = sizeof(pk->buf) - 1 - pk->len;
        char discard[256];
        ssize_t n = avail > 0
                    ? read(pk->pipe_fd, pk->buf + pk->len, avail)
                    : read(pk->pipe_fd, discard, sizeof(discard));
        if (n > 0) {
            if (avail > 0) pk->len += (size_t)n;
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

    if (!eof) return false;

    pk->buf[pk->len] = '\0';
    close(pk->pipe_fd);
    pk->pipe_fd = -1;
    if (pk->pid > 0) {
        int wst = 0;
        pid_t r;
        do {
            r = waitpid(pk->pid, &wst, WNOHANG);
        } while (r < 0 && errno == EINTR);
        if (r == 0) {
            do {
                r = waitpid(pk->pid, &wst, 0);
            } while (r < 0 && errno == EINTR);
        }
        pk->pid = 0;
    }

    /* Take first non-empty line */
    char *nl = strpbrk(pk->buf, "\r\n");
    if (nl) *nl = '\0';

    if (out_dir && out_cap > 0 && pk->buf[0]) {
        char decoded[KDOWN_MAX_PATH];
        if (picker_decode_uri(pk->buf, decoded, sizeof(decoded))) {
            struct stat st;
            if (stat(decoded, &st) == 0 && S_ISDIR(st.st_mode)) {
                snprintf(out_dir, out_cap, "%s", decoded);
            }
        }
    }
    pk->len = 0;
    return true;
}

void picker_cancel(kdown_picker_t *pk) {
    if (!pk) return;
    if (pk->pipe_fd >= 0) {
        /* Closing read end triggers POLLERR/POLLHUP in portal child for clean auto-cancel */
        close(pk->pipe_fd);
        pk->pipe_fd = -1;
    }
    if (pk->pid > 0) {
        ytdlp_track_cancelled(pk->pid);
        pk->pid = 0;
    }
    pk->len = 0;
}
