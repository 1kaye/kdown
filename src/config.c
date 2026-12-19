#include "config.h"
#include "kbit.h"
#include "rules.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

const char *kdown_quality_label(kdown_quality_t q) {
    switch (q) {
        case QUAL_BEST:  return "Best";
        case QUAL_2160P: return "4K";
        case QUAL_1440P: return "1440p";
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
        case QUAL_2160P: return "2160p";
        case QUAL_1440P: return "1440p";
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
    if (strcasecmp(s, "2160p") == 0 || strcmp(s, "2160") == 0 || strcasecmp(s, "4k") == 0) {
        *out = QUAL_2160P;
        return true;
    }
    if (strcasecmp(s, "1440p") == 0 || strcmp(s, "1440") == 0) { *out = QUAL_1440P; return true; }
    if (strcasecmp(s, "1080p") == 0 || strcmp(s, "1080") == 0) { *out = QUAL_1080P; return true; }
    if (strcasecmp(s, "720p") == 0  || strcmp(s, "720") == 0)  { *out = QUAL_720P;  return true; }
    if (strcasecmp(s, "480p") == 0  || strcmp(s, "480") == 0)  { *out = QUAL_480P;  return true; }
    if (strcasecmp(s, "audio") == 0 || strcasecmp(s, "mp3") == 0) { *out = QUAL_AUDIO; return true; }
    return false;
}

const char *kdown_video_fmt_label(kdown_video_fmt_t f) {
    switch (f) {
        case VID_FMT_AUTO: return "Auto";
        case VID_FMT_MP4:  return "MP4";
        case VID_FMT_MKV:  return "MKV";
        case VID_FMT_WEBM: return "WebM";
        default:           return "Auto";
    }
}

const char *kdown_video_fmt_ext(kdown_video_fmt_t f) {
    switch (f) {
        case VID_FMT_MP4:  return "mp4";
        case VID_FMT_MKV:  return "mkv";
        case VID_FMT_WEBM: return "webm";
        case VID_FMT_AUTO:
        default:           return "";
    }
}

const char *kdown_audio_fmt_label(kdown_audio_fmt_t f) {
    switch (f) {
        case AUD_FMT_ORIG: return "Orig";
        case AUD_FMT_MP3:  return "MP3";
        case AUD_FMT_M4A:  return "M4A";
        case AUD_FMT_OPUS: return "Opus";
        case AUD_FMT_FLAC: return "FLAC";
        default:           return "Orig";
    }
}

const char *kdown_audio_fmt_ext(kdown_audio_fmt_t f) {
    switch (f) {
        case AUD_FMT_MP3:  return "mp3";
        case AUD_FMT_M4A:  return "m4a";
        case AUD_FMT_OPUS: return "opus";
        case AUD_FMT_FLAC: return "flac";
        case AUD_FMT_ORIG:
        default:           return "";
    }
}

const char *kdown_sub_mode_label(kdown_sub_mode_t m) {
    switch (m) {
        case SUB_OFF:   return "Off";
        case SUB_SAVE:  return "Save";
        case SUB_EMBED: return "Embed";
        default:        return "Off";
    }
}

void kdown_dl_opts_default(kdown_dl_opts_t *opts) {
    if (!opts) return;
    memset(opts, 0, sizeof(*opts));
    opts->video_fmt = VID_FMT_AUTO;
    opts->audio_fmt = AUD_FMT_ORIG;
    opts->sub_mode = SUB_OFF;
    opts->sub_lang[0] = '\0';
    opts->embed_metadata = false;
    opts->embed_thumbnail = false;
}

int kdown_dl_opts_active_count(const kdown_dl_opts_t *opts) {
    if (!opts) return 0;
    int n = 0;
    if (opts->sub_mode != SUB_OFF) n++;
    if (opts->embed_metadata) n++;
    if (opts->embed_thumbnail) n++;
    return n;
}

static void append_part(char *out, size_t cap, size_t *pos, const char *part) {
    if (!out || !pos || !part || !part[0] || *pos + 1 >= cap) return;
    int n = snprintf(out + *pos, cap - *pos, "%s%s", *pos > 0 ? " \xC2\xB7 " : "", part);
    if (n > 0) {
        size_t adv = (size_t)n;
        if (*pos + adv >= cap) *pos = cap - 1;
        else *pos += adv;
    }
}

void kdown_dl_opts_summary_eff(kdown_quality_t q, const kdown_effective_opts_t *eff,
                               char *out, size_t cap) {
    if (!out || cap == 0) return;
    out[0] = '\0';
    size_t pos = 0;
    append_part(out, cap, &pos, kdown_quality_label(q));
    if (eff) {
        if (q == QUAL_AUDIO) {
            if (eff->audio_fmt != AUD_FMT_ORIG) {
                append_part(out, cap, &pos, kdown_audio_fmt_label(eff->audio_fmt));
            }
        } else {
            if (eff->video_fmt != VID_FMT_AUTO) {
                append_part(out, cap, &pos, kdown_video_fmt_label(eff->video_fmt));
            }
        }
        if (q != QUAL_AUDIO && eff->sub_mode != SUB_OFF) {
            char sub_buf[KDOWN_MAX_SUB_LANG_LEN + 20];
            const char *mode_lbl = (eff->sub_mode == SUB_SAVE) ? "Sub:Save" : "Sub:Embed";
            if (eff->sub_lang_label[0]) {
                snprintf(sub_buf, sizeof(sub_buf), "%s(%s)", mode_lbl, eff->sub_lang_label);
                append_part(out, cap, &pos, sub_buf);
            } else {
                append_part(out, cap, &pos, mode_lbl);
            }
        }
        if (eff->embed_metadata) append_part(out, cap, &pos, "Meta");
        if (eff->embed_thumbnail) append_part(out, cap, &pos, "Thumb");
    }
}

void kdown_dl_opts_summary(kdown_quality_t q, const kdown_dl_opts_t *opts,
                           char *out, size_t cap) {
    if (!out || cap == 0) return;
    if (!opts) {
        kdown_dl_opts_summary_eff(q, NULL, out, cap);
        return;
    }
    kdown_effective_opts_t eff;
    memset(&eff, 0, sizeof(eff));
    eff.video_fmt = opts->video_fmt;
    eff.audio_fmt = opts->audio_fmt;
    eff.sub_mode = (q == QUAL_AUDIO) ? SUB_OFF : opts->sub_mode;
    if (opts->sub_lang[0]) {
        if (strcasecmp(opts->sub_lang, "all") == 0) {
            snprintf(eff.sub_lang_label, sizeof(eff.sub_lang_label), "All");
        } else {
            snprintf(eff.sub_lang_label, sizeof(eff.sub_lang_label), "%s", opts->sub_lang);
        }
    }
    eff.embed_metadata = opts->embed_metadata;
    eff.embed_thumbnail = (q != QUAL_AUDIO && opts->video_fmt == VID_FMT_WEBM)
                          ? false : opts->embed_thumbnail;
    kdown_dl_opts_summary_eff(q, &eff, out, cap);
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
    kbit_expand_tilde(in, out, cap);
}

void config_default(kdown_config_t *cfg) {
    if (!cfg) return;
    memset(cfg, 0, sizeof(*cfg));
    const char *home = getenv("HOME");
    rules_default_settings(&cfg->settings, home);
    snprintf(cfg->download_dir, sizeof(cfg->download_dir), "%s",
             cfg->settings.cat_dirs[CAT_DEFAULT]);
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
    return kbit_mkdir_p(dir);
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
    return kbit_mkdir_p(dir);
}

bool config_bootstrap(const char *dst_path, const char *sys_path) {
    if (!dst_path || !*dst_path || !sys_path || !*sys_path) return false;
    if (access(dst_path, F_OK) == 0) return true;
    if (access(sys_path, R_OK) != 0) return false;
    return kbit_toml_bootstrap(dst_path, sys_path, NULL);
}

static void on_toml_kv(const char *section, const char *key, const char *val, void *user) {
    kdown_config_t *cfg = (kdown_config_t *)user;
    if (!cfg || !key || !*key || !val) return;

    if (!section || !*section || strcmp(section, "options") == 0 || strcmp(section, "kdown") == 0) {
        if (strcmp(key, "download_dir") == 0) {
            if (val[0] != '\0') {
                kbit_expand_tilde(val, cfg->download_dir, sizeof(cfg->download_dir));
                snprintf(cfg->settings.cat_dirs[CAT_DEFAULT], KDOWN_MAX_PATH,
                         "%s", cfg->download_dir);
            }
        } else if (strcmp(key, "default_quality") == 0) {
            kdown_quality_t q;
            if (kdown_quality_parse(val, &q)) cfg->default_quality = q;
        } else if (strcmp(key, "max_concurrent") == 0) {
            int v = 0;
            if (kbit_parse_int(val, &v, 1, 8)) cfg->max_concurrent = v;
        } else if (strcmp(key, "file_dialog") == 0) {
            bool b = true;
            if (kbit_parse_bool(val, &b)) cfg->file_dialog = b;
        }
        return;
    }

    if (strcmp(section, "privacy") == 0) {
        kdown_privacy_t *p = &cfg->settings.privacy;
        if (strcmp(key, "mode") == 0) {
            kdown_privacy_mode_t m;
            if (kdown_privacy_parse(val, &m)) p->mode = m;
        } else if (strcmp(key, "tor_proxy") == 0) {
            if (val[0]) snprintf(p->tor_proxy, sizeof(p->tor_proxy), "%s", val);
        } else if (strcmp(key, "proxy_url") == 0) {
            snprintf(p->proxy_url, sizeof(p->proxy_url), "%s", val);
        } else if (strcmp(key, "doh_url") == 0) {
            snprintf(p->doh_url, sizeof(p->doh_url), "%s", val);
        } else if (strcmp(key, "https_only") == 0) {
            bool b = true;
            if (kbit_parse_bool(val, &b)) p->https_only = b;
        } else if (strcmp(key, "strict_privacy") == 0) {
            bool b = true;
            if (kbit_parse_bool(val, &b)) p->strict_privacy = b;
        }
        return;
    }

    if (strcmp(section, "categories") == 0) {
        kdown_cat_t cat;
        if (!kdown_cat_parse(key, &cat) || !val[0]) return;
        char expanded[KDOWN_MAX_PATH];
        kbit_expand_tilde(val, expanded, sizeof(expanded));
        size_t len = strlen(expanded);
        while (len > 1 && expanded[len - 1] == '/') expanded[--len] = '\0';
        if (!expanded[0]) return;
        snprintf(cfg->settings.cat_dirs[cat], KDOWN_MAX_PATH, "%s", expanded);
        if (cat == CAT_DEFAULT) {
            snprintf(cfg->download_dir, sizeof(cfg->download_dir), "%s", expanded);
        }
        return;
    }

    if (strcmp(section, "extensions") == 0) {
        if (val[0]) rules_set_ext_rule(&cfg->settings, key, val);
    }
}

bool config_parse_buf(const char *buf, size_t len, kdown_config_t *cfg) {
    if (!buf || !cfg) return false;
    return kbit_toml_parse_str(buf, len, on_toml_kv, cfg);
}

bool config_load_file(const char *path, kdown_config_t *cfg) {
    if (!path || !*path || !cfg) return false;
    kdown_config_t tmp = *cfg;
    if (!kbit_toml_parse_file(path, on_toml_kv, &tmp)) return false;
    *cfg = tmp;
    return true;
}

static void write_toml_quoted(FILE *f, const char *s) {
    char esc[KDOWN_MAX_URL * 2 + 16];
    fputc('"', f);
    if (s && kbit_toml_escape(s, esc, sizeof(esc))) {
        fputs(esc, f);
    }
    fputc('"', f);
}

static bool needs_quoted_key(const char *k) {
    if (!k || !*k) return true;
    for (; *k; k++) {
        unsigned char c = (unsigned char)*k;
        if (!isalnum(c) && c != '_' && c != '-') return true;
    }
    return false;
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
    write_toml_quoted(f, cfg->download_dir);
    fputc('\n', f);
    fprintf(f, "default_quality = \"%s\"\n", kdown_quality_key(cfg->default_quality));
    fprintf(f, "max_concurrent = %d\n", cfg->max_concurrent);
    fprintf(f, "file_dialog = %s\n", cfg->file_dialog ? "true" : "false");

    const kdown_privacy_t *p = &cfg->settings.privacy;
    fputs("\n[privacy]\n", f);
    fprintf(f, "mode = \"%s\"\n", kdown_privacy_key(p->mode));
    fputs("tor_proxy = ", f);
    write_toml_quoted(f, p->tor_proxy[0] ? p->tor_proxy : "socks5h://127.0.0.1:9050");
    fputc('\n', f);
    fputs("proxy_url = ", f);
    write_toml_quoted(f, p->proxy_url);
    fputc('\n', f);
    fputs("doh_url = ", f);
    write_toml_quoted(f, p->doh_url);
    fputc('\n', f);
    fprintf(f, "https_only = %s\n", p->https_only ? "true" : "false");
    fprintf(f, "strict_privacy = %s\n", p->strict_privacy ? "true" : "false");

    fputs("\n[categories]\n", f);
    for (int i = 1; i < CAT_COUNT; i++) {
        fprintf(f, "%s = ", kdown_cat_key((kdown_cat_t)i));
        write_toml_quoted(f, cfg->settings.cat_dirs[i]);
        fputc('\n', f);
    }

    fputs("\n[extensions]\n", f);
    for (size_t i = 0; i < cfg->settings.ext_rule_count; i++) {
        const kdown_ext_rule_t *r = &cfg->settings.ext_rules[i];
        if (!r->ext[0] || !r->dir[0]) continue;
        if (needs_quoted_key(r->ext)) {
            write_toml_quoted(f, r->ext);
        } else {
            fputs(r->ext, f);
        }
        fputs(" = ", f);
        write_toml_quoted(f, r->dir);
        fputc('\n', f);
    }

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
