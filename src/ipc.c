#include "ipc.h"
#include "ytdlp.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

bool ipc_socket_path(char *buf, size_t cap) {
    if (!buf || cap == 0) return false;
    const char *rt = getenv("XDG_RUNTIME_DIR");
    int n;
    if (rt && *rt) {
        n = snprintf(buf, cap, "%s/kdown.sock", rt);
    } else {
        n = snprintf(buf, cap, "/tmp/kdown-%lu.sock", (unsigned long)getuid());
    }
    return n > 0 && (size_t)n < cap;
}

/* ---- Minimal, fuzz-safe JSON parser for Firefox Native Messaging ---- */

typedef struct {
    const char *p;
    const char *end;
    int depth;
} json_cur_t;

static void j_skip_ws(json_cur_t *c) {
    while (c->p < c->end && (*c->p == ' ' || *c->p == '\t' ||
                             *c->p == '\r' || *c->p == '\n')) {
        c->p++;
    }
}

static bool j_hex4(const char *s, uint32_t *out) {
    uint32_t v = 0;
    for (int i = 0; i < 4; i++) {
        unsigned char ch = (unsigned char)s[i];
        if (!isxdigit(ch)) return false;
        v <<= 4;
        if (ch >= '0' && ch <= '9') v |= (uint32_t)(ch - '0');
        else if (ch >= 'a' && ch <= 'f') v |= (uint32_t)(ch - 'a' + 10);
        else v |= (uint32_t)(ch - 'A' + 10);
    }
    *out = v;
    return true;
}

static void append_utf8(char *out, size_t cap, size_t *pos, uint32_t cp) {
    if (!out || cap == 0) return;
    if (cp == 0) return; /* Do not embed NUL bytes in C strings */
    char tmp[4];
    size_t n = 0;
    if (cp <= 0x7Fu) {
        tmp[0] = (char)cp;
        n = 1;
    } else if (cp <= 0x7FFu) {
        tmp[0] = (char)(0xC0u | (cp >> 6));
        tmp[1] = (char)(0x80u | (cp & 0x3Fu));
        n = 2;
    } else if (cp <= 0xFFFFu) {
        tmp[0] = (char)(0xE0u | (cp >> 12));
        tmp[1] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
        tmp[2] = (char)(0x80u | (cp & 0x3Fu));
        n = 3;
    } else if (cp <= 0x10FFFFu) {
        tmp[0] = (char)(0xF0u | (cp >> 18));
        tmp[1] = (char)(0x80u | ((cp >> 12) & 0x3Fu));
        tmp[2] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
        tmp[3] = (char)(0x80u | (cp & 0x3Fu));
        n = 4;
    } else {
        return;
    }
    if (*pos + n < cap) {
        memcpy(out + *pos, tmp, n);
        *pos += n;
    }
}

static bool j_parse_string(json_cur_t *c, char *out, size_t cap) {
    j_skip_ws(c);
    if (c->p >= c->end || *c->p != '"') return false;
    c->p++;
    size_t pos = 0;
    while (c->p < c->end) {
        unsigned char ch = (unsigned char)*c->p++;
        if (ch == '"') {
            if (out && cap > 0) out[pos < cap ? pos : cap - 1] = '\0';
            return true;
        }
        if (ch < 0x20) return false; /* Unescaped control char */
        if (ch == '\\') {
            if (c->p >= c->end) return false;
            char esc = *c->p++;
            switch (esc) {
                case '"':  append_utf8(out, cap, &pos, '"');  break;
                case '\\': append_utf8(out, cap, &pos, '\\'); break;
                case '/':  append_utf8(out, cap, &pos, '/');  break;
                case 'b':  append_utf8(out, cap, &pos, '\b'); break;
                case 'f':  append_utf8(out, cap, &pos, '\f'); break;
                case 'n':  append_utf8(out, cap, &pos, '\n'); break;
                case 'r':  append_utf8(out, cap, &pos, '\r'); break;
                case 't':  append_utf8(out, cap, &pos, '\t'); break;
                case 'u': {
                    if (c->end - c->p < 4) return false;
                    uint32_t u1 = 0;
                    if (!j_hex4(c->p, &u1)) return false;
                    c->p += 4;
                    uint32_t cp = u1;
                    if (u1 >= 0xD800u && u1 <= 0xDBFFu) {
                        if (c->end - c->p >= 6 && c->p[0] == '\\' && c->p[1] == 'u') {
                            uint32_t u2 = 0;
                            if (j_hex4(c->p + 2, &u2) && u2 >= 0xDC00u && u2 <= 0xDFFFu) {
                                c->p += 6;
                                cp = 0x10000u + (((u1 - 0xD800u) << 10) | (u2 - 0xDC00u));
                            }
                        }
                    }
                    append_utf8(out, cap, &pos, cp);
                    break;
                }
                default:
                    return false;
            }
        } else {
            if (out && pos + 1 < cap) out[pos++] = (char)ch;
        }
    }
    return false;
}

