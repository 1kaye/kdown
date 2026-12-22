#include "rules.h"
#include "config.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

typedef struct {
    const char *ext;
    kdown_cat_t cat;
} ext_cat_entry_t;

/* Built-in category extension mappings (longest suffix match wins). */
static const ext_cat_entry_t k_builtin_exts[] = {
    /* Documents */
    { "pdf",  CAT_DOCUMENTS },
    { "doc",  CAT_DOCUMENTS },
    { "docx", CAT_DOCUMENTS },
    { "odt",  CAT_DOCUMENTS },
    { "txt",  CAT_DOCUMENTS },
    { "md",   CAT_DOCUMENTS },
    { "rtf",  CAT_DOCUMENTS },
    { "xls",  CAT_DOCUMENTS },
    { "xlsx", CAT_DOCUMENTS },
    { "csv",  CAT_DOCUMENTS },
    { "ppt",  CAT_DOCUMENTS },
    { "pptx", CAT_DOCUMENTS },
    { "epub", CAT_DOCUMENTS },
    { "djvu", CAT_DOCUMENTS },
    { "odp",  CAT_DOCUMENTS },
    { "ods",  CAT_DOCUMENTS },

    /* Video */
    { "mp4",  CAT_VIDEO },
    { "mkv",  CAT_VIDEO },
    { "webm", CAT_VIDEO },
    { "mov",  CAT_VIDEO },
    { "avi",  CAT_VIDEO },
    { "flv",  CAT_VIDEO },
    { "m4v",  CAT_VIDEO },
    { "ts",   CAT_VIDEO },

    /* Audio */
    { "mp3",  CAT_AUDIO },
    { "flac", CAT_AUDIO },
    { "ogg",  CAT_AUDIO },
    { "opus", CAT_AUDIO },
    { "wav",  CAT_AUDIO },
    { "m4a",  CAT_AUDIO },
    { "aac",  CAT_AUDIO },

    /* Images */
    { "png",  CAT_IMAGES },
    { "jpg",  CAT_IMAGES },
    { "jpeg", CAT_IMAGES },
    { "webp", CAT_IMAGES },
    { "gif",  CAT_IMAGES },
    { "svg",  CAT_IMAGES },
    { "avif", CAT_IMAGES },
    { "bmp",  CAT_IMAGES },
    { "tiff", CAT_IMAGES },
    { "ico",  CAT_IMAGES },

    /* Archives (multi-part suffixes included for longest-match) */
    { "tar.gz",  CAT_ARCHIVES },
    { "tar.xz",  CAT_ARCHIVES },
    { "tar.zst", CAT_ARCHIVES },
    { "tar.bz2", CAT_ARCHIVES },
    { "tgz",     CAT_ARCHIVES },
    { "zip",     CAT_ARCHIVES },
    { "tar",     CAT_ARCHIVES },
    { "gz",      CAT_ARCHIVES },
    { "xz",      CAT_ARCHIVES },
    { "zst",     CAT_ARCHIVES },
    { "bz2",     CAT_ARCHIVES },
    { "7z",      CAT_ARCHIVES },
    { "rar",     CAT_ARCHIVES },

    /* Programs & disk images */
    { "pkg.tar.zst", CAT_PROGRAMS },
    { "iso",         CAT_PROGRAMS },
    { "img",         CAT_PROGRAMS },
    { "appimage",    CAT_PROGRAMS },
    { "deb",         CAT_PROGRAMS },
    { "rpm",         CAT_PROGRAMS },
    { "exe",         CAT_PROGRAMS },
    { "msi",         CAT_PROGRAMS },
    { "dmg",         CAT_PROGRAMS },
    { "sh",          CAT_PROGRAMS },
    { "bin",         CAT_PROGRAMS },
    { "flatpak",     CAT_PROGRAMS },
};

/* Extensions that are web pages or streaming manifests, never direct files */
static const char *const k_page_exts[] = {
    "html", "htm", "xhtml", "php", "asp", "aspx", "jsp", "cgi",
    "m3u8", "mpd", "ism", "f4m"
};

