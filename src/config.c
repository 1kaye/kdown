#include "config.h"

#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#define MAX_CFG_BYTES (64u * 1024u)

const char *kdown_quality_label(kdown_quality_t q) {
    switch (q) {
        case QUAL_BEST:  return "Best";
        case QUAL_1080P: return "1080p";
        case QUAL_720P:  return "720p";
        case QUAL_480P:  return "480p";
        case QUAL_AUDIO: return "Audio";
        default:         return "Best";
    }
}

const char *kdown_quality_key(kdown_quality_t q) {
    switch (q) {
        case QUAL_BEST:  return "best";
        case QUAL_1080P: return "1080p";
        case QUAL_720P:  return "720p";
        case QUAL_480P:  return "480p";
        case QUAL_AUDIO: return "audio";
        default:         return "best";
    }
}

bool kdown_quality_parse(const char *s, kdown_quality_t *out) {
    if (!s || !*s || !out) return false;
    if (strcasecmp(s, "best") == 0)  { *out = QUAL_BEST;  return true; }
    if (strcasecmp(s, "1080p") == 0 || strcmp(s, "1080") == 0) { *out = QUAL_1080P; return true; }
    if (strcasecmp(s, "720p") == 0  || strcmp(s, "720") == 0)  { *out = QUAL_720P;  return true; }
    if (strcasecmp(s, "480p") == 0  || strcmp(s, "480") == 0)  { *out = QUAL_480P;  return true; }
    if (strcasecmp(s, "audio") == 0 || strcasecmp(s, "mp3") == 0) { *out = QUAL_AUDIO; return true; }
    return false;
}

const char *kdown_dl_status_label(kdown_dl_status_t st) {
    switch (st) {
        case DL_QUEUED:    return "Queued";
        case DL_RUNNING:   return "Downloading";
        case DL_DONE:      return "Done";
        case DL_ERROR:     return "Error";
        case DL_CANCELLED: return "Cancelled";
        default:           return "Unknown";
    }
}

void config_expand_tilde(const char *in, char *out, size_t cap) {
    if (!out || cap == 0) return;
    if (!in || !*in) {
        out[0] = '\0';
        return;
    }
    if (in[0] == '~' && (in[1] == '\0' || in[1] == '/')) {
        const char *home = getenv("HOME");
        if (home && *home) {
            snprintf(out, cap, "%s%s", home, in + 1);
            return;
        }
    }
    snprintf(out, cap, "%s", in);
}

void config_default(kdown_config_t *cfg) {
    if (!cfg) return;
    memset(cfg, 0, sizeof(*cfg));
    const char *home = getenv("HOME");
    if (home && *home) {
        snprintf(cfg->download_dir, sizeof(cfg->download_dir), "%s/Downloads", home);
    } else {
        snprintf(cfg->download_dir, sizeof(cfg->download_dir), ".");
    }
    cfg->default_quality = QUAL_BEST;
    cfg->max_concurrent = 2;
    cfg->file_dialog = true;
}

bool config_user_path(char *buf, size_t cap) {
    if (!buf || cap == 0) return false;
    const char *xdg = getenv("XDG_CONFIG_HOME");
    if (xdg && *xdg) {
        int n = snprintf(buf, cap, "%s/kdown/config.toml", xdg);
        return n > 0 && (size_t)n < cap;
    }
    const char *home = getenv("HOME");
    if (home && *home) {
        int n = snprintf(buf, cap, "%s/.config/kdown/config.toml", home);
        return n > 0 && (size_t)n < cap;
    }
    return false;
}

bool config_mkdir_p(const char *dir) {
    if (!dir || !*dir) return false;
    char tmp[KDOWN_MAX_PATH];
    size_t len = strlen(dir);
    if (len >= sizeof(tmp)) return false;
    memcpy(tmp, dir, len + 1);

    /* Strip trailing slashes except root "/" */
    while (len > 1 && tmp[len - 1] == '/') {
        tmp[--len] = '\0';
    }

    for (char *p = tmp + 1; *p; p++) {
        if (*p == '/') {
            *p = '\0';
            if (mkdir(tmp, 0755) != 0 && errno != EEXIST) {
                return false;
            }
            *p = '/';
        }
    }
    if (mkdir(tmp, 0755) != 0 && errno != EEXIST) {
        return false;
    }
    struct stat st;
    return stat(tmp, &st) == 0 && S_ISDIR(st.st_mode);
}

static bool ensure_parent_dir(const char *file_path) {
    if (!file_path || !*file_path) return false;
    const char *slash = strrchr(file_path, '/');
    if (!slash || slash == file_path) return true;
    size_t dlen = (size_t)(slash - file_path);
    if (dlen >= KDOWN_MAX_PATH) return false;
    char dir[KDOWN_MAX_PATH];
    memcpy(dir, file_path, dlen);
    dir[dlen] = '\0';
    return config_mkdir_p(dir);
}