static bool j_skip_value(json_cur_t *c);

static bool j_skip_array(json_cur_t *c) {
    if (c->depth > 32) return false;
    c->depth++;
    c->p++; /* '[' */
    j_skip_ws(c);
    if (c->p < c->end && *c->p == ']') {
        c->p++;
        c->depth--;
        return true;
    }
    for (;;) {
        if (!j_skip_value(c)) return false;
        j_skip_ws(c);
        if (c->p >= c->end) return false;
        if (*c->p == ']') {
            c->p++;
            c->depth--;
            return true;
        }
        if (*c->p != ',') return false;
        c->p++;
    }
}

static bool j_skip_object(json_cur_t *c) {
    if (c->depth > 32) return false;
    c->depth++;
    c->p++; /* '{' */
    j_skip_ws(c);
    if (c->p < c->end && *c->p == '}') {
        c->p++;
        c->depth--;
        return true;
    }
    for (;;) {
        if (!j_parse_string(c, NULL, 0)) return false;
        j_skip_ws(c);
        if (c->p >= c->end || *c->p != ':') return false;
        c->p++;
        if (!j_skip_value(c)) return false;
        j_skip_ws(c);
        if (c->p >= c->end) return false;
        if (*c->p == '}') {
            c->p++;
            c->depth--;
            return true;
        }
        if (*c->p != ',') return false;
        c->p++;
    }
}

static bool j_skip_value(json_cur_t *c) {
    j_skip_ws(c);
    if (c->p >= c->end) return false;
    char ch = *c->p;
    if (ch == '"') return j_parse_string(c, NULL, 0);
    if (ch == '{') return j_skip_object(c);
    if (ch == '[') return j_skip_array(c);
    if (ch == 't' && c->end - c->p >= 4 && memcmp(c->p, "true", 4) == 0) {
        c->p += 4;
        return true;
    }
    if (ch == 'f' && c->end - c->p >= 5 && memcmp(c->p, "false", 5) == 0) {
        c->p += 5;
        return true;
    }
    if (ch == 'n' && c->end - c->p >= 4 && memcmp(c->p, "null", 4) == 0) {
        c->p += 4;
        return true;
    }
    if (ch == '-' || (ch >= '0' && ch <= '9')) {
        if (*c->p == '-') c->p++;
        if (c->p >= c->end || !isdigit((unsigned char)*c->p)) return false;
        while (c->p < c->end && isdigit((unsigned char)*c->p)) c->p++;
        if (c->p < c->end && *c->p == '.') {
            c->p++;
            if (c->p >= c->end || !isdigit((unsigned char)*c->p)) return false;
            while (c->p < c->end && isdigit((unsigned char)*c->p)) c->p++;
        }
        if (c->p < c->end && (*c->p == 'e' || *c->p == 'E')) {
            c->p++;
            if (c->p < c->end && (*c->p == '+' || *c->p == '-')) c->p++;
            if (c->p >= c->end || !isdigit((unsigned char)*c->p)) return false;
            while (c->p < c->end && isdigit((unsigned char)*c->p)) c->p++;
        }
        return true;
    }
    return false;
}

static void add_unique_media(ipc_native_msg_t *out, const char *url) {
    if (!ytdlp_is_valid_url(url)) return;
    if (out->media_count >= KDOWN_MAX_EXTRA_MEDIA) return;
    for (size_t i = 0; i < out->media_count; i++) {
        if (strcmp(out->media[i], url) == 0) return;
    }
    snprintf(out->media[out->media_count], KDOWN_MAX_URL, "%s", url);
    out->media_count++;
}