/* ---- Label/key/parse helpers declared in kdown.h ---- */

const char *kdown_dl_kind_label(kdown_dl_kind_t kind) {
    return kind == DL_KIND_FILE ? "FILE" : "MEDIA";
}

const char *kdown_cat_label(kdown_cat_t cat) {
    switch (cat) {
        case CAT_DEFAULT:   return "Default";
        case CAT_DOCUMENTS: return "Documents";
        case CAT_VIDEO:     return "Video";
        case CAT_AUDIO:     return "Audio";
        case CAT_IMAGES:    return "Images";
        case CAT_ARCHIVES:  return "Archives";
        case CAT_PROGRAMS:  return "Programs";
        default:            return "Default";
    }
}

const char *kdown_cat_key(kdown_cat_t cat) {
    switch (cat) {
        case CAT_DEFAULT:   return "default";
        case CAT_DOCUMENTS: return "documents";
        case CAT_VIDEO:     return "video";
        case CAT_AUDIO:     return "audio";
        case CAT_IMAGES:    return "images";
        case CAT_ARCHIVES:  return "archives";
        case CAT_PROGRAMS:  return "programs";
        default:            return "default";
    }
}

bool kdown_cat_parse(const char *s, kdown_cat_t *out) {
    if (!s || !*s || !out) return false;
    if (strcasecmp(s, "default") == 0)   { *out = CAT_DEFAULT;   return true; }
    if (strcasecmp(s, "documents") == 0) { *out = CAT_DOCUMENTS; return true; }
    if (strcasecmp(s, "video") == 0)     { *out = CAT_VIDEO;     return true; }
    if (strcasecmp(s, "audio") == 0)     { *out = CAT_AUDIO;     return true; }
    if (strcasecmp(s, "images") == 0)    { *out = CAT_IMAGES;    return true; }
    if (strcasecmp(s, "archives") == 0)  { *out = CAT_ARCHIVES;  return true; }
    if (strcasecmp(s, "programs") == 0)  { *out = CAT_PROGRAMS;  return true; }
    return false;
}

const char *kdown_privacy_label(kdown_privacy_mode_t m) {
    switch (m) {
        case PRIV_TOR:   return "Tor (ISP private)";
        case PRIV_PROXY: return "SOCKS5h Proxy";
        case PRIV_DOH:   return "DoH + HTTPS-only";
        default:         return "Tor (ISP private)";
    }
}

const char *kdown_privacy_key(kdown_privacy_mode_t m) {
    switch (m) {
        case PRIV_TOR:   return "tor";
        case PRIV_PROXY: return "proxy";
        case PRIV_DOH:   return "doh";
        default:         return "tor";
    }
}

bool kdown_privacy_parse(const char *s, kdown_privacy_mode_t *out) {
    if (!s || !*s || !out) return false;
    if (strcasecmp(s, "tor") == 0)   { *out = PRIV_TOR;   return true; }
    if (strcasecmp(s, "proxy") == 0) { *out = PRIV_PROXY; return true; }
    if (strcasecmp(s, "doh") == 0)   { *out = PRIV_DOH;   return true; }
    return false;
}

size_t kdown_settings_row_count(const kdown_state_t *st) {
    if (!st) return SET_ROW_EXT_BASE + 1;
    return (size_t)SET_ROW_EXT_BASE + st->settings.ext_rule_count + 1;
}

/* ---- Default settings ---- */