bool config_bootstrap(const char *dst_path, const char *sys_path) {
    if (!dst_path || !*dst_path || !sys_path || !*sys_path) return false;
    if (!ensure_parent_dir(dst_path)) return false;

    FILE *dst = fopen(dst_path, "wx");
    if (!dst) {
        /* EEXIST means user config already exists — not an error */
        return errno == EEXIST;
    }
    FILE *src = fopen(sys_path, "r");
    if (!src) {
        fclose(dst);
        unlink(dst_path);
        return false;
    }

    char buf[4096];
    size_t n;
    bool ok = true;
    while ((n = fread(buf, 1, sizeof(buf), src)) > 0) {
        if (fwrite(buf, 1, n, dst) != n) {
            ok = false;
            break;
        }
    }
    if (ferror(src)) ok = false;
    if (fclose(src) != 0) ok = false;
    if (fclose(dst) != 0) ok = false;
    if (!ok) unlink(dst_path);
    return ok;
}

static char *trim_ws(char *s) {
    while (*s && isspace((unsigned char)*s)) s++;
    size_t len = strlen(s);
    while (len > 0 && isspace((unsigned char)s[len - 1])) {
        s[--len] = '\0';
    }
    return s;
}

/* Strip inline '#' comment outside quotes */
static void strip_comment(char *s) {
    bool in_dq = false, in_sq = false;
    for (size_t i = 0; s[i]; i++) {
        if (s[i] == '\\' && in_dq && s[i + 1]) {
            i++;
            continue;
        }
        if (s[i] == '"' && !in_sq) in_dq = !in_dq;
        else if (s[i] == '\'' && !in_dq) in_sq = !in_sq;
        else if (s[i] == '#' && !in_dq && !in_sq) {
            s[i] = '\0';
            break;
        }
    }
}

static bool unquote_toml_str(const char *val, char *out, size_t cap) {
    if (!val || !out || cap == 0) return false;
    size_t len = strlen(val);
    if (len >= 2 && val[0] == '"' && val[len - 1] == '"') {
        size_t o = 0;
        for (size_t i = 1; i + 1 < len && o + 1 < cap; i++) {
            if (val[i] == '\\' && i + 2 < len) {
                i++;
                switch (val[i]) {
                    case 'n':  out[o++] = '\n'; break;
                    case 't':  out[o++] = '\t'; break;
                    case 'r':  out[o++] = '\r'; break;
                    case '"':  out[o++] = '"';  break;
                    case '\\': out[o++] = '\\'; break;
                    default:   out[o++] = val[i]; break;
                }
            } else {
                out[o++] = val[i];
            }
        }
        out[o] = '\0';
        return true;
    }
    if (len >= 2 && val[0] == '\'' && val[len - 1] == '\'') {
        size_t n = len - 2;
        if (n >= cap) n = cap - 1;
        memcpy(out, val + 1, n);
        out[n] = '\0';
        return true;
    }
    /* Unquoted fallback */
    snprintf(out, cap, "%s", val);
    return true;
}

typedef enum {
    OPT_STR_PATH,
    OPT_QUALITY,
    OPT_INT_CLAMP,
    OPT_BOOL
} opt_type_t;

typedef struct {
    const char *name;
    opt_type_t type;
    size_t offset;
    size_t size;
    int min_v;
    int max_v;
} opt_desc_t;

static const opt_desc_t k_options[] = {
    { "download_dir",    OPT_STR_PATH,  offsetof(kdown_config_t, download_dir),    KDOWN_MAX_PATH, 0, 0 },
    { "default_quality", OPT_QUALITY,   offsetof(kdown_config_t, default_quality), sizeof(kdown_quality_t), 0, 0 },
    { "max_concurrent",  OPT_INT_CLAMP, offsetof(kdown_config_t, max_concurrent),  sizeof(int), 1, 8 },
    { "file_dialog",     OPT_BOOL,      offsetof(kdown_config_t, file_dialog),     sizeof(bool), 0, 0 },
};

static void apply_option(kdown_config_t *cfg, const char *key, const char *val) {
    for (size_t i = 0; i < sizeof(k_options) / sizeof(k_options[0]); i++) {
        const opt_desc_t *d = &k_options[i];
        if (strcmp(key, d->name) != 0) continue;
        char *field = (char *)cfg + d->offset;
        switch (d->type) {
            case OPT_STR_PATH: {
                char unq[KDOWN_MAX_PATH];
                if (unquote_toml_str(val, unq, sizeof(unq)) && unq[0] != '\0') {
                    config_expand_tilde(unq, field, d->size);
                }
                break;
            }
            case OPT_QUALITY: {
                char unq[KDOWN_MAX_STR];
                kdown_quality_t q;
                if (unquote_toml_str(val, unq, sizeof(unq)) && kdown_quality_parse(unq, &q)) {
                    memcpy(field, &q, sizeof(q));
                }
                break;
            }
            case OPT_INT_CLAMP: {
                char *end = NULL;
                errno = 0;
                long v = strtol(val, &end, 10);
                if (end != val && *end == '\0' && errno == 0) {
                    if (v < d->min_v) v = d->min_v;
                    if (v > d->max_v) v = d->max_v;
                    int iv = (int)v;
                    memcpy(field, &iv, sizeof(iv));
                }
                break;
            }
            case OPT_BOOL: {
                bool b;
                if (strcmp(val, "true") == 0 || strcmp(val, "1") == 0) b = true;
                else if (strcmp(val, "false") == 0 || strcmp(val, "0") == 0) b = false;
                else break;
                memcpy(field, &b, sizeof(b));
                break;
            }
        }
        return;
    }
}