static bool j_parse_media_array(json_cur_t *c, ipc_native_msg_t *out) {
    j_skip_ws(c);
    if (c->p >= c->end) return false;
    if (*c->p == 'n' && c->end - c->p >= 4 && memcmp(c->p, "null", 4) == 0) {
        c->p += 4;
        return true;
    }
    if (*c->p != '[') return j_skip_value(c);
    c->p++;
    j_skip_ws(c);
    if (c->p < c->end && *c->p == ']') {
        c->p++;
        return true;
    }
    for (;;) {
        j_skip_ws(c);
        if (c->p >= c->end) return false;
        if (*c->p == '"') {
            char murl[KDOWN_MAX_URL];
            if (!j_parse_string(c, murl, sizeof(murl))) return false;
            add_unique_media(out, murl);
        } else {
            if (!j_skip_value(c)) return false;
        }
        j_skip_ws(c);
        if (c->p >= c->end) return false;
        if (*c->p == ']') {
            c->p++;
            return true;
        }
        if (*c->p != ',') return false;
        c->p++;
    }
}

bool ipc_parse_native_json(const char *json, size_t len, ipc_native_msg_t *out) {
    if (!json || !out || len == 0 || len > IPC_NATIVE_MAX_FRAME) return false;
    memset(out, 0, sizeof(*out));

    json_cur_t c = { .p = json, .end = json + len, .depth = 0 };
    j_skip_ws(&c);
    if (c.p >= c.end || *c.p != '{') return false;
    c.p++;
    j_skip_ws(&c);
    if (c.p < c.end && *c.p == '}') {
        c.p++;
        return false; /* Empty object has no url */
    }

    for (;;) {
        char key[64];
        if (!j_parse_string(&c, key, sizeof(key))) return false;
        j_skip_ws(&c);
        if (c.p >= c.end || *c.p != ':') return false;
        c.p++;
        j_skip_ws(&c);

        if (strcmp(key, "url") == 0 && c.p < c.end && *c.p == '"') {
            if (!j_parse_string(&c, out->url, sizeof(out->url))) return false;
        } else if (strcmp(key, "title") == 0 && c.p < c.end && *c.p == '"') {
            if (!j_parse_string(&c, out->title, sizeof(out->title))) return false;
        } else if (strcmp(key, "filename") == 0 && c.p < c.end && *c.p == '"') {
            if (!j_parse_string(&c, out->filename, sizeof(out->filename))) return false;
        } else if (strcmp(key, "kind") == 0 && c.p < c.end && *c.p == '"') {
            if (!j_parse_string(&c, out->kind, sizeof(out->kind))) return false;
        } else if (strcmp(key, "media") == 0) {
            if (!j_parse_media_array(&c, out)) return false;
        } else {
            if (!j_skip_value(&c)) return false;
        }

        j_skip_ws(&c);
        if (c.p >= c.end) return false;
        if (*c.p == '}') {
            c.p++;
            break;
        }
        if (*c.p != ',') return false;
        c.p++;
    }

    /* Deduplicate primary url from media[] */
    if (out->url[0]) {
        size_t w = 0;
        for (size_t i = 0; i < out->media_count; i++) {
            if (strcmp(out->media[i], out->url) != 0) {
                if (w != i) {
                    memcpy(out->media[w], out->media[i], KDOWN_MAX_URL);
                }
                w++;
            }
        }
        out->media_count = w;
    }

    return ytdlp_is_valid_url(out->url);
}

/* ---- Wire line protocol: ADD\t<url>\t<title>[\t<media>...] and RAISE ---- */

static size_t append_sanitized(char *buf, size_t cap, size_t pos, const char *s) {
    if (!s) return pos;
    for (; *s && pos + 2 < cap; s++) {
        unsigned char ch = (unsigned char)*s;
        if (ch == '\t' || ch == '\r' || ch == '\n') {
            buf[pos++] = ' ';
        } else if (ch >= 0x20 && ch != 0x7f) {
            buf[pos++] = (char)ch;
        }
    }
    return pos;
}

bool ipc_format_add_cmd(const ipc_native_msg_t *msg, char *buf, size_t cap,
                        size_t *out_len) {
    if (!msg || !buf || cap < 24 || !ytdlp_is_valid_url(msg->url)) return false;
    const char *kind = msg->kind[0] ? msg->kind : "auto";
    size_t pos = 0;
    memcpy(buf, "ADD2\t", 5);
    pos = 5;
    pos = append_sanitized(buf, cap, pos, kind);
    if (pos + 2 >= cap) return false;
    buf[pos++] = '\t';
    pos = append_sanitized(buf, cap, pos, msg->url);
    if (pos + 2 >= cap) return false;
    buf[pos++] = '\t';
    pos = append_sanitized(buf, cap, pos, msg->filename);
    if (pos + 2 >= cap) return false;
    buf[pos++] = '\t';
    pos = append_sanitized(buf, cap, pos, msg->title);

    for (size_t i = 0; i < msg->media_count; i++) {
        if (!ytdlp_is_valid_url(msg->media[i])) continue;
        size_t need = strlen(msg->media[i]) + 2;
        if (pos + need >= cap) break;
        buf[pos++] = '\t';
        pos = append_sanitized(buf, cap, pos, msg->media[i]);
    }
    if (pos + 2 > cap) return false;
    buf[pos++] = '\n';
    buf[pos] = '\0';
    if (out_len) *out_len = pos;
    return true;
}