void rules_default_settings(kdown_settings_t *settings, const char *home) {
    if (!settings) return;
    memset(settings, 0, sizeof(*settings));

    settings->privacy.mode = PRIV_TOR;
    snprintf(settings->privacy.tor_proxy, sizeof(settings->privacy.tor_proxy),
             "socks5h://127.0.0.1:9050");
    settings->privacy.proxy_url[0] = '\0';
    snprintf(settings->privacy.doh_url, sizeof(settings->privacy.doh_url),
             "https://dns.quad9.net/dns-query");
    settings->privacy.https_only = true;
    settings->privacy.strict_privacy = true;

    if (home && *home) {
        snprintf(settings->cat_dirs[CAT_DEFAULT],   KDOWN_MAX_PATH, "%s/Downloads", home);
        snprintf(settings->cat_dirs[CAT_DOCUMENTS], KDOWN_MAX_PATH, "%s/Documents", home);
        snprintf(settings->cat_dirs[CAT_VIDEO],     KDOWN_MAX_PATH, "%s/Videos", home);
        snprintf(settings->cat_dirs[CAT_AUDIO],     KDOWN_MAX_PATH, "%s/Music", home);
        snprintf(settings->cat_dirs[CAT_IMAGES],    KDOWN_MAX_PATH, "%s/Pictures", home);
        snprintf(settings->cat_dirs[CAT_ARCHIVES],  KDOWN_MAX_PATH, "%s/Downloads/Archives", home);
        snprintf(settings->cat_dirs[CAT_PROGRAMS],  KDOWN_MAX_PATH, "%s/Downloads/Programs", home);
    } else {
        for (int i = 0; i < CAT_COUNT; i++) {
            snprintf(settings->cat_dirs[i], KDOWN_MAX_PATH, ".");
        }
    }
}

/* ---- Extension & filename sanitization ---- */

bool rules_normalize_ext(const char *in, char *out, size_t cap) {
    if (!in || !out || cap < 2) return false;
    while (*in && (isspace((unsigned char)*in) || *in == '.')) in++;

    size_t len = strlen(in);
    while (len > 0 && (isspace((unsigned char)in[len - 1]) || in[len - 1] == '.')) {
        len--;
    }
    if (len == 0 || len >= cap) return false;

    bool prev_dot = false;
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)in[i];
        if (c == '.') {
            if (prev_dot) return false; /* Reject ".." */
            prev_dot = true;
            out[i] = '.';
        } else if (isalnum(c) || c == '-' || c == '_') {
            prev_dot = false;
            out[i] = (char)tolower(c);
        } else {
            return false;
        }
    }
    out[len] = '\0';
    return true;
}

void rules_sanitize_filename(const char *in, char *out, size_t cap) {
    if (!out || cap == 0) return;
    if (cap == 1) { out[0] = '\0'; return; }

    if (!in || !*in) {
        snprintf(out, cap, "download.bin");
        return;
    }

    /* Take basename after last '/' or '\\' */
    const char *base = in;
    for (const char *p = in; *p; p++) {
        if (*p == '/' || *p == '\\') {
            base = p + 1;
        }
    }

    /* Skip leading whitespace and leading dots (prevent hidden files or "..") */
    while (*base && (isspace((unsigned char)*base) || *base == '.')) {
        base++;
    }

    size_t w = 0;
    for (const char *p = base; *p && w + 1 < cap; p++) {
        unsigned char c = (unsigned char)*p;
        if (c < 0x20 || c == 0x7f) continue;
        if (c == '/' || c == '\\') {
            out[w++] = '_';
        } else {
            out[w++] = (char)c;
        }
    }

    /* Trim trailing whitespace and trailing dots */
    while (w > 0 && (isspace((unsigned char)out[w - 1]) || out[w - 1] == '.')) {
        w--;
    }
    out[w] = '\0';

    /* Strip any remaining ".." runs defensively */
    char *dd;
    while ((dd = strstr(out, "..")) != NULL) {
        dd[0] = '_';
        dd[1] = '_';
    }

    if (out[0] == '\0' || strcmp(out, ".") == 0 || strcmp(out, "..") == 0) {
        snprintf(out, cap, "download.bin");
    }
}