bool config_parse_buf(const char *buf, size_t len, kdown_config_t *cfg) {
    if (!buf || !cfg) return false;
    bool in_options = true; /* Accept root-level or [options] keys */

    size_t pos = 0;
    char line[2048];
    while (pos < len) {
        size_t lstart = pos;
        while (pos < len && buf[pos] != '\n') pos++;
        size_t llen = pos - lstart;
        if (pos < len && buf[pos] == '\n') pos++;

        if (llen > 0 && buf[lstart + llen - 1] == '\r') llen--;
        if (llen >= sizeof(line)) llen = sizeof(line) - 1;
        memcpy(line, buf + lstart, llen);
        line[llen] = '\0';

        strip_comment(line);
        char *s = trim_ws(line);
        if (!*s) continue;

        if (s[0] == '[') {
            char *rb = strchr(s, ']');
            if (!rb) continue;
            *rb = '\0';
            char *sec = trim_ws(s + 1);
            in_options = (strcmp(sec, "options") == 0 || strcmp(sec, "kdown") == 0);
            continue;
        }
        if (!in_options) continue;

        char *eq = strchr(s, '=');
        if (!eq) continue;
        *eq = '\0';
        char *key = trim_ws(s);
        char *val = trim_ws(eq + 1);
        if (!*key || !*val) continue;
        apply_option(cfg, key, val);
    }
    return true;
}

bool config_load_file(const char *path, kdown_config_t *cfg) {
    if (!path || !*path || !cfg) return false;
    FILE *f = fopen(path, "r");
    if (!f) return false;

    /* Streaming fread loop so non-seekable paths (<(...)) work cleanly */
    char *buf = malloc(MAX_CFG_BYTES + 1);
    if (!buf) {
        fclose(f);
        return false;
    }
    size_t total = 0;
    while (total < MAX_CFG_BYTES) {
        size_t n = fread(buf + total, 1, MAX_CFG_BYTES - total, f);
        total += n;
        if (n == 0) break;
    }
    bool io_err = ferror(f) != 0;
    fclose(f);
    if (io_err) {
        free(buf);
        return false;
    }
    buf[total] = '\0';

    kdown_config_t tmp = *cfg;
    bool ok = config_parse_buf(buf, total, &tmp);
    free(buf);
    if (ok) *cfg = tmp;
    return ok;
}

static void write_toml_escaped(FILE *f, const char *s) {
    fputc('"', f);
    for (; s && *s; s++) {
        switch (*s) {
            case '\\': fputs("\\\\", f); break;
            case '"':  fputs("\\\"", f); break;
            case '\n': fputs("\\n", f);  break;
            case '\r': fputs("\\r", f);  break;
            case '\t': fputs("\\t", f);  break;
            default:   fputc(*s, f);     break;
        }
    }
    fputc('"', f);
}

bool config_save_file(const char *path, const kdown_config_t *cfg) {
    if (!path || !*path || !cfg) return false;
    if (!ensure_parent_dir(path)) return false;

    char tmp_path[KDOWN_MAX_PATH + 32];
    int n = snprintf(tmp_path, sizeof(tmp_path), "%s.tmp.%ld", path, (long)getpid());
    if (n <= 0 || (size_t)n >= sizeof(tmp_path)) return false;

    FILE *f = fopen(tmp_path, "w");
    if (!f) return false;

    fputs("# kdown configuration\n\n[options]\n", f);
    fputs("download_dir = ", f);
    write_toml_escaped(f, cfg->download_dir);
    fputc('\n', f);
    fprintf(f, "default_quality = \"%s\"\n", kdown_quality_key(cfg->default_quality));
    fprintf(f, "max_concurrent = %d\n", cfg->max_concurrent);
    fprintf(f, "file_dialog = %s\n", cfg->file_dialog ? "true" : "false");

    bool ok = !ferror(f);
    if (fclose(f) != 0) ok = false;
    if (!ok) {
        unlink(tmp_path);
        return false;
    }
    if (rename(tmp_path, path) != 0) {
        unlink(tmp_path);
        return false;
    }
    return true;
}