bool ipc_parse_line(const char *line, bool *is_raise, ipc_native_msg_t *out_add) {
    if (is_raise) *is_raise = false;
    if (!line || !*line) return false;

    size_t len = strlen(line);
    while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r')) len--;
    if (len == 0) return false;

    if (len == 5 && memcmp(line, "RAISE", 5) == 0) {
        if (is_raise) *is_raise = true;
        return true;
    }

    if (len > 5 && memcmp(line, "ADD2\t", 5) == 0) {
        if (!out_add) return true;
        memset(out_add, 0, sizeof(*out_add));
        const char *p = line + 5;
        const char *end = line + len;
        int field = 0;

        while (p <= end) {
            const char *tab = memchr(p, '\t', (size_t)(end - p));
            size_t flen = tab ? (size_t)(tab - p) : (size_t)(end - p);

            if (field == 0) {
                size_t clen = flen < sizeof(out_add->kind) - 1
                              ? flen : sizeof(out_add->kind) - 1;
                memcpy(out_add->kind, p, clen);
                out_add->kind[clen] = '\0';
            } else if (field == 1) {
                if (flen >= sizeof(out_add->url)) return false;
                memcpy(out_add->url, p, flen);
                out_add->url[flen] = '\0';
            } else if (field == 2) {
                size_t clen = flen < sizeof(out_add->filename) - 1
                              ? flen : sizeof(out_add->filename) - 1;
                memcpy(out_add->filename, p, clen);
                out_add->filename[clen] = '\0';
            } else if (field == 3) {
                size_t clen = flen < sizeof(out_add->title) - 1
                              ? flen : sizeof(out_add->title) - 1;
                memcpy(out_add->title, p, clen);
                out_add->title[clen] = '\0';
            } else if (out_add->media_count < KDOWN_MAX_EXTRA_MEDIA &&
                       flen > 0 && flen < KDOWN_MAX_URL) {
                char murl[KDOWN_MAX_URL];
                memcpy(murl, p, flen);
                murl[flen] = '\0';
                if (strcmp(murl, out_add->url) != 0) {
                    add_unique_media(out_add, murl);
                }
            }

            field++;
            if (!tab) break;
            p = tab + 1;
        }
        return ytdlp_is_valid_url(out_add->url);
    }

    if (len > 4 && memcmp(line, "ADD\t", 4) == 0) {
        if (!out_add) return true;
        memset(out_add, 0, sizeof(*out_add));
        const char *p = line + 4;
        const char *end = line + len;
        int field = 0;

        while (p <= end) {
            const char *tab = memchr(p, '\t', (size_t)(end - p));
            size_t flen = tab ? (size_t)(tab - p) : (size_t)(end - p);

            if (field == 0) {
                if (flen >= sizeof(out_add->url)) return false;
                memcpy(out_add->url, p, flen);
                out_add->url[flen] = '\0';
            } else if (field == 1) {
                size_t clen = flen < sizeof(out_add->title) - 1
                              ? flen : sizeof(out_add->title) - 1;
                memcpy(out_add->title, p, clen);
                out_add->title[clen] = '\0';
            } else if (out_add->media_count < KDOWN_MAX_EXTRA_MEDIA &&
                       flen > 0 && flen < KDOWN_MAX_URL) {
                char murl[KDOWN_MAX_URL];
                memcpy(murl, p, flen);
                murl[flen] = '\0';
                if (strcmp(murl, out_add->url) != 0) {
                    add_unique_media(out_add, murl);
                }
            }

            field++;
            if (!tab) break;
            p = tab + 1;
        }
        return ytdlp_is_valid_url(out_add->url);
    }

    return false;
}

/* ---- Native Messaging 4-byte framing ---- */