static int hex_val(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static bool filename_has_ext(const char *name, const char *ext);
static bool is_page_or_manifest_ext(const char *filename);

static bool url_query_image_ext(const char *url, char *out_ext, size_t out_cap) {
    if (!url || !*url) return false;
    const char *q = strchr(url, '?');
    if (!q) return false;
    q++;
    const char *frag = strchr(q, '#');
    const char *qend = frag ? frag : (q + strlen(q));

    const char *p = q;
    while (p < qend) {
        const char *amp = memchr(p, '&', (size_t)(qend - p));
        const char *pend = amp ? amp : qend;
        const char *eq = memchr(p, '=', (size_t)(pend - p));
        if (eq && eq > p && eq + 1 < pend) {
            size_t klen = (size_t)(eq - p);
            const char *val = eq + 1;
            size_t vlen = (size_t)(pend - val);
            bool is_fmt_key =
                (klen == 6 && strncasecmp(p, "format", 6) == 0) ||
                (klen == 2 && strncasecmp(p, "fm", 2) == 0) ||
                (klen == 3 && strncasecmp(p, "ext", 3) == 0);
            if (is_fmt_key && vlen > 0 && vlen < KDOWN_MAX_EXT) {
                char vbuf[KDOWN_MAX_EXT];
                memcpy(vbuf, val, vlen);
                vbuf[vlen] = '\0';
                for (size_t i = 0; i < sizeof(k_builtin_exts) / sizeof(k_builtin_exts[0]); i++) {
                    if (k_builtin_exts[i].cat == CAT_IMAGES &&
                        strcasecmp(vbuf, k_builtin_exts[i].ext) == 0) {
                        if (out_ext && out_cap > 0) {
                            snprintf(out_ext, out_cap, "%s", k_builtin_exts[i].ext);
                        }
                        return true;
                    }
                }
            }
        }
        if (!amp) break;
        p = amp + 1;
    }
    return false;
}

static bool host_is_or_subdomain(const char *host, size_t hlen, const char *domain) {
    size_t dlen = strlen(domain);
    if (hlen == dlen) {
        return strncasecmp(host, domain, dlen) == 0;
    }
    if (hlen > dlen && host[hlen - dlen - 1] == '.') {
        return strncasecmp(host + hlen - dlen, domain, dlen) == 0;
    }
    return false;
}

static bool has_raw_image_ext(const char *name, char *out_ext, size_t out_cap) {
    if (!name || !*name) return false;
    size_t best_len = 0;
    const char *best_ext = NULL;
    kdown_cat_t best_cat = CAT_DEFAULT;
    for (size_t i = 0; i < sizeof(k_builtin_exts) / sizeof(k_builtin_exts[0]); i++) {
        const char *ext = k_builtin_exts[i].ext;
        size_t elen = strlen(ext);
        if (elen > best_len && filename_has_ext(name, ext)) {
            best_len = elen;
            best_ext = ext;
            best_cat = k_builtin_exts[i].cat;
        }
    }
    if (best_cat == CAT_IMAGES && best_ext) {
        if (out_ext && out_cap > 0) {
            snprintf(out_ext, out_cap, "%s", best_ext);
        }
        return true;
    }
    return false;
}

static bool url_path_has_no_filename(const char *url) {
    if (!url || !*url) return true;
    const char *p = strstr(url, "://");
    p = p ? p + 3 : url;
    const char *path = strchr(p, '/');
    if (!path) return true;
    const char *end = path;
    while (*end && *end != '?' && *end != '#') end++;
    while (end > path && end[-1] == '/') end--;
    return end <= path;
}

void rules_filename_from_url(const char *url, char *out, size_t cap) {
    if (!out || cap == 0) return;
    if (!url || !*url) {
        snprintf(out, cap, "download.bin");
        return;
    }

    const char *p = strstr(url, "://");
    if (p) p += 3;
    else p = url;

    const char *path = strchr(p, '/');
    if (!path) {
        snprintf(out, cap, "download.bin");
        return;
    }

    const char *end = path;
    while (*end && *end != '?' && *end != '#') end++;

    while (end > path && end[-1] == '/') end--;
    if (end <= path) {
        snprintf(out, cap, "download.bin");
        return;
    }

    const char *seg = end;
    while (seg > path && seg[-1] != '/') seg--;

    char decoded[KDOWN_MAX_TITLE];
    size_t w = 0;
    for (const char *s = seg; s < end && w + 1 < sizeof(decoded); s++) {
        if (*s == '%' && s + 2 < end) {
            int h1 = hex_val(s[1]);
            int h2 = hex_val(s[2]);
            if (h1 >= 0 && h2 >= 0) {
                unsigned char ch = (unsigned char)((h1 << 4) | h2);
                if (ch >= 0x20 && ch != 0x7f && ch != '/' && ch != '\\') {
                    decoded[w++] = (char)ch;
                }
                s += 2;
                continue;
            }
        }
        decoded[w++] = *s;
    }
    decoded[w] = '\0';

    rules_sanitize_filename(decoded, out, cap);

    if (strcmp(out, "download.bin") != 0 &&
        strchr(out, '.') == NULL &&
        !is_page_or_manifest_ext(out)) {
        char qext[KDOWN_MAX_EXT];
        if (url_query_image_ext(url, qext, sizeof(qext))) {
            size_t cur = strlen(out);
            size_t elen = strlen(qext);
            if (cur + 1 + elen < cap) {
                out[cur] = '.';
                memcpy(out + cur + 1, qext, elen + 1);
            }
        }
    }
}

/* Case-insensitive suffix check: returns true if `name` ends with `.ext`
 * with at least 1 character before the dot. */
static bool filename_has_ext(const char *name, const char *ext) {
    if (!name || !*name || !ext || !*ext) return false;
    size_t nlen = strlen(name);
    size_t elen = strlen(ext);
    if (nlen <= elen + 1) return false;
    if (name[nlen - elen - 1] != '.') return false;
    return strcasecmp(name + nlen - elen, ext) == 0;
}

void rules_split_filename_ext(const kdown_settings_t *settings, const char *filename,
                              char *out_stem, size_t stem_cap,
                              char *out_ext, size_t ext_cap) {
    if (out_stem && stem_cap > 0) out_stem[0] = '\0';
    if (out_ext && ext_cap > 0) out_ext[0] = '\0';
    if (!filename || !*filename) return;

    size_t nlen = strlen(filename);
    size_t ext_len = 0; /* length without leading dot */

    /* 1. Longest matching custom extension rule */
    if (settings) {
        for (size_t i = 0; i < settings->ext_rule_count; i++) {
            const char *e = settings->ext_rules[i].ext;
            size_t el = strlen(e);
            if (el > ext_len && filename_has_ext(filename, e)) {
                ext_len = el;
            }
        }
    }

    /* 2. Longest matching built-in extension (captures .tar.gz, .pkg.tar.zst, etc.) */
    for (size_t i = 0; i < sizeof(k_builtin_exts) / sizeof(k_builtin_exts[0]); i++) {
        const char *e = k_builtin_exts[i].ext;
        size_t el = strlen(e);
        if (el > ext_len && filename_has_ext(filename, e)) {
            ext_len = el;
        }
    }

    /* 3. Generic single extension: last '.' after index 0 with 1..15 ASCII alnum chars */
    if (ext_len == 0) {
        const char *dot = strrchr(filename, '.');
        if (dot && dot > filename) {
            size_t tail = (size_t)((filename + nlen) - (dot + 1));
            if (tail >= 1 && tail <= 15) {
                bool valid = true;
                for (size_t i = 0; i < tail; i++) {
                    unsigned char ch = (unsigned char)dot[1 + i];
                    if (!isalnum(ch)) {
                        valid = false;
                        break;
                    }
                }
                if (valid) ext_len = tail;
            }
        }
    }

    if (ext_len > 0 && nlen > ext_len + 1) {
        size_t stem_len = nlen - ext_len - 1;
        if (out_stem && stem_cap > 0) {
            snprintf(out_stem, stem_cap, "%.*s", (int)stem_len, filename);
        }
        if (out_ext && ext_cap > 0) {
            snprintf(out_ext, ext_cap, "%s", filename + stem_len);
        }
    } else {
        if (out_stem && stem_cap > 0) {
            snprintf(out_stem, stem_cap, "%s", filename);
        }
    }
}

kdown_cat_t rules_match_builtin_cat(const char *filename) {
    if (!filename || !*filename) return CAT_DEFAULT;
    size_t best_len = 0;
    kdown_cat_t best_cat = CAT_DEFAULT;

    for (size_t i = 0; i < sizeof(k_builtin_exts) / sizeof(k_builtin_exts[0]); i++) {
        const char *ext = k_builtin_exts[i].ext;
        size_t elen = strlen(ext);
        if (elen > best_len && filename_has_ext(filename, ext)) {
            best_len = elen;
            best_cat = k_builtin_exts[i].cat;
        }
    }
    return best_cat;
}

static bool is_page_or_manifest_ext(const char *filename) {
    if (!filename || !*filename) return false;
    for (size_t i = 0; i < sizeof(k_page_exts) / sizeof(k_page_exts[0]); i++) {
        if (filename_has_ext(filename, k_page_exts[i])) return true;
    }
    return false;
}

bool rules_is_image_ref(const char *filename, const char *url,
                        char *out_ext, size_t out_ext_cap) {
    if (out_ext && out_ext_cap > 0) out_ext[0] = '\0';

    if (filename && *filename) {
        char safe[KDOWN_MAX_TITLE];
        rules_sanitize_filename(filename, safe, sizeof(safe));
        if (has_raw_image_ext(safe, out_ext, out_ext_cap)) return true;
        if (is_page_or_manifest_ext(safe) || rules_match_builtin_cat(safe) != CAT_DEFAULT) {
            return false;
        }
    }

    if (url && *url) {
        if (url_path_has_no_filename(url)) return false;
        char uname[KDOWN_MAX_TITLE];
        rules_filename_from_url(url, uname, sizeof(uname));
        if (has_raw_image_ext(uname, out_ext, out_ext_cap)) return true;
        if (is_page_or_manifest_ext(uname) || rules_match_builtin_cat(uname) != CAT_DEFAULT) {
            return false;
        }
        if (url_query_image_ext(url, out_ext, out_ext_cap)) return true;
    }
    return false;
}

bool rules_is_gif_url(const char *url) {
    if (!url || !*url) return false;

    const char *p = strstr(url, "://");
    p = p ? p + 3 : url;

    const char *host_end = p;
    while (*host_end && *host_end != '/' && *host_end != '?' && *host_end != '#') {
        host_end++;
    }
    const char *at = memchr(p, '@', (size_t)(host_end - p));
    const char *host = at ? at + 1 : p;
    const char *port_sep = host;
    if (*host == '[') {
        const char *rb = memchr(host, ']', (size_t)(host_end - host));
        port_sep = rb ? rb + 1 : host_end;
    } else {
        const char *col = memchr(host, ':', (size_t)(host_end - host));
        port_sep = col ? col : host_end;
    }
    size_t hlen = (size_t)(port_sep - host);

    if (hlen > 0) {
        if (host_is_or_subdomain(host, hlen, "tenor.com") ||
            host_is_or_subdomain(host, hlen, "giphy.com") ||
            host_is_or_subdomain(host, hlen, "gfycat.com")) {
            return true;
        }
        if (host_is_or_subdomain(host, hlen, "twimg.com") && *host_end == '/') {
            const char *q = strchr(host_end, '?');
            const char *frag = strchr(host_end, '#');
            const char *pend = q ? q : (frag ? frag : host_end + strlen(host_end));
            if (frag && frag < pend) pend = frag;
            size_t plen = (size_t)(pend - host_end);
            const char *needle = "/tweet_video/";
            size_t nlen = 13;
            for (size_t i = 0; i + nlen <= plen; i++) {
                if (strncasecmp(host_end + i, needle, nlen) == 0) {
                    return true;
                }
            }
        }
    }

    if (!url_path_has_no_filename(url)) {
        char uname[KDOWN_MAX_TITLE];
        rules_filename_from_url(url, uname, sizeof(uname));
        if (filename_has_ext(uname, "gif") || filename_has_ext(uname, "gifv")) {
            return true;
        }
        if (!is_page_or_manifest_ext(uname) && rules_match_builtin_cat(uname) == CAT_DEFAULT) {
            char qext[KDOWN_MAX_EXT];
            if (url_query_image_ext(url, qext, sizeof(qext)) &&
                strcmp(qext, "gif") == 0) {
                return true;
            }
        }
    }
    return false;
}

kdown_dl_kind_t rules_detect_kind(const kdown_settings_t *settings,
                                  const char *url, const char *filename,
                                  const char *kind_hint) {
    if (kind_hint && *kind_hint) {
        if (strcasecmp(kind_hint, "file") == 0) return DL_KIND_FILE;
    }

    if (rules_is_image_ref(filename, url, NULL, 0)) {
        return DL_KIND_FILE;
    }

    if (kind_hint && *kind_hint) {
        if (strcasecmp(kind_hint, "media") == 0) return DL_KIND_MEDIA;
    }

    char name[KDOWN_MAX_TITLE];
    if (filename && *filename) {
        rules_sanitize_filename(filename, name, sizeof(name));
    } else if (url && *url) {
        rules_filename_from_url(url, name, sizeof(name));
        if (strcmp(name, "download.bin") == 0) {
            if (!strstr(url, "download.bin")) {
                return DL_KIND_MEDIA;
            }
        }
    } else {
        return DL_KIND_MEDIA;
    }

    if (is_page_or_manifest_ext(name)) {
        return DL_KIND_MEDIA;
    }

    if (settings) {
        for (size_t i = 0; i < settings->ext_rule_count; i++) {
            if (filename_has_ext(name, settings->ext_rules[i].ext)) {
                return DL_KIND_FILE;
            }
        }
    }

    if (rules_match_builtin_cat(name) != CAT_DEFAULT) {
        return DL_KIND_FILE;
    }

    return DL_KIND_MEDIA;
}

static bool match_custom_ext_rule(const kdown_settings_t *settings, const char *name,
                                  char *out_dir, size_t out_dir_cap,
                                  char *out_label, size_t out_label_cap) {
    if (!settings || !name || !*name) return false;
    size_t best_len = 0;
    const kdown_ext_rule_t *best_rule = NULL;
    for (size_t i = 0; i < settings->ext_rule_count; i++) {
        const kdown_ext_rule_t *r = &settings->ext_rules[i];
        if (!r->ext[0] || !r->dir[0]) continue;
        size_t elen = strlen(r->ext);
        if (elen > best_len && filename_has_ext(name, r->ext)) {
            best_len = elen;
            best_rule = r;
        }
    }
    if (!best_rule) return false;
    if (out_dir && out_dir_cap > 0) snprintf(out_dir, out_dir_cap, "%s", best_rule->dir);
    if (out_label && out_label_cap > 0) {
        snprintf(out_label, out_label_cap, ".%s rule", best_rule->ext);
    }
    return true;
}

void rules_resolve_dir(const kdown_settings_t *settings,
                       kdown_dl_kind_t kind, kdown_quality_t quality,
                       const char *filename, const char *url,
                       char *out_dir, size_t out_dir_cap,
                       char *out_label, size_t out_label_cap) {
    const char *fallback = (settings && settings->cat_dirs[CAT_DEFAULT][0])
                           ? settings->cat_dirs[CAT_DEFAULT] : ".";

    char name[KDOWN_MAX_TITLE];
    if (filename && *filename) {
        rules_sanitize_filename(filename, name, sizeof(name));
    } else {
        rules_filename_from_url(url, name, sizeof(name));
    }

    if (kind == DL_KIND_MEDIA) {
        char img_ext[KDOWN_MAX_EXT];
        bool is_img = rules_is_image_ref(filename, url, img_ext, sizeof(img_ext));
        bool is_gif = rules_is_gif_url(url);
        if (is_img || is_gif) {
            if (match_custom_ext_rule(settings, name, out_dir, out_dir_cap,
                                      out_label, out_label_cap)) {
                return;
            }
            if (is_img && img_ext[0]) {
                char synth[KDOWN_MAX_EXT + 8];
                snprintf(synth, sizeof(synth), "image.%s", img_ext);
                if (match_custom_ext_rule(settings, synth, out_dir, out_dir_cap,
                                          out_label, out_label_cap)) {
                    return;
                }
            } else if (is_gif) {
                if (match_custom_ext_rule(settings, "image.gif", out_dir, out_dir_cap,
                                          out_label, out_label_cap)) {
                    return;
                }
            }
            const char *dir = (settings && settings->cat_dirs[CAT_IMAGES][0])
                              ? settings->cat_dirs[CAT_IMAGES] : fallback;
            if (out_dir && out_dir_cap > 0) snprintf(out_dir, out_dir_cap, "%s", dir);
            if (out_label && out_label_cap > 0) {
                snprintf(out_label, out_label_cap, "%s", kdown_cat_label(CAT_IMAGES));
            }
            return;
        }
        kdown_cat_t cat = (quality == QUAL_AUDIO) ? CAT_AUDIO : CAT_VIDEO;
        const char *dir = (settings && settings->cat_dirs[cat][0])
                          ? settings->cat_dirs[cat] : fallback;
        if (out_dir && out_dir_cap > 0) snprintf(out_dir, out_dir_cap, "%s", dir);
        if (out_label && out_label_cap > 0) {
            snprintf(out_label, out_label_cap, "%s", kdown_cat_label(cat));
        }
        return;
    }

    if (match_custom_ext_rule(settings, name, out_dir, out_dir_cap,
                              out_label, out_label_cap)) {
        return;
    }

    kdown_cat_t cat = rules_match_builtin_cat(name);
    if (cat != CAT_DEFAULT && settings && settings->cat_dirs[cat][0]) {
        if (out_dir && out_dir_cap > 0) {
            snprintf(out_dir, out_dir_cap, "%s", settings->cat_dirs[cat]);
        }
        if (out_label && out_label_cap > 0) {
            snprintf(out_label, out_label_cap, "%s", kdown_cat_label(cat));
        }
        return;
    }

    if (out_dir && out_dir_cap > 0) snprintf(out_dir, out_dir_cap, "%s", fallback);
    if (out_label && out_label_cap > 0) snprintf(out_label, out_label_cap, "Default");
}

bool rules_set_ext_rule(kdown_settings_t *settings, const char *ext, const char *dir) {
    if (!settings || !ext || !dir || !*dir) return false;
    char norm[KDOWN_MAX_EXT];
    if (!rules_normalize_ext(ext, norm, sizeof(norm))) return false;

    char expanded[KDOWN_MAX_PATH];
    config_expand_tilde(dir, expanded, sizeof(expanded));
    size_t dlen = strlen(expanded);
    while (dlen > 1 && expanded[dlen - 1] == '/') expanded[--dlen] = '\0';
    if (!expanded[0]) return false;

    /* Update existing rule if extension already present */
    for (size_t i = 0; i < settings->ext_rule_count; i++) {
        if (strcmp(settings->ext_rules[i].ext, norm) == 0) {
            snprintf(settings->ext_rules[i].dir, sizeof(settings->ext_rules[i].dir),
                     "%s", expanded);
            return true;
        }
    }

    if (settings->ext_rule_count >= KDOWN_MAX_EXT_RULES) return false;
    kdown_ext_rule_t *r = &settings->ext_rules[settings->ext_rule_count++];
    snprintf(r->ext, sizeof(r->ext), "%s", norm);
    snprintf(r->dir, sizeof(r->dir), "%s", expanded);
    return true;
}

bool rules_remove_ext_rule(kdown_settings_t *settings, size_t idx) {
    if (!settings || idx >= settings->ext_rule_count) return false;
    if (idx + 1 < settings->ext_rule_count) {
        memmove(&settings->ext_rules[idx], &settings->ext_rules[idx + 1],
                (settings->ext_rule_count - idx - 1) * sizeof(settings->ext_rules[0]));
    }
    settings->ext_rule_count--;
    return true;
}