static bool read_exact(int fd, void *buf, size_t n) {
    uint8_t *p = (uint8_t *)buf;
    size_t got = 0;
    while (got < n) {
        ssize_t r = read(fd, p + got, n - got);
        if (r == 0) return false;
        if (r < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        got += (size_t)r;
    }
    return true;
}

static bool write_exact(int fd, const void *buf, size_t n) {
    const uint8_t *p = (const uint8_t *)buf;
    size_t sent = 0;
    while (sent < n) {
        ssize_t w = write(fd, p + sent, n - sent);
        if (w < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        sent += (size_t)w;
    }
    return true;
}

bool ipc_read_native_frame(int fd, char **out_buf, size_t *out_len) {
    if (fd < 0 || !out_buf || !out_len) return false;
    *out_buf = NULL;
    *out_len = 0;

    uint32_t len = 0;
    if (!read_exact(fd, &len, sizeof(len))) return false;
    if (len == 0 || len > IPC_NATIVE_MAX_FRAME) return false;

    char *buf = malloc((size_t)len + 1);
    if (!buf) return false;
    if (!read_exact(fd, buf, (size_t)len)) {
        free(buf);
        return false;
    }
    buf[len] = '\0';
    *out_buf = buf;
    *out_len = (size_t)len;
    return true;
}

bool ipc_write_native_frame(int fd, const char *json, size_t len) {
    if (fd < 0 || !json || len == 0 || len > IPC_NATIVE_MAX_FRAME) return false;
    uint32_t hdr = (uint32_t)len;
    if (!write_exact(fd, &hdr, sizeof(hdr))) return false;
    return write_exact(fd, json, len);
}

/* ---- Non-blocking Unix Domain Socket Server ---- */

void ipc_server_reset(ipc_server_t *srv) {
    if (!srv) return;
    memset(srv, 0, sizeof(*srv));
    srv->listen_fd = -1;
    for (int i = 0; i < IPC_MAX_CLIENTS; i++) {
        srv->clients[i].fd = -1;
    }
}

static bool fill_sockaddr(struct sockaddr_un *sa, const char *path) {
    memset(sa, 0, sizeof(*sa));
    sa->sun_family = AF_UNIX;
    size_t len = strlen(path);
    if (len == 0 || len >= sizeof(sa->sun_path)) return false;
    memcpy(sa->sun_path, path, len + 1);
    return true;
}

bool ipc_server_init(ipc_server_t *srv, const char *path_override) {
    if (!srv) return false;
    ipc_server_reset(srv);

    if (path_override && *path_override) {
        snprintf(srv->sock_path, sizeof(srv->sock_path), "%s", path_override);
    } else if (!ipc_socket_path(srv->sock_path, sizeof(srv->sock_path))) {
        return false;
    }

    struct sockaddr_un sa;
    if (!fill_sockaddr(&sa, srv->sock_path)) return false;

    /* Probe if another live kdown instance already owns the socket */
    int probe = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (probe >= 0) {
        if (connect(probe, (struct sockaddr *)&sa, sizeof(sa)) == 0) {
            close(probe);
            return false; /* Another instance is already running */
        }
        close(probe);
    }
    unlink(srv->sock_path);

    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (fd < 0) return false;

    mode_t old_mask = umask(0077);
    int brc = bind(fd, (struct sockaddr *)&sa, sizeof(sa));
    umask(old_mask);
    if (brc != 0) {
        close(fd);
        return false;
    }
    chmod(srv->sock_path, 0600);

    if (listen(fd, 8) != 0) {
        close(fd);
        unlink(srv->sock_path);
        return false;
    }

    srv->listen_fd = fd;
    return true;
}

void ipc_server_close(ipc_server_t *srv) {
    if (!srv) return;
    for (int i = 0; i < IPC_MAX_CLIENTS; i++) {
        if (srv->clients[i].fd >= 0) {
            close(srv->clients[i].fd);
            srv->clients[i].fd = -1;
            srv->clients[i].len = 0;
        }
    }
    if (srv->listen_fd >= 0) {
        close(srv->listen_fd);
        srv->listen_fd = -1;
        if (srv->sock_path[0]) {
            unlink(srv->sock_path);
        }
    }
}

void ipc_server_accept(ipc_server_t *srv) {
    if (!srv || srv->listen_fd < 0) return;
    for (;;) {
        int cfd = accept4(srv->listen_fd, NULL, NULL, SOCK_NONBLOCK | SOCK_CLOEXEC);
        if (cfd < 0) {
            if (errno == EINTR) continue;
            break;
        }
        int slot = -1;
        for (int i = 0; i < IPC_MAX_CLIENTS; i++) {
            if (srv->clients[i].fd < 0) {
                slot = i;
                break;
            }
        }
        if (slot < 0) {
            close(cfd);
        } else {
            srv->clients[slot].fd = cfd;
            srv->clients[slot].len = 0;
        }
    }
}

void ipc_server_read_client(ipc_server_t *srv, int slot, ipc_line_cb cb, void *user) {
    if (!srv || slot < 0 || slot >= IPC_MAX_CLIENTS) return;
    ipc_client_t *cl = &srv->clients[slot];
    if (cl->fd < 0) return;

    bool close_client = false;
    for (;;) {
        size_t avail = sizeof(cl->buf) - 1 - cl->len;
        if (avail == 0) {
            /* Line exceeded buffer cap -> drop client safely */
            close_client = true;
            break;
        }
        ssize_t n = read(cl->fd, cl->buf + cl->len, avail);
        if (n > 0) {
            cl->len += (size_t)n;
            cl->buf[cl->len] = '\0';

            /* Dispatch every complete '\n'-terminated line */
            char *start = cl->buf;
            char *nl;
            while ((nl = memchr(start, '\n', (size_t)(cl->buf + cl->len - start))) != NULL) {
                *nl = '\0';
                if (cb && *start) cb(start, user);
                start = nl + 1;
            }
            size_t rem = (size_t)(cl->buf + cl->len - start);
            if (start != cl->buf && rem > 0) {
                memmove(cl->buf, start, rem);
            }
            cl->len = rem;
            cl->buf[cl->len] = '\0';
        } else if (n == 0) {
            /* EOF: flush any trailing unterminated line */
            if (cl->len > 0) {
                cl->buf[cl->len] = '\0';
                if (cb) cb(cl->buf, user);
                cl->len = 0;
            }
            close_client = true;
            break;
        } else {
            if (errno == EINTR) continue;
            if (errno == EAGAIN || errno == EWOULDBLOCK) break;
            close_client = true;
            break;
        }
    }

    if (close_client) {
        close(cl->fd);
        cl->fd = -1;
        cl->len = 0;
    }
}

/* ---- Client Send & Auto-Launch ---- */

bool ipc_send_line(const char *sock_path, const char *line, size_t len) {
    if (!sock_path || !*sock_path || !line || len == 0) return false;
    struct sockaddr_un sa;
    if (!fill_sockaddr(&sa, sock_path)) return false;

    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return false;

    if (connect(fd, (struct sockaddr *)&sa, sizeof(sa)) != 0) {
        close(fd);
        return false;
    }
    bool ok = write_exact(fd, line, len);
    close(fd);
    return ok;
}

bool ipc_launch_and_send(const char *sock_path, const char *line, size_t len) {
    if (ipc_send_line(sock_path, line, len)) return true;

    /* Spawn detached GUI kdown instance */
    char self_exe[KDOWN_MAX_PATH];
    ssize_t slen = readlink("/proc/self/exe", self_exe, sizeof(self_exe) - 1);
    if (slen > 0) {
        self_exe[slen] = '\0';
    } else {
        snprintf(self_exe, sizeof(self_exe), "kdown");
    }

    pid_t pid = fork();
    if (pid < 0) return false;
    if (pid == 0) {
        setsid();
        signal(SIGCHLD, SIG_DFL);
        signal(SIGPIPE, SIG_DFL);

        int devnull = open("/dev/null", O_RDWR);
        if (devnull >= 0) {
            dup2(devnull, STDIN_FILENO);
            dup2(devnull, STDOUT_FILENO);
            dup2(devnull, STDERR_FILENO);
            if (devnull > STDERR_FILENO) close(devnull);
        }

        /* Pass argv[0] = "kdown" so kdown-native-host symlink doesn't re-enter native-msg mode! */
        char *argv[] = { "kdown", NULL };
        execv(self_exe, argv);
        execvp("kdown", argv);
        _exit(127);
    }

    /* Retry connect up to 2.0 seconds (80 x 25 ms) */
    struct timespec ts = { .tv_sec = 0, .tv_nsec = 25000000L };
    for (int i = 0; i < 80; i++) {
        nanosleep(&ts, NULL);
        if (ipc_send_line(sock_path, line, len)) return true;
    }
    return false;
}
