#include "ytdlp.h"
#include "config.h"
#include "dl.h"
#include "rules.h"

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
    kdown_dl_opts_default(&st->dl_opts);
    st->picker_opts_open = false;
    st->has_ffmpeg = false;
    st->has_ffmpeg_checked = false;
    st->picker_kind = DL_KIND_MEDIA;
    st->next_dl_id = 1;
    st->max_concurrent = 2;
    st->file_dialog = true;
    rules_default_settings(&st->settings, getenv("HOME"));
    snprintf(st->download_dir, sizeof(st->download_dir), "%s",
             st->settings.cat_dirs[CAT_DEFAULT]);
}

void kdown_state_set_download_dir(kdown_state_t *st, const char *dir) {
    if (!st || !dir || !*dir) return;
    snprintf(st->download_dir, sizeof(st->download_dir), "%s", dir);
    snprintf(st->settings.cat_dirs[CAT_DEFAULT], KDOWN_MAX_PATH, "%s", dir);
}

void kdown_state_free(kdown_state_t *st) {
    if (!st) return;
    for (size_t i = 0; i < st->dl_count; i++) {
        if (st->dls[i].status == DL_RUNNING) {
            dl_cancel_item(&st->dls[i]);
        } else {
            if (st->dls[i].pipe_fd >= 0) {
                close(st->dls[i].pipe_fd);
                st->dls[i].pipe_fd = -1;
            }
            if (st->dls[i].part_path[0]) {
                dl_cleanup_part_file(&st->dls[i]);
            }
            if (st->dls[i].tmp_dir[0]) {
                dl_rm_rf_temp_dir(st->dls[i].tmp_dir);
                st->dls[i].tmp_dir[0] = '\0';
            }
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
    st->picker_dest_override[0] = '\0';
}

bool kdown_state_add_candidate(kdown_state_t *st, const kdown_candidate_t *cand) {
    if (!st || !cand || !cand->url[0]) return false;
    if (st->cand_count >= KDOWN_MAX_CANDIDATES) return false;

    /* Deduplicate by URL */
    for (size_t i = 0; i < st->cand_count; i++) {
        if (strcmp(st->cands[i].url, cand->url) == 0) {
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

static kdown_dl_t *alloc_download_slot(kdown_state_t *st) {
    if (!st || st->dl_count >= KDOWN_MAX_DOWNLOADS) return NULL;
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
    dl->percent = 0.0f;
    dl->status = DL_QUEUED;
    return dl;
}

kdown_dl_t *kdown_state_add_download(kdown_state_t *st, const char *url,
                                     const char *title, const char *dest_dir,
                                     kdown_quality_t quality) {
    if (!st || !url || !*url) return NULL;
    kdown_dl_t *dl = alloc_download_slot(st);
    if (!dl) return NULL;

    dl->kind = DL_KIND_MEDIA;
    dl->quality = quality < QUAL_COUNT ? quality : QUAL_BEST;
    dl->opts = st->dl_opts;
    snprintf(dl->url, sizeof(dl->url), "%s", url);
    if (title && *title) {
        snprintf(dl->title, sizeof(dl->title), "%s", title);
    } else {
        snprintf(dl->title, sizeof(dl->title), "%s", url);
    }
    if (dest_dir && *dest_dir) {
        snprintf(dl->dest_dir, sizeof(dl->dest_dir), "%s", dest_dir);
    } else {
        const char *fname_hint = (title && *title && rules_is_image_ref(title, NULL, NULL, 0))
                                 ? title : NULL;
        rules_resolve_dir(&st->settings, DL_KIND_MEDIA, dl->quality, fname_hint, url,
                          dl->dest_dir, sizeof(dl->dest_dir),
                          dl->rule_label, sizeof(dl->rule_label));
    }
    if (!dl->rule_label[0]) {
        const char *fname_hint = (title && *title && rules_is_image_ref(title, NULL, NULL, 0))
                                 ? title : NULL;
        if (rules_is_image_ref(fname_hint, url, NULL, 0) || rules_is_gif_url(url)) {
            char unused_dir[KDOWN_MAX_PATH];
            rules_resolve_dir(&st->settings, DL_KIND_MEDIA, dl->quality, fname_hint, url,
                              unused_dir, sizeof(unused_dir),
                              dl->rule_label, sizeof(dl->rule_label));
        } else {
            snprintf(dl->rule_label, sizeof(dl->rule_label), "%s",
                     dl->quality == QUAL_AUDIO ? "Audio" : "Video");
        }
    }
    return dl;
}

kdown_dl_t *kdown_state_add_file_download(kdown_state_t *st, const char *url,
                                          const char *filename, const char *dest_dir,
                                          const char *rule_label) {
    if (!st || !url || !*url) return NULL;
    kdown_dl_t *dl = alloc_download_slot(st);
    if (!dl) return NULL;

    dl->kind = DL_KIND_FILE;
    dl->quality = QUAL_BEST;
    kdown_dl_opts_default(&dl->opts);
    snprintf(dl->url, sizeof(dl->url), "%s", url);

    char safe[KDOWN_MAX_TITLE];
    if (filename && *filename) {
        rules_sanitize_filename(filename, safe, sizeof(safe));
    } else {
        rules_filename_from_url(url, safe, sizeof(safe));
    }
    snprintf(dl->filename, sizeof(dl->filename), "%s", safe);
    snprintf(dl->title, sizeof(dl->title), "%s", safe);

    char auto_dir[KDOWN_MAX_PATH];
    char auto_lbl[KDOWN_MAX_RULE_LABEL];
    rules_resolve_dir(&st->settings, DL_KIND_FILE, QUAL_BEST, safe, url,
                      auto_dir, sizeof(auto_dir), auto_lbl, sizeof(auto_lbl));

    if (dest_dir && *dest_dir) {
        snprintf(dl->dest_dir, sizeof(dl->dest_dir), "%s", dest_dir);
    } else {
        snprintf(dl->dest_dir, sizeof(dl->dest_dir), "%s", auto_dir);
    }
    if (rule_label && *rule_label) {
        snprintf(dl->rule_label, sizeof(dl->rule_label), "%s", rule_label);
    } else {
        snprintf(dl->rule_label, sizeof(dl->rule_label), "%s", auto_lbl);
    }
    return dl;
}

void kdown_state_remove_download(kdown_state_t *st, size_t idx) {
    if (!st || idx >= st->dl_count) return;
    if (st->dls[idx].status == DL_RUNNING) {
        dl_cancel_item(&st->dls[idx]);
    } else {
        if (st->dls[idx].pipe_fd >= 0) {
            close(st->dls[idx].pipe_fd);
            st->dls[idx].pipe_fd = -1;
        }
        if (st->dls[idx].part_path[0]) {
            dl_cleanup_part_file(&st->dls[idx]);
        }
        if (st->dls[idx].tmp_dir[0]) {
            dl_rm_rf_temp_dir(st->dls[idx].tmp_dir);
            st->dls[idx].tmp_dir[0] = '\0';
        }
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
            case QUAL_2160P: return "bv*[height<=2160]+ba/b[height<=2160]/b";
            case QUAL_1440P: return "bv*[height<=1440]+ba/b[height<=1440]/b";
            case QUAL_1080P: return "bv*[height<=1080]+ba/b[height<=1080]/b";
            case QUAL_720P:  return "bv*[height<=720]+ba/b[height<=720]/b";
            case QUAL_480P:  return "bv*[height<=480]+ba/b[height<=480]/b";
            case QUAL_AUDIO: return "ba/b";
            default:         return "bv*+ba/b";
        }
    }
    switch (q) {
        case QUAL_BEST:  return "b";
        case QUAL_2160P: return "b[height<=2160]/b";
        case QUAL_1440P: return "b[height<=1440]/b";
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

static bool is_known_audio_ext(const char *ext) {
    static const char *const k_audio_exts[] = {
        "mp3", "m4a", "opus", "ogg", "flac", "wav", "aac", "weba"
    };
    if (!ext || !*ext) return false;
    for (size_t i = 0; i < sizeof(k_audio_exts) / sizeof(k_audio_exts[0]); i++) {
        if (strcasecmp(ext, k_audio_exts[i]) == 0) return true;
    }
    return false;
}

static bool is_known_video_ext(const char *ext) {
    static const char *const k_video_exts[] = {
        "mp4", "mkv", "webm", "mov", "avi", "flv", "m4v", "ogv", "ts", "3gp"
    };
    if (!ext || !*ext) return false;
    for (size_t i = 0; i < sizeof(k_video_exts) / sizeof(k_video_exts[0]); i++) {
        if (strcasecmp(ext, k_video_exts[i]) == 0) return true;
    }
    return false;
}

static bool is_known_image_ext(const char *ext) {
    static const char *const k_image_exts[] = {
        "gif", "png", "jpg", "jpeg", "webp", "svg", "avif", "bmp", "tiff", "ico"
    };
    if (!ext || !*ext) return false;
    for (size_t i = 0; i < sizeof(k_image_exts) / sizeof(k_image_exts[0]); i++) {
        if (strcasecmp(ext, k_image_exts[i]) == 0) return true;
    }
    return false;
}

static bool normalize_media_ext(const char *raw, char *out, size_t cap) {
    if (out && cap > 0) out[0] = '\0';
    if (!raw || !out || cap < 2) return false;
    if (is_na_field(raw)) return false;

    char norm[KDOWN_MAX_EXT];
    if (!rules_normalize_ext(raw, norm, sizeof(norm))) return false;
    /* Reject literal template placeholders or non-media suffixes */
    if (strcmp(norm, "ext") == 0 || strcmp(norm, "na") == 0 ||
        strcmp(norm, "none") == 0 || strcmp(norm, "null") == 0 ||
        strcmp(norm, "unknown_video") == 0 || strcmp(norm, "mhtml") == 0) {
        return false;
    }
    if (!is_known_video_ext(norm) && !is_known_audio_ext(norm) && !is_known_image_ext(norm)) {
        return false;
    }
    snprintf(out, cap, "%s", norm);
    return true;
}

static bool extract_url_media_ext(const char *url, char *out, size_t cap) {
    if (out && cap > 0) out[0] = '\0';
    if (!url || !*url || !out || cap < 2) return false;
    char fname[KDOWN_MAX_TITLE];
    rules_filename_from_url(url, fname, sizeof(fname));
    const char *dot = strrchr(fname, '.');
    if (!dot || dot == fname || !dot[1]) return false;
    return normalize_media_ext(dot + 1, out, cap);
}

static int parse_height_int(const char *s) {
    if (!s || !*s || is_na_field(s)) return 0;
    while (*s && isspace((unsigned char)*s)) s++;
    if (!isdigit((unsigned char)*s)) return 0;
    char *end = NULL;
    errno = 0;
    long v = strtol(s, &end, 10);
    if (end == s || errno != 0 || v <= 0 || v > 16384) return 0;
    while (*end && isspace((unsigned char)*end)) end++;
    if (*end != '\0' && *end != 'p' && *end != 'P') return 0;
    return (int)v;
}

static int parse_height_from_resolution(const char *res) {
    if (!res || !*res || is_na_field(res)) return 0;
    if (strcasecmp(res, "audio only") == 0 || strcasecmp(res, "audio") == 0) return 0;

    /* Format "WxH" (e.g. "1280x720", "720x1280") */
    const char *xp = strchr(res, 'x');
    if (!xp) xp = strchr(res, 'X');
    if (xp && xp > res && isdigit((unsigned char)xp[1])) {
        const char *p = xp + 1;
        long h = 0;
        while (isdigit((unsigned char)*p)) {
            h = h * 10 + (*p - '0');
            if (h > 16384) return 0;
            p++;
        }
        if (h > 0) return (int)h;
    }

    /* Format "720p", "1080p60" */
    const char *p = res;
    while (*p && isspace((unsigned char)*p)) p++;
    if (isdigit((unsigned char)*p)) {
        long h = 0;
        while (isdigit((unsigned char)*p)) {
            h = h * 10 + (*p - '0');
            if (h > 16384) return 0;
            p++;
        }
        if (h > 0 && (*p == 'p' || *p == 'P')) return (int)h;
    }
    return 0;
}

int ytdlp_quality_max_height(kdown_quality_t q) {
    switch (q) {
        case QUAL_2160P: return 2160;
        case QUAL_1440P: return 1440;
        case QUAL_1080P: return 1080;
        case QUAL_720P:  return 720;
        case QUAL_480P:  return 480;
        default:         return 0;
    }
}

bool ytdlp_candidate_is_audio_only(const kdown_candidate_t *cand) {
    if (!cand || cand->max_height > 0) return false;
    if (cand->format_summary[0] &&
        (strcasecmp(cand->format_summary, "audio only") == 0 ||
         strcasecmp(cand->format_summary, "audio") == 0)) {
        return true;
    }
    if (cand->ext[0] && is_known_audio_ext(cand->ext)) {
        return true;
    }
    return false;
}

bool ytdlp_candidate_is_gif(const kdown_candidate_t *cand) {
    if (!cand) return false;
    if (cand->ext[0] && is_known_image_ext(cand->ext)) return true;
    if (rules_is_image_ref(cand->filename, cand->url, NULL, 0)) return true;
    if (rules_is_gif_url(cand->url)) return true;
    return false;
}

bool ytdlp_candidate_has_subs(const kdown_candidate_t *cand) {
    if (!cand) return false;
    return cand->has_manual_subs || cand->has_auto_subs;
}

static bool is_valid_sub_lang_char(unsigned char c) {
    return isalnum(c) || c == '-' || c == '_' || c == '.' || c == '+';
}

static bool is_ignored_sub_lang(const char *lang) {
    if (!lang || !lang[0]) return true;
    /* Reject leading '-' so a malicious key can never act as a yt-dlp flag */
    if (lang[0] == '-') return true;
    if (strncasecmp(lang, "live_chat", 9) == 0) return true;
    if (strcasecmp(lang, "danmaku") == 0) return true;
    if (strcasecmp(lang, "rechat") == 0) return true;
    if (strcasecmp(lang, "NA") == 0 || strcasecmp(lang, "none") == 0 ||
        strcasecmp(lang, "null") == 0) return true;
    for (const char *p = lang; *p; p++) {
        if (!is_valid_sub_lang_char((unsigned char)*p)) return true;
    }
    return false;
}

static int sub_lang_rank(const char *lang) {
    if (!lang || !lang[0]) return 99;
    if (strcasecmp(lang, "id") == 0 || strcasecmp(lang, "en") == 0) return 0;
    size_t len = strlen(lang);
    if (len > 5 && strcasecmp(lang + len - 5, "-orig") == 0) return 1;
    if (strncasecmp(lang, "id-", 3) == 0 || strncasecmp(lang, "id_", 3) == 0 ||
        strncasecmp(lang, "en-", 3) == 0 || strncasecmp(lang, "en_", 3) == 0) return 2;
    static const char *const k_common[] = {
        "ja", "ko", "zh", "es", "fr", "de", "pt", "ru", "ar", "vi", "th", "ms"
    };
    for (size_t i = 0; i < sizeof(k_common) / sizeof(k_common[0]); i++) {
        size_t cl = strlen(k_common[i]);
        if (strcasecmp(lang, k_common[i]) == 0 ||
            (strncasecmp(lang, k_common[i], cl) == 0 &&
             (lang[cl] == '-' || lang[cl] == '_'))) {
            return 3;
        }
    }
    return 4;
}

static bool sub_lang_list_contains(const char list[KDOWN_MAX_SUB_LANGS][KDOWN_MAX_SUB_LANG_LEN],
                                   size_t count, const char *lang) {
    for (size_t i = 0; i < count; i++) {
        if (strcasecmp(list[i], lang) == 0) return true;
    }
    return false;
}

static bool sub_lang_list_insert(char list[KDOWN_MAX_SUB_LANGS][KDOWN_MAX_SUB_LANG_LEN],
                                 size_t *count, const char *lang) {
    if (sub_lang_list_contains(list, *count, lang)) return false;

    int new_rank = sub_lang_rank(lang);
    if (*count < KDOWN_MAX_SUB_LANGS) {
        size_t ins = *count;
        while (ins > 0 && sub_lang_rank(list[ins - 1]) > new_rank) {
            memcpy(list[ins], list[ins - 1], KDOWN_MAX_SUB_LANG_LEN);
            ins--;
        }
        snprintf(list[ins], KDOWN_MAX_SUB_LANG_LEN, "%s", lang);
        (*count)++;
        return true;
    }

    /* Full: replace the lowest-priority (last) item if new lang ranks strictly higher */
    if (*count > 0 && new_rank < sub_lang_rank(list[*count - 1])) {
        size_t ins = *count - 1;
        while (ins > 0 && sub_lang_rank(list[ins - 1]) > new_rank) {
            memcpy(list[ins], list[ins - 1], KDOWN_MAX_SUB_LANG_LEN);
            ins--;
        }
        snprintf(list[ins], KDOWN_MAX_SUB_LANG_LEN, "%s", lang);
    }
    return true;
}

bool ytdlp_candidate_add_sub_lang(kdown_candidate_t *cand, const char *lang, bool is_auto) {
    if (!cand || is_ignored_sub_lang(lang)) return false;
    if (strlen(lang) >= KDOWN_MAX_SUB_LANG_LEN) return false;

    if (is_auto) {
        bool is_new = !sub_lang_list_contains(cand->auto_langs, cand->auto_lang_count, lang);
        if (sub_lang_list_insert(cand->auto_langs, &cand->auto_lang_count, lang) || is_new) {
            cand->has_auto_subs = true;
            if (is_new) cand->auto_total++;
            return true;
        }
    } else {
        bool is_new = !sub_lang_list_contains(cand->manual_langs, cand->manual_lang_count, lang);
        if (sub_lang_list_insert(cand->manual_langs, &cand->manual_lang_count, lang) || is_new) {
            cand->has_manual_subs = true;
            if (is_new) cand->manual_total++;
            return true;
        }
    }
    return false;
}

static void sub_scan_reset(ytdlp_sub_scan_t *sc) {
    if (!sc) return;
    memset(sc, 0, sizeof(*sc));
}

static void sub_scan_flush_pending(ytdlp_sub_scan_t *sc, kdown_candidate_t *cand, bool is_nonempty) {
    if (sc->pending_valid) {
        if (is_nonempty && cand) {
            ytdlp_candidate_add_sub_lang(cand, sc->pending_key, sc->is_auto);
        }
        sc->pending_valid = false;
        sc->pending_key[0] = '\0';
    }
}

static void sub_scan_start(ytdlp_sub_scan_t *sc, bool is_auto) {
    sub_scan_reset(sc);
    sc->active = true;
    sc->is_auto = is_auto;
}

/* Streaming, O(1)-memory JSON top-level key scanner for yt-dlp %(subtitles)j /
 * %(automatic_captions)j lines (handles multi-megabyte YouTube auto-caption JSON
 * without truncating or allocating). */
static void sub_scan_feed(ytdlp_sub_scan_t *sc, char ch, kdown_candidate_t *cand) {
    if (!sc || !sc->active) return;

    if (sc->in_string) {
        if (sc->escape) {
            sc->escape = false;
            if (sc->in_key && !sc->key_overflow) {
                if (sc->key_len + 1 < KDOWN_MAX_SUB_LANG_LEN) {
                    sc->key_buf[sc->key_len++] = ch;
                } else {
                    sc->key_overflow = true;
                }
            }
            return;
        }
        if (ch == '\\') {
            sc->escape = true;
            return;
        }
        if (ch == '"') {
            sc->in_string = false;
            if (sc->in_key) {
                sc->in_key = false;
                if (!sc->key_overflow && sc->key_len > 0) {
                    sc->key_buf[sc->key_len] = '\0';
                    snprintf(sc->pending_key, sizeof(sc->pending_key), "%s", sc->key_buf);
                    sc->pending_valid = true;
                } else {
                    sc->pending_valid = false;
                }
                sc->awaiting_val = true;
                sc->in_val_arr = false;
                sc->val_arr_has_elem = false;
            }
            return;
        }
        if (sc->in_key && !sc->key_overflow) {
            if (sc->key_len + 1 < KDOWN_MAX_SUB_LANG_LEN) {
                sc->key_buf[sc->key_len++] = ch;
            } else {
                sc->key_overflow = true;
            }
        }
        return;
    }

    if (sc->awaiting_val && sc->brace_depth == 1 && sc->bracket_depth == 0) {
        if (ch == ':' || isspace((unsigned char)ch)) return;
        sc->awaiting_val = false;
        if (ch == '[') {
            sc->bracket_depth = 1;
            sc->in_val_arr = true;
            sc->val_arr_has_elem = false;
            return;
        }
        if (ch == 'n') {
            /* null value -> ignore */
            sub_scan_flush_pending(sc, cand, false);
            return;
        }
        if (ch == '{') {
            sub_scan_flush_pending(sc, cand, true);
            sc->brace_depth = 2;
            return;
        }
        if (ch == '"') {
            sub_scan_flush_pending(sc, cand, true);
            sc->in_string = true;
            return;
        }
        sub_scan_flush_pending(sc, cand, true);
        return;
    }

    if (sc->in_val_arr && sc->brace_depth == 1 && sc->bracket_depth == 1) {
        if (isspace((unsigned char)ch)) return;
        if (ch == ']') {
            sub_scan_flush_pending(sc, cand, sc->val_arr_has_elem);
            sc->in_val_arr = false;
            sc->bracket_depth = 0;
            return;
        }
        sc->val_arr_has_elem = true;
        if (ch == '{') { sc->brace_depth++; return; }
        if (ch == '[') { sc->bracket_depth++; return; }
        if (ch == '"') { sc->in_string = true; return; }
        return;
    }

    if (ch == '"') {
        sc->in_string = true;
        if (sc->brace_depth == 1 && sc->bracket_depth == 0 && sc->expect_key) {
            sc->in_key = true;
            sc->key_len = 0;
            sc->key_overflow = false;
            sc->expect_key = false;
        }
        return;
    }
    if (ch == '{') {
        sc->brace_depth++;
        if (sc->brace_depth == 1 && sc->bracket_depth == 0) {
            sc->expect_key = true;
        }
        return;
    }
    if (ch == '}') {
        if (sc->brace_depth == 1 && sc->bracket_depth == 0) {
            sub_scan_flush_pending(sc, cand, false);
            sc->expect_key = false;
        }
        if (sc->brace_depth > 0) sc->brace_depth--;
        return;
    }
    if (ch == '[') {
        sc->bracket_depth++;
        return;
    }
    if (ch == ']') {
        if (sc->bracket_depth > 0) sc->bracket_depth--;
        return;
    }
    if (ch == ',' && sc->brace_depth == 1 && sc->bracket_depth == 0) {
        sub_scan_flush_pending(sc, cand, false);
        sc->expect_key = true;
        sc->awaiting_val = false;
    }
}

bool ytdlp_parse_subs_line(const char *line, kdown_candidate_t *cand) {
    if (!line || !cand) return false;
    bool is_auto = false;
    const char *payload = NULL;
    if (strncmp(line, "KDOWN_SUBS\t", 11) == 0) {
        is_auto = false;
        payload = line + 11;
    } else if (strncmp(line, "KDOWN_AUTOSUBS\t", 15) == 0) {
        is_auto = true;
        payload = line + 15;
    } else {
        return false;
    }

    ytdlp_sub_scan_t sc;
    sub_scan_start(&sc, is_auto);
    for (const char *p = payload; *p && *p != '\n' && *p != '\r'; p++) {
        sub_scan_feed(&sc, *p, cand);
    }
    sub_scan_flush_pending(&sc, cand, false);
    cand->sub_known = true;
    return true;
}

static bool is_cand_webm(const kdown_candidate_t *c) {
    return c && c->ext[0] && strcasecmp(c->ext, "webm") == 0;
}

static void add_picker_lang(kdown_picker_info_t *info, const char *lang, bool is_auto) {
    if (!info || is_ignored_sub_lang(lang)) return;
    for (size_t i = 0; i < info->sub_lang_count; i++) {
        if (strcasecmp(info->sub_langs[i], lang) == 0) {
            if (!is_auto) info->sub_lang_is_auto[i] = false;
            return;
        }
    }
    info->sub_lang_total++;
    int new_rank = sub_lang_rank(lang);
    /* Manual subs always outrank auto-only subs at same rank */
    if (info->sub_lang_count < KDOWN_MAX_SUB_LANGS) {
        size_t ins = info->sub_lang_count;
        while (ins > 0) {
            bool prev_auto = info->sub_lang_is_auto[ins - 1];
            int prev_rank = sub_lang_rank(info->sub_langs[ins - 1]);
            bool move = false;
            if (!is_auto && prev_auto) move = true;
            else if (is_auto == prev_auto && prev_rank > new_rank) move = true;
            if (!move) break;
            memcpy(info->sub_langs[ins], info->sub_langs[ins - 1], KDOWN_MAX_SUB_LANG_LEN);
            info->sub_lang_is_auto[ins] = prev_auto;
            ins--;
        }
        snprintf(info->sub_langs[ins], KDOWN_MAX_SUB_LANG_LEN, "%s", lang);
        info->sub_lang_is_auto[ins] = is_auto;
        info->sub_lang_count++;
        return;
    }
    /* Replace lowest-priority tail if strictly better */
    size_t tail = info->sub_lang_count - 1;
    bool tail_auto = info->sub_lang_is_auto[tail];
    int tail_rank = sub_lang_rank(info->sub_langs[tail]);
    if ((!is_auto && tail_auto) || (is_auto == tail_auto && new_rank < tail_rank)) {
        size_t ins = tail;
        while (ins > 0) {
            bool prev_auto = info->sub_lang_is_auto[ins - 1];
            int prev_rank = sub_lang_rank(info->sub_langs[ins - 1]);
            bool move = false;
            if (!is_auto && prev_auto) move = true;
            else if (is_auto == prev_auto && prev_rank > new_rank) move = true;
            if (!move) break;
            memcpy(info->sub_langs[ins], info->sub_langs[ins - 1], KDOWN_MAX_SUB_LANG_LEN);
            info->sub_lang_is_auto[ins] = prev_auto;
            ins--;
        }
        snprintf(info->sub_langs[ins], KDOWN_MAX_SUB_LANG_LEN, "%s", lang);
        info->sub_lang_is_auto[ins] = is_auto;
    }
}

void ytdlp_compute_picker_info(const kdown_state_t *st, kdown_quality_t q,
                               kdown_video_fmt_t vfmt, bool has_ffmpeg,
                               kdown_picker_info_t *out) {
    if (!out) return;
    memset(out, 0, sizeof(*out));
    if (!st || st->cand_count == 0 || st->picker_kind != DL_KIND_MEDIA) {
        out->can_meta = has_ffmpeg;
        out->can_audio_transcode = has_ffmpeg;
        if (!has_ffmpeg) {
            out->meta_disabled_reason = "no ffmpeg";
            out->thumb_disabled_reason = "no ffmpeg";
        }
        return;
    }

    out->total_count = st->cand_count;
    bool any_selected = false;
    for (size_t i = 0; i < st->cand_count; i++) {
        if (st->cands[i].kind == DL_KIND_MEDIA && st->cands[i].selected) {
            any_selected = true;
            break;
        }
    }

    int best_h = 0;
    bool saw_audio = false;
    bool saw_unknown_h = false;
    bool all_sub_known = true;
    bool all_thumb_known = true;
    bool all_webm = true;
    size_t considered = 0;

    for (size_t i = 0; i < st->cand_count; i++) {
        const kdown_candidate_t *c = &st->cands[i];
        if (c->kind != DL_KIND_MEDIA) continue;
        if (any_selected) {
            if (!c->selected) continue;
        } else {
            size_t focus = (st->cand_sel < st->cand_count) ? st->cand_sel : 0;
            if (i != focus) continue;
        }
        considered++;
        if (c->selected) out->selected_count++;

        int h = c->max_height > 0 ? c->max_height
                                  : parse_height_from_resolution(c->format_summary);
        if (h > 0) {
            if (h > best_h) best_h = h;
        } else if (ytdlp_candidate_is_audio_only(c)) {
            saw_audio = true;
        } else {
            saw_unknown_h = true;
        }

        if (!is_cand_webm(c)) all_webm = false;

        if (!c->sub_known) all_sub_known = false;
        bool cs = ytdlp_candidate_has_subs(c);
        if (cs) {
            out->any_subs = true;
            out->subs_cand_count++;
            if (c->has_manual_subs) out->any_manual_subs = true;
            if (c->has_auto_subs) out->any_auto_subs = true;
            for (size_t j = 0; j < c->manual_lang_count && j < KDOWN_MAX_SUB_LANGS; j++) {
                add_picker_lang(out, c->manual_langs[j], false);
            }
            for (size_t j = 0; j < c->auto_lang_count && j < KDOWN_MAX_SUB_LANGS; j++) {
                add_picker_lang(out, c->auto_langs[j], true);
            }
        }

        if (!c->thumb_known) all_thumb_known = false;
        if (c->has_thumbnail) {
            out->any_thumbnail = true;
            out->thumb_cand_count++;
        }
    }

    if (considered > 0) {
        if (saw_unknown_h) {
            out->max_height = 0;
            out->audio_only = false;
        } else if (best_h > 0) {
            out->max_height = best_h;
            out->audio_only = false;
        } else if (saw_audio) {
            out->max_height = 0;
            out->audio_only = true;
        }
        out->sub_known = all_sub_known;
        out->thumb_known = all_thumb_known;
        out->all_webm = all_webm;
    }

    bool eff_audio = (q == QUAL_AUDIO);
    bool eff_webm = (!eff_audio && (vfmt == VID_FMT_WEBM ||
                                    (vfmt == VID_FMT_AUTO && has_ffmpeg && out->all_webm) ||
                                    (vfmt == VID_FMT_AUTO && !has_ffmpeg && out->all_webm)));
    /* Note: for video_fmt==AUTO with all_webm, output container is webm unless remuxed */
    if (!eff_audio && vfmt != VID_FMT_AUTO && !has_ffmpeg && out->all_webm) {
        eff_webm = true;
    }

    /* Effective capabilities */
    out->can_audio_transcode = has_ffmpeg;
    out->can_meta = has_ffmpeg;
    if (!has_ffmpeg) out->meta_disabled_reason = "no ffmpeg";

    if (eff_audio) {
        out->can_subs = false;
        out->can_embed_subs = false;
        out->sub_disabled_reason = "Audio mode";
    } else if (out->sub_known && !out->any_subs) {
        out->can_subs = false;
        out->can_embed_subs = false;
        out->sub_disabled_reason = "No subtitles";
    } else {
        out->can_subs = true;
        out->can_embed_subs = has_ffmpeg;
    }

    if (!has_ffmpeg) {
        out->can_thumb = false;
        out->thumb_disabled_reason = "no ffmpeg";
    } else if (out->thumb_known && !out->any_thumbnail) {
        out->can_thumb = false;
        out->thumb_disabled_reason = "no thumb";
    } else if (eff_webm) {
        out->can_thumb = false;
        out->thumb_disabled_reason = "WebM";
    } else {
        out->can_thumb = true;
        out->thumb_disabled_reason = NULL;
    }
}

void ytdlp_resolve_effective_opts(kdown_quality_t q,
                                  const kdown_dl_opts_t *opts,
                                  const kdown_picker_info_t *info,
                                  bool has_ffmpeg,
                                  kdown_effective_opts_t *out) {
    if (!out) return;
    memset(out, 0, sizeof(*out));
    if (!opts) return;

    out->video_fmt = has_ffmpeg ? opts->video_fmt : VID_FMT_AUTO;
    out->audio_fmt = has_ffmpeg ? opts->audio_fmt : AUD_FMT_ORIG;

    bool eff_audio = (q == QUAL_AUDIO);
    out->is_webm = (!eff_audio &&
                    ((has_ffmpeg && opts->video_fmt == VID_FMT_WEBM) ||
                     (out->video_fmt == VID_FMT_AUTO && info && info->all_webm)));

    /* Subtitles */
    bool allow_subs = !eff_audio;
    if (info && !info->can_subs) allow_subs = false;
    if (allow_subs && opts->sub_mode != SUB_OFF) {
        if (opts->sub_mode == SUB_EMBED && !has_ffmpeg) {
            out->sub_mode = SUB_SAVE;
        } else {
            out->sub_mode = opts->sub_mode;
        }

        if (info && info->sub_lang_count > 0) {
            if (opts->sub_lang[0] && strcasecmp(opts->sub_lang, "all") == 0) {
                snprintf(out->sub_lang, sizeof(out->sub_lang), "all");
                snprintf(out->sub_lang_label, sizeof(out->sub_lang_label), "All");
                out->write_manual = info->any_manual_subs;
                out->write_auto = info->any_auto_subs;
            } else {
                int match = -1;
                if (opts->sub_lang[0]) {
                    for (size_t i = 0; i < info->sub_lang_count; i++) {
                        if (strcasecmp(info->sub_langs[i], opts->sub_lang) == 0) {
                            match = (int)i;
                            break;
                        }
                    }
                }
                if (match < 0) match = 0; /* auto-pick best detected real language */
                snprintf(out->sub_lang, sizeof(out->sub_lang), "%s", info->sub_langs[match]);
                snprintf(out->sub_lang_label, sizeof(out->sub_lang_label), "%s", info->sub_langs[match]);
                out->sub_lang_is_auto = info->sub_lang_is_auto[match];
                if (out->sub_lang_is_auto) {
                    out->write_auto = true;
                    out->write_manual = false;
                } else {
                    out->write_manual = true;
                    /* Also allow auto fallback only if another selected video has auto-only */
                    out->write_auto = (info->selected_count > 1 && info->any_auto_subs);
                }
            }
        } else {
            /* Legacy/unknown probe (no lang list yet) */
            if (opts->sub_lang[0] && strcasecmp(opts->sub_lang, "all") == 0) {
                snprintf(out->sub_lang, sizeof(out->sub_lang), "all");
                snprintf(out->sub_lang_label, sizeof(out->sub_lang_label), "All");
            } else if (opts->sub_lang[0] && !is_ignored_sub_lang(opts->sub_lang)) {
                snprintf(out->sub_lang, sizeof(out->sub_lang), "%s", opts->sub_lang);
                snprintf(out->sub_lang_label, sizeof(out->sub_lang_label), "%s", opts->sub_lang);
            } else {
                snprintf(out->sub_lang, sizeof(out->sub_lang), "en.*,id.*");
                out->sub_lang_label[0] = '\0';
            }
            out->write_manual = (!info || !info->sub_known || info->any_manual_subs);
            out->write_auto = (!info || !info->sub_known || info->any_auto_subs);
        }
    } else {
        out->sub_mode = SUB_OFF;
    }

    out->embed_metadata = opts->embed_metadata && has_ffmpeg;
    bool thumb_ok = has_ffmpeg && !out->is_webm;
    if (info && info->thumb_known && !info->any_thumbnail) thumb_ok = false;
    out->embed_thumbnail = opts->embed_thumbnail && thumb_ok;
}

void ytdlp_cycle_sub_lang(const kdown_picker_info_t *info,
                          char *sub_lang, size_t cap) {
    if (!info || !sub_lang || cap < 4 || info->sub_lang_count == 0) return;
    if (info->sub_lang_count == 1) {
        snprintf(sub_lang, cap, "%s", info->sub_langs[0]);
        return;
    }
    /* Cycle: lang[0] -> lang[1] -> ... -> lang[n-1] -> "all" -> lang[0] */
    if (sub_lang[0] && strcasecmp(sub_lang, "all") == 0) {
        snprintf(sub_lang, cap, "%s", info->sub_langs[0]);
        return;
    }
    int cur = -1;
    if (sub_lang[0]) {
        for (size_t i = 0; i < info->sub_lang_count; i++) {
            if (strcasecmp(info->sub_langs[i], sub_lang) == 0) {
                cur = (int)i;
                break;
            }
        }
    }
    if (cur < 0) {
        /* Default was index 0, so advance to index 1 */
        snprintf(sub_lang, cap, "%s", info->sub_langs[1]);
    } else if ((size_t)(cur + 1) < info->sub_lang_count) {
        snprintf(sub_lang, cap, "%s", info->sub_langs[cur + 1]);
    } else {
        snprintf(sub_lang, cap, "all");
    }
}

void ytdlp_candidate_resolve_sub_lang(const kdown_candidate_t *cand,
                                      const char *requested,
                                      char *out, size_t cap) {
    if (!out || cap == 0) return;
    out[0] = '\0';
    if (!cand) return;
    if (requested && strcasecmp(requested, "all") == 0) {
        snprintf(out, cap, "all");
        return;
    }
    if (requested && requested[0] && !is_ignored_sub_lang(requested)) {
        if (!cand->sub_known ||
            sub_lang_list_contains(cand->manual_langs, cand->manual_lang_count, requested) ||
            sub_lang_list_contains(cand->auto_langs, cand->auto_lang_count, requested)) {
            snprintf(out, cap, "%s", requested);
            return;
        }
    }
    if (cand->manual_lang_count > 0) {
        snprintf(out, cap, "%s", cand->manual_langs[0]);
    } else if (cand->auto_lang_count > 0) {
        snprintf(out, cap, "%s", cand->auto_langs[0]);
    } else if (!cand->sub_known) {
        snprintf(out, cap, "en.*,id.*");
    }
}

int ytdlp_picker_max_height(const kdown_state_t *st, bool *out_audio_only) {
    kdown_picker_info_t info;
    ytdlp_compute_picker_info(st, st ? st->quality : QUAL_BEST,
                              st ? st->dl_opts.video_fmt : VID_FMT_AUTO,
                              st ? st->has_ffmpeg : false, &info);
    if (out_audio_only) *out_audio_only = info.audio_only;
    return info.max_height;
}

bool ytdlp_quality_available(kdown_quality_t q, int max_height, bool audio_only) {
    if (q == QUAL_BEST || q == QUAL_AUDIO) return true;
    int cap = ytdlp_quality_max_height(q);
    if (cap <= 0) return false;
    if (audio_only) return false;
    if (max_height <= 0) return true; /* Unknown height -> graceful fallback */
    return cap <= max_height;
}

kdown_quality_t ytdlp_clamp_quality(kdown_quality_t q, int max_height, bool audio_only) {
    if (q < QUAL_COUNT && ytdlp_quality_available(q, max_height, audio_only)) {
        return q;
    }
    return QUAL_BEST;
}

void ytdlp_candidate_rename_suffix_ex(const kdown_candidate_t *cand,
                                      kdown_quality_t q,
                                      const kdown_dl_opts_t *opts,
                                      char *out_ext, size_t out_cap) {
    if (!out_ext || out_cap == 0) return;
    out_ext[0] = '\0';
    if (!cand || cand->kind != DL_KIND_MEDIA) return;

    char norm[KDOWN_MAX_EXT];
    norm[0] = '\0';
    bool from_url = false;
    if (!normalize_media_ext(cand->ext, norm, sizeof(norm))) {
        if (extract_url_media_ext(cand->url, norm, sizeof(norm))) {
            from_url = true;
        }
    }
    if (norm[0] && is_known_image_ext(norm)) {
        snprintf(out_ext, out_cap, ".%s", norm);
        return;
    }

    if (opts) {
        if (q == QUAL_AUDIO) {
            const char *aext = kdown_audio_fmt_ext(opts->audio_fmt);
            if (aext[0]) {
                snprintf(out_ext, out_cap, ".%s", aext);
                return;
            }
        } else {
            const char *vext = kdown_video_fmt_ext(opts->video_fmt);
            if (vext[0]) {
                snprintf(out_ext, out_cap, ".%s", vext);
                return;
            }
        }
    }

    if (!norm[0]) return;

    bool audio_only = ytdlp_candidate_is_audio_only(cand);
    if (q == QUAL_AUDIO) {
        /* For videos, ba/b picks an audio stream whose container may differ from
         * the probed video container. Only lock when the candidate is audio-only. */
        if (audio_only && is_known_audio_ext(norm)) {
            snprintf(out_ext, out_cap, ".%s", norm);
        }
        return;
    }

    int qcap = ytdlp_quality_max_height(q);
    int ch = cand->max_height > 0 ? cand->max_height
                                  : parse_height_from_resolution(cand->format_summary);
    /* Container is exact when downloading Best, matching/exceeding max_height,
     * or referencing a direct media file URL. Lower height caps may select a
     * different container format before download, so omit the locked suffix. */
    if (q == QUAL_BEST || from_url || cand->source == CAND_SRC_DOM ||
        (ch > 0 && qcap >= ch)) {
        snprintf(out_ext, out_cap, ".%s", norm);
    }
}

void ytdlp_candidate_rename_suffix(const kdown_candidate_t *cand,
                                   kdown_quality_t q,
                                   char *out_ext, size_t out_cap) {
    ytdlp_candidate_rename_suffix_ex(cand, q, NULL, out_ext, out_cap);
}

static int parse_fps_int(const char *s) {
    if (!s || !*s || is_na_field(s)) return 0;
    while (*s && isspace((unsigned char)*s)) s++;
    if (!isdigit((unsigned char)*s)) return 0;
    char *end = NULL;
    errno = 0;
    double v = strtod(s, &end);
    if (end == s || errno != 0 || !isfinite(v) || v <= 0.0 || v > 1000.0) return 0;
    return (int)(v + 0.5);
}

static uint64_t parse_filesize_bytes(const char *s) {
    if (!s || !*s || is_na_field(s)) return 0;
    while (*s && isspace((unsigned char)*s)) s++;
    if (!isdigit((unsigned char)*s)) return 0;
    char *end = NULL;
    errno = 0;
    unsigned long long v = strtoull(s, &end, 10);
    if (end == s || errno != 0 || v == 0) return 0;
    /* Ignore trailing ".0" from float prints */
    if (*end == '.') {
        end++;
        while (isdigit((unsigned char)*end)) end++;
    }
    while (*end && isspace((unsigned char)*end)) end++;
    if (*end != '\0') return 0;
    return (uint64_t)v;
}

static void format_filesize_str(uint64_t bytes, char *out, size_t cap) {
    if (!out || cap == 0) return;
    out[0] = '\0';
    if (bytes == 0) return;
    double b = (double)bytes;
    if (b >= 1024.0 * 1024.0 * 1024.0) {
        snprintf(out, cap, "%.1f GiB", b / (1024.0 * 1024.0 * 1024.0));
    } else if (b >= 1024.0 * 1024.0) {
        snprintf(out, cap, "%.1f MiB", b / (1024.0 * 1024.0));
    } else if (b >= 1024.0) {
        snprintf(out, cap, "%.0f KiB", b / 1024.0);
    } else {
        snprintf(out, cap, "%llu B", (unsigned long long)bytes);
    }
}

static void normalize_codec_label(const char *raw, char *out, size_t cap) {
    if (!out || cap == 0) return;
    out[0] = '\0';
    if (!raw || !*raw || is_na_field(raw) || strcasecmp(raw, "none") == 0) return;
    char tmp[64];
    trim_copy(raw, tmp, sizeof(tmp));
    if (!tmp[0] || is_na_field(tmp) || strcasecmp(tmp, "none") == 0) return;

    if (strncasecmp(tmp, "av01", 4) == 0 || strcasecmp(tmp, "av1") == 0) {
        snprintf(out, cap, "AV1");
    } else if (strncasecmp(tmp, "vp09", 4) == 0 || strncasecmp(tmp, "vp9", 3) == 0) {
        snprintf(out, cap, "VP9");
    } else if (strncasecmp(tmp, "vp08", 4) == 0 || strncasecmp(tmp, "vp8", 3) == 0) {
        snprintf(out, cap, "VP8");
    } else if (strncasecmp(tmp, "avc1", 4) == 0 || strcasecmp(tmp, "h264") == 0 ||
               strncasecmp(tmp, "h.264", 5) == 0) {
        snprintf(out, cap, "H.264");
    } else if (strncasecmp(tmp, "hev1", 4) == 0 || strncasecmp(tmp, "hvc1", 4) == 0 ||
               strcasecmp(tmp, "hevc") == 0 || strcasecmp(tmp, "h265") == 0 ||
               strncasecmp(tmp, "h.265", 5) == 0) {
        snprintf(out, cap, "H.265");
    } else {
        /* Copy short prefix up to first '.' or max 10 chars, filtering non-printables */
        size_t w = 0;
        for (size_t i = 0; tmp[i] && tmp[i] != '.' && w + 1 < cap && w < 10; i++) {
            unsigned char ch = (unsigned char)tmp[i];
            if (ch >= 0x21 && ch < 0x7f) out[w++] = (char)ch;
        }
        out[w] = '\0';
    }
}

static void append_detail(char *out, size_t cap, size_t *pos, const char *part) {
    if (!out || !pos || !part || !part[0] || *pos + 1 >= cap) return;
    int n = snprintf(out + *pos, cap - *pos, "%s%s", *pos > 0 ? " \xC2\xB7 " : "", part);
    if (n > 0) {
        size_t adv = (size_t)n;
        if (*pos + adv >= cap) *pos = cap - 1;
        else *pos += adv;
    }
}

void ytdlp_format_candidate_detail(const kdown_candidate_t *cand,
                                   char *out, size_t cap) {
    if (!out || cap == 0) return;
    out[0] = '\0';
    if (!cand) return;

    size_t pos = 0;
    if (cand->format_summary[0]) {
        append_detail(out, cap, &pos, cand->format_summary);
    } else if (cand->max_height > 0) {
        char hbuf[24];
        snprintf(hbuf, sizeof(hbuf), "%dp", cand->max_height);
        append_detail(out, cap, &pos, hbuf);
    }
    if (cand->fps > 0) {
        char fbuf[24];
        snprintf(fbuf, sizeof(fbuf), "%dfps", cand->fps);
        append_detail(out, cap, &pos, fbuf);
    }
    if (cand->codec[0]) {
        append_detail(out, cap, &pos, cand->codec);
    }
    if (cand->ext[0]) {
        char ebuf[KDOWN_MAX_EXT];
        size_t i = 0;
        for (; cand->ext[i] && i + 1 < sizeof(ebuf); i++) {
            ebuf[i] = (char)toupper((unsigned char)cand->ext[i]);
        }
        ebuf[i] = '\0';
        append_detail(out, cap, &pos, ebuf);
    }
    if (cand->size_str[0]) {
        append_detail(out, cap, &pos, cand->size_str);
    }
    if (pos == 0 && cand->url[0]) {
        snprintf(out, cap, "%s", cand->url);
    }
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

    /* Fields: title \t webpage_url \t url \t duration_string \t resolution \t id
     *         [\t height [\t ext [\t fps [\t vcodec [\t filesize
     *         [\t fmt_id [\t thumbnail [\t _type]]]]]]]] */
    char *f[14] = {0};
    size_t nf = split_tabs(buf, f, 14);
    if (nf < 2) return false;

    memset(out, 0, sizeof(*out));
    out->source = CAND_SRC_YTDLP;
    out->kind = DL_KIND_MEDIA;

    const char *raw_title  = f[0];
    const char *raw_wurl   = (nf > 1) ? f[1] : "";
    const char *raw_url    = (nf > 2) ? f[2] : "";
    const char *raw_dur    = (nf > 3) ? f[3] : "";
    const char *raw_res    = (nf > 4) ? f[4] : "";
    const char *raw_id     = (nf > 5) ? f[5] : "";
    const char *raw_h      = (nf > 6) ? f[6] : "";
    const char *raw_ext    = (nf > 7) ? f[7] : "";
    const char *raw_fps    = (nf > 8) ? f[8] : "";
    const char *raw_codec  = (nf > 9) ? f[9] : "";
    const char *raw_size   = (nf > 10) ? f[10] : "";
    const char *raw_fmt_id = (nf > 11) ? f[11] : "";
    const char *raw_thumb  = (nf > 12) ? f[12] : "";
    const char *raw_type   = (nf > 13) ? f[13] : "";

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
    out->max_height = parse_height_int(raw_h);
    if (out->max_height == 0 && out->format_summary[0]) {
        out->max_height = parse_height_from_resolution(out->format_summary);
    }
    if (!normalize_media_ext(raw_ext, out->ext, sizeof(out->ext))) {
        if (!extract_url_media_ext(out->url, out->ext, sizeof(out->ext))) {
            extract_url_media_ext(raw_url, out->ext, sizeof(out->ext));
        }
    }
    out->fps = parse_fps_int(raw_fps);
    normalize_codec_label(raw_codec, out->codec, sizeof(out->codec));
    out->filesize_bytes = parse_filesize_bytes(raw_size);
    format_filesize_str(out->filesize_bytes, out->size_str, sizeof(out->size_str));

    if (nf >= 12) {
        bool is_flat = (nf > 13 &&
                        (strcmp(raw_type, "url") == 0 ||
                         strcmp(raw_type, "playlist") == 0));
        bool full_info = !is_flat &&
                         (!is_na_field(raw_fmt_id) ||
                          (nf > 13 && strcmp(raw_type, "video") == 0));
        if (full_info) {
            out->sub_known = true;
            out->thumb_known = true;
        }
        if (nf > 12 && !is_flat && (full_info || !is_na_field(raw_thumb))) {
            out->thumb_known = true;
            out->has_thumbnail = (!is_na_field(raw_thumb) && ytdlp_is_valid_url(raw_thumb));
        }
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

    /* 1. Structured progress template:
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

    /* 2. Fallback standard yt-dlp line */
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
    p->line_overflow = false;
    p->last_cand_valid = false;
    p->last_cand_is_flat = false;
    sub_scan_reset(&p->sub_scan);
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
                       const char *const *extra_media, size_t extra_count,
                       const kdown_privacy_t *priv) {
    if (!p || !st || !ytdlp_is_valid_url(url)) return false;

    char proxy_buf[KDOWN_MAX_URL];
    bool use_proxy = false;
    char priv_err[KDOWN_MAX_TITLE];
    if (!dl_privacy_validate(priv, url, proxy_buf, sizeof(proxy_buf),
                             &use_proxy, priv_err, sizeof(priv_err))) {
        snprintf(st->probe_err, sizeof(st->probe_err), "%s",
                 priv_err[0] ? priv_err : "Privacy block");
        return false;
    }

    ytdlp_probe_cancel(p);
    kdown_state_clear_candidates(st);
    st->probe_err[0] = '\0';
    st->picker_kind = DL_KIND_MEDIA;
    snprintf(st->probe_url, sizeof(st->probe_url), "%s", url);
    if (page_title && *page_title) {
        snprintf(st->probe_title, sizeof(st->probe_title), "%s", page_title);
    } else {
        st->probe_title[0] = '\0';
    }

    p->extra_count = 0;
    p->last_err[0] = '\0';
    memset(p->cand_is_gif, 0, sizeof(p->cand_is_gif));
    for (size_t i = 0; i < extra_count && p->extra_count < KDOWN_MAX_EXTRA_MEDIA; i++) {
        if (extra_media && extra_media[i] && ytdlp_is_valid_url(extra_media[i])) {
            if (rules_is_image_ref(NULL, extra_media[i], NULL, 0) ||
                rules_is_gif_url(extra_media[i])) {
                continue;
            }
            snprintf(p->extra_urls[p->extra_count], KDOWN_MAX_URL, "%s", extra_media[i]);
            p->extra_count++;
        }
    }

    char *argv[24];
    int argc = 0;
    argv[argc++] = "yt-dlp";
    argv[argc++] = "--flat-playlist";
    argv[argc++] = "--no-warnings";
    argv[argc++] = "--no-colors";
    argv[argc++] = "--no-cookies";
    argv[argc++] = "--socket-timeout";
    argv[argc++] = "15";
    if (use_proxy && proxy_buf[0]) {
        argv[argc++] = "--proxy";
        argv[argc++] = proxy_buf;
    }
    argv[argc++] = "--print";
    argv[argc++] = "KDOWN_ITEM\t%(title)s\t%(webpage_url)s\t%(url)s\t%(duration_string)s\t%(resolution)s\t%(id)s\t%(height)s\t%(ext)s\t%(fps)s\t%(vcodec)s\t%(filesize,filesize_approx)s\t%(formats.0.format_id)s\t%(thumbnail,thumbnails.-1.url)s\t%(_type)s";
    argv[argc++] = "--print";
    argv[argc++] = "KDOWN_SUBS\t%(subtitles)j";
    argv[argc++] = "--print";
    argv[argc++] = "KDOWN_AUTOSUBS\t%(automatic_captions)j";
    argv[argc++] = "--";
    argv[argc++] = (char *)url;
    argv[argc] = NULL;

    int fd = -1;
    pid_t pid = spawn_with_pipe(argv, &fd);
    if (pid < 0) {
        snprintf(st->probe_err, sizeof(st->probe_err), "Failed to spawn yt-dlp");
        return false;
    }

    p->pid = pid;
    p->pipe_fd = fd;
    p->line_len = 0;
    p->line_overflow = false;
    p->last_cand_valid = false;
    p->last_cand_is_flat = false;
    p->last_cand_idx = 0;
    sub_scan_reset(&p->sub_scan);
    p->active = true;
    st->mode = MODE_PROBING;
    return true;
}

static bool probe_line_raw_url_is_gif(const char *line) {
    if (!line || strncmp(line, "KDOWN_ITEM\t", 11) != 0) return false;
    char buf[4096];
    snprintf(buf, sizeof(buf), "%s", line + 11);
    size_t blen = strlen(buf);
    while (blen > 0 && (buf[blen - 1] == '\n' || buf[blen - 1] == '\r')) {
        buf[--blen] = '\0';
    }
    char *f[8] = {0};
    size_t nf = split_tabs(buf, f, 8);
    if (nf > 2 && !is_na_field(f[2]) &&
        (rules_is_image_ref(NULL, f[2], NULL, 0) || rules_is_gif_url(f[2]))) {
        return true;
    }
    if (nf > 7 && !is_na_field(f[7]) && is_known_image_ext(f[7])) {
        return true;
    }
    return false;
}

static void resolve_cand_dir(const kdown_settings_t *settings,
                             const kdown_candidate_t *cand,
                             bool force_gif,
                             kdown_quality_t quality,
                             char *out_dir, size_t out_dir_cap,
                             char *out_label, size_t out_label_cap) {
    char synth[KDOWN_MAX_TITLE];
    const char *fname = cand->filename[0] ? cand->filename : NULL;
    if (!fname) {
        if (is_known_image_ext(cand->ext)) {
            snprintf(synth, sizeof(synth), "image.%s", cand->ext);
            fname = synth;
        } else if (force_gif) {
            snprintf(synth, sizeof(synth), "image.gif");
            fname = synth;
        }
    }
    rules_resolve_dir(settings, cand->kind, quality, fname, cand->url,
                      out_dir, out_dir_cap, out_label, out_label_cap);
}

static void process_probe_line(ytdlp_probe_t *p, kdown_state_t *st, const char *line) {
    kdown_candidate_t cand;
    if (ytdlp_parse_probe_line(line, st->probe_url, &cand)) {
        bool is_gif = ytdlp_candidate_is_gif(&cand) || probe_line_raw_url_is_gif(line);
        resolve_cand_dir(&st->settings, &cand, is_gif, st->quality,
                         cand.dest_dir, sizeof(cand.dest_dir),
                         cand.rule_label, sizeof(cand.rule_label));
        kdown_state_add_candidate(st, &cand);
        p->last_cand_valid = false;
        p->last_cand_is_flat = false;
        for (size_t i = st->cand_count; i > 0; i--) {
            if (strcmp(st->cands[i - 1].url, cand.url) == 0) {
                p->last_cand_valid = true;
                p->last_cand_idx = i - 1;
                p->last_cand_is_flat = (!cand.sub_known && !cand.thumb_known);
                if (i - 1 < KDOWN_MAX_CANDIDATES) {
                    p->cand_is_gif[i - 1] = is_gif;
                }
                break;
            }
        }
    } else if (p->last_cand_valid && p->last_cand_idx < st->cand_count &&
               !p->last_cand_is_flat &&
               ytdlp_parse_subs_line(line, &st->cands[p->last_cand_idx])) {
        /* Parsed short subs line */
    } else if (strncmp(line, "ERROR:", 6) == 0) {
        trim_copy(line + 6, p->last_err, sizeof(p->last_err));
    }
}

bool ytdlp_probe_poll(ytdlp_probe_t *p, kdown_state_t *st, bool *finished) {
    if (finished) *finished = false;
    if (!p || !st || !p->active || p->pipe_fd < 0) return false;

    bool changed = false;
    bool eof = false;
    char rbuf[4096];

    for (;;) {
        ssize_t n = read(p->pipe_fd, rbuf, sizeof(rbuf));
        if (n > 0) {
            for (ssize_t i = 0; i < n; i++) {
                char c = rbuf[i];
                if (c == '\n' || c == '\r') {
                    if (p->sub_scan.active) {
                        if (p->last_cand_valid && p->last_cand_idx < st->cand_count) {
                            kdown_candidate_t *target = &st->cands[p->last_cand_idx];
                            sub_scan_flush_pending(&p->sub_scan, target, false);
                            if (!p->last_cand_is_flat || ytdlp_candidate_has_subs(target)) {
                                target->sub_known = true;
                            }
                        }
                        sub_scan_reset(&p->sub_scan);
                        p->line_len = 0;
                        p->line_overflow = false;
                        changed = true;
                    } else if (p->line_len > 0) {
                        p->line_buf[p->line_len] = '\0';
                        if (!p->line_overflow) {
                            process_probe_line(p, st, p->line_buf);
                        }
                        p->line_len = 0;
                        p->line_overflow = false;
                        changed = true;
                    }
                } else if (p->sub_scan.active) {
                    kdown_candidate_t *target =
                        (p->last_cand_valid && p->last_cand_idx < st->cand_count)
                        ? &st->cands[p->last_cand_idx] : NULL;
                    sub_scan_feed(&p->sub_scan, c, target);
                } else if (!p->line_overflow) {
                    if (p->line_len + 1 < sizeof(p->line_buf)) {
                        p->line_buf[p->line_len++] = c;
                        if (c == '\t' && p->line_len == 11 &&
                            memcmp(p->line_buf, "KDOWN_SUBS\t", 11) == 0) {
                            sub_scan_start(&p->sub_scan, false);
                            p->line_len = 0;
                        } else if (c == '\t' && p->line_len == 15 &&
                                   memcmp(p->line_buf, "KDOWN_AUTOSUBS\t", 15) == 0) {
                            sub_scan_start(&p->sub_scan, true);
                            p->line_len = 0;
                        }
                    } else {
                        p->line_overflow = true;
                    }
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
        if (p->sub_scan.active) {
            if (p->last_cand_valid && p->last_cand_idx < st->cand_count) {
                kdown_candidate_t *target = &st->cands[p->last_cand_idx];
                sub_scan_flush_pending(&p->sub_scan, target, false);
                if (!p->last_cand_is_flat || ytdlp_candidate_has_subs(target)) {
                    target->sub_known = true;
                }
            }
            sub_scan_reset(&p->sub_scan);
            p->line_len = 0;
            p->line_overflow = false;
        } else if (p->line_len > 0 && !p->line_overflow) {
            p->line_buf[p->line_len] = '\0';
            process_probe_line(p, st, p->line_buf);
            p->line_len = 0;
        }
        p->line_overflow = false;

        close(p->pipe_fd);
        p->pipe_fd = -1;
        int wstatus = 0;
        if (p->pid > 0) {
            pid_t r = waitpid_eintr(p->pid, &wstatus, WNOHANG);
            if (r == 0) {
                waitpid_eintr(p->pid, &wstatus, 0);
            }
            p->pid = 0;
        }
        p->active = false;

        for (size_t i = 0; i < p->extra_count; i++) {
            if (rules_is_image_ref(NULL, p->extra_urls[i], NULL, 0) ||
                rules_is_gif_url(p->extra_urls[i])) {
                continue;
            }
            kdown_candidate_t dom;
            memset(&dom, 0, sizeof(dom));
            snprintf(dom.url, sizeof(dom.url), "%s", p->extra_urls[i]);
            title_from_url(p->extra_urls[i], dom.title, sizeof(dom.title));
            snprintf(dom.format_summary, sizeof(dom.format_summary), "page media");
            extract_url_media_ext(dom.url, dom.ext, sizeof(dom.ext));
            dom.source = CAND_SRC_DOM;
            dom.kind = DL_KIND_MEDIA;
            resolve_cand_dir(&st->settings, &dom, false, st->quality,
                             dom.dest_dir, sizeof(dom.dest_dir),
                             dom.rule_label, sizeof(dom.rule_label));
            kdown_state_add_candidate(st, &dom);
        }

        size_t real_videos = 0;
        size_t gif_cands = 0;
        for (size_t i = 0; i < st->cand_count; i++) {
            bool is_gif = (i < KDOWN_MAX_CANDIDATES && p->cand_is_gif[i]) ||
                          ytdlp_candidate_is_gif(&st->cands[i]);
            if (is_gif) gif_cands++;
            else real_videos++;
        }
        if (real_videos > 0 && gif_cands > 0) {
            size_t w = 0;
            for (size_t i = 0; i < st->cand_count; i++) {
                bool is_gif = (i < KDOWN_MAX_CANDIDATES && p->cand_is_gif[i]) ||
                              ytdlp_candidate_is_gif(&st->cands[i]);
                if (!is_gif) {
                    if (w != i) st->cands[w] = st->cands[i];
                    if (w < KDOWN_MAX_CANDIDATES) p->cand_is_gif[w] = false;
                    w++;
                }
            }
            st->cand_count = w;
        }

        if (st->cand_count > 0) {
            st->cands[0].selected = true;
            st->cand_sel = 0;
            st->cand_scroll = 0;
            st->probe_err[0] = '\0';
            st->picker_kind = DL_KIND_MEDIA;
            st->mode = MODE_PICKER;
            bool audio_only = false;
            int max_h = ytdlp_picker_max_height(st, &audio_only);
            st->quality = ytdlp_clamp_quality(st->quality, max_h, audio_only);
        } else {
            /* Only fall back to direct file download if the URL actually looks
             * like a downloadable file (never offer raw HTML webpages like GitHub). */
            bool is_direct_file = st->probe_url[0] &&
                rules_detect_kind(&st->settings, st->probe_url, NULL, NULL) == DL_KIND_FILE;
            if (is_direct_file) {
                if (p->last_err[0]) {
                    snprintf(st->probe_err, sizeof(st->probe_err), "%s", p->last_err);
                } else {
                    snprintf(st->probe_err, sizeof(st->probe_err),
                             "Not a media page - offering direct file download");
                }
                kdown_candidate_t filec;
                memset(&filec, 0, sizeof(filec));
                snprintf(filec.url, sizeof(filec.url), "%s", st->probe_url);
                rules_filename_from_url(st->probe_url, filec.filename, sizeof(filec.filename));
                if (st->probe_title[0]) {
                    snprintf(filec.title, sizeof(filec.title), "%s", st->probe_title);
                } else {
                    snprintf(filec.title, sizeof(filec.title), "%s", filec.filename);
                }
                snprintf(filec.format_summary, sizeof(filec.format_summary), "direct file");
                filec.source = CAND_SRC_FILE;
                filec.kind = DL_KIND_FILE;
                filec.selected = true;
                rules_resolve_dir(&st->settings, DL_KIND_FILE, QUAL_BEST,
                                  filec.filename, filec.url,
                                  filec.dest_dir, sizeof(filec.dest_dir),
                                  filec.rule_label, sizeof(filec.rule_label));
                kdown_state_add_candidate(st, &filec);
                st->cand_sel = 0;
                st->cand_scroll = 0;
                st->picker_kind = DL_KIND_FILE;
                st->mode = MODE_PICKER;
            } else {
                if (p->last_err[0]) {
                    snprintf(st->probe_err, sizeof(st->probe_err), "%s", p->last_err);
                } else {
                    snprintf(st->probe_err, sizeof(st->probe_err),
                             "No videos found on page");
                }
                st->mode = MODE_DOWNLOADS;
            }
        }

        if (finished) *finished = true;
        changed = true;
    }

    return changed;
}

/* ---- Non-blocking Downloads ---- */

static bool argv_push(ytdlp_argv_t *a, const char *arg) {
    if (!a || !arg || a->argc + 1 >= (int)(sizeof(a->argv) / sizeof(a->argv[0]))) {
        return false;
    }
    a->argv[a->argc++] = (char *)arg;
    return true;
}

bool ytdlp_build_dl_argv(const kdown_dl_t *dl, bool has_ffmpeg,
                         bool use_proxy, const char *proxy_url,
                         const char *home_arg, const char *temp_arg,
                         const char *out_tmpl,
                         ytdlp_argv_t *out,
                         char *err_buf, size_t err_cap) {
    if (!dl || !out) return false;
    memset(out, 0, sizeof(*out));
    if (err_buf && err_cap > 0) err_buf[0] = '\0';

    const kdown_dl_opts_t *opts = &dl->opts;
    bool is_image = is_known_image_ext(dl->probed_ext) ||
                    rules_is_image_ref(dl->filename, dl->url, NULL, 0) ||
                    rules_is_gif_url(dl->url);
    if (!is_image && dl->quality == QUAL_AUDIO && opts->audio_fmt != AUD_FMT_ORIG && !has_ffmpeg) {
        if (err_buf && err_cap > 0) {
            snprintf(err_buf, err_cap, "ffmpeg is required to convert audio to %s",
                     kdown_audio_fmt_label(opts->audio_fmt));
        }
        return false;
    }

    const char *fmt = ytdlp_format_for_quality(dl->quality, has_ffmpeg);

    bool ok = argv_push(out, "yt-dlp") &&
              argv_push(out, "--newline") &&
              argv_push(out, "--progress") &&
              argv_push(out, "--no-colors") &&
              argv_push(out, "--no-playlist") &&
              argv_push(out, "--no-cookies") &&
              argv_push(out, "--progress-template") &&
              argv_push(out, "download:KDOWN_PROG\t%(progress._percent_str)s\t%(progress._speed_str)s\t%(progress._eta_str)s\t%(progress._total_bytes_str)s\t%(progress._total_bytes_estimate_str)s\t%(info.title)s");

    if (ok && home_arg && home_arg[0]) {
        ok = argv_push(out, "-P") && argv_push(out, home_arg);
    }
    if (ok && temp_arg && temp_arg[0]) {
        ok = argv_push(out, "-P") && argv_push(out, temp_arg);
    }
    if (ok && out_tmpl && out_tmpl[0]) {
        ok = argv_push(out, "-o") && argv_push(out, out_tmpl);
    }
    bool is_audio = (!is_image && dl->quality == QUAL_AUDIO);
    bool is_webm = (!is_image && !is_audio &&
                    ((has_ffmpeg && opts->video_fmt == VID_FMT_WEBM) ||
                     (opts->video_fmt == VID_FMT_AUTO && dl->probed_ext[0] &&
                      strcasecmp(dl->probed_ext, "webm") == 0)));

    if (ok && !is_image) {
        ok = argv_push(out, "-f") && argv_push(out, fmt);
    }

    if (ok && is_audio) {
        const char *aext = kdown_audio_fmt_ext(opts->audio_fmt);
        if (aext[0] && has_ffmpeg) {
            ok = argv_push(out, "-x") &&
                 argv_push(out, "--audio-format") &&
                 argv_push(out, aext);
        }
    } else if (ok && !is_image) {
        const char *vext = kdown_video_fmt_ext(opts->video_fmt);
        if (vext[0] && has_ffmpeg) {
            ok = argv_push(out, "--merge-output-format") &&
                 argv_push(out, vext);
        }
    }

    bool dl_has_subs = dl->has_manual_subs || dl->has_auto_subs;
    bool allow_subs = (!is_image && !is_audio && opts->sub_mode != SUB_OFF &&
                       (!dl->sub_known || dl_has_subs));
    if (ok && allow_subs) {
        bool write_manual = !dl->sub_known || dl->has_manual_subs;
        bool write_auto = !dl->sub_known || dl->has_auto_subs;
        if (write_manual) ok = ok && argv_push(out, "--write-subs");
        if (write_auto) ok = ok && argv_push(out, "--write-auto-subs");

        if (opts->sub_lang[0] && strcasecmp(opts->sub_lang, "all") == 0) {
            snprintf(out->sub_lang_arg, sizeof(out->sub_lang_arg), "all,-live_chat,-danmaku");
        } else if (opts->sub_lang[0] &&
                   (strcmp(opts->sub_lang, "en.*,id.*") == 0 ||
                    !is_ignored_sub_lang(opts->sub_lang))) {
            snprintf(out->sub_lang_arg, sizeof(out->sub_lang_arg), "%s", opts->sub_lang);
        } else {
            snprintf(out->sub_lang_arg, sizeof(out->sub_lang_arg), "en.*,id.*");
        }
        ok = ok && argv_push(out, "--sub-langs") && argv_push(out, out->sub_lang_arg);

        if (ok && has_ffmpeg) {
            if (opts->sub_mode == SUB_SAVE) {
                ok = argv_push(out, "--convert-subs") && argv_push(out, "srt");
            } else if (opts->sub_mode == SUB_EMBED) {
                if (is_webm) {
                    /* WebM only embeds WebVTT reliably; never force --convert-subs srt */
                    ok = argv_push(out, "--sub-format") && argv_push(out, "vtt/best");
                }
                ok = ok && argv_push(out, "--embed-subs");
            }
        }
    }

    if (ok && opts->embed_metadata && has_ffmpeg && !is_image) {
        ok = argv_push(out, "--embed-metadata");
    }
    bool thumb_allowed = has_ffmpeg && !is_image && !is_webm && (!dl->thumb_known || dl->has_thumbnail);
    if (ok && opts->embed_thumbnail && thumb_allowed) {
        ok = argv_push(out, "--embed-thumbnail");
    }
    if (ok && use_proxy && proxy_url && proxy_url[0]) {
        ok = argv_push(out, "--proxy") && argv_push(out, proxy_url);
    }
    if (ok) {
        ok = argv_push(out, "--") && argv_push(out, dl->url);
    }
    if (!ok) {
        if (err_buf && err_cap > 0) {
            snprintf(err_buf, err_cap, "Too many yt-dlp arguments");
        }
        return false;
    }
    out->argv[out->argc] = NULL;
    return true;
}

bool ytdlp_dl_start(kdown_dl_t *dl, bool has_ffmpeg, const kdown_privacy_t *priv) {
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

    /* Isolated temp directory for zero-garbage cleanup on cancel/error */
    int tn = snprintf(dl->tmp_dir, sizeof(dl->tmp_dir), "%s/.kdown-tmp-%u",
                      dir, (unsigned)dl->id);
    if (tn <= 0 || (size_t)tn >= sizeof(dl->tmp_dir) || !config_mkdir_p(dl->tmp_dir)) {
        dl->tmp_dir[0] = '\0';
        dl->status = DL_ERROR;
        snprintf(dl->err_msg, sizeof(dl->err_msg), "Cannot create temp directory");
        return false;
    }

    char home_arg[KDOWN_MAX_PATH + 8];
    char temp_arg[KDOWN_MAX_PATH + 8];
    snprintf(home_arg, sizeof(home_arg), "home:%s", dir);
    snprintf(temp_arg, sizeof(temp_arg), "temp:%s", dl->tmp_dir);

    char out_tmpl[KDOWN_MAX_TITLE * 2 + 16];
    out_tmpl[0] = '\0';
    if (dl->filename[0]) {
        char safe[KDOWN_MAX_TITLE];
        rules_sanitize_filename(dl->filename, safe, sizeof(safe));
        if (is_known_image_ext(dl->probed_ext) || rules_is_image_ref(safe, NULL, NULL, 0)) {
            char stem[KDOWN_MAX_TITLE];
            char ext[KDOWN_MAX_EXT + 2];
            rules_split_filename_ext(NULL, safe, stem, sizeof(stem), ext, sizeof(ext));
            if (stem[0] && ext[0] == '.' && is_known_image_ext(ext + 1)) {
                snprintf(safe, sizeof(safe), "%s", stem);
            }
        }
        size_t w = 0;
        for (size_t i = 0; safe[i] && w + 12 < sizeof(out_tmpl); i++) {
            if (safe[i] == '%') {
                out_tmpl[w++] = '%';
                out_tmpl[w++] = '%';
            } else {
                out_tmpl[w++] = safe[i];
            }
        }
        if (w > 0) {
            snprintf(out_tmpl + w, sizeof(out_tmpl) - w, ".%%(ext)s");
        }
    }

    ytdlp_argv_t cmd;
    char arg_err[KDOWN_MAX_TITLE];
    if (!ytdlp_build_dl_argv(dl, has_ffmpeg, use_proxy, proxy_buf,
                             home_arg, temp_arg, out_tmpl, &cmd,
                             arg_err, sizeof(arg_err))) {
        dl_rm_rf_temp_dir(dl->tmp_dir);
        dl->tmp_dir[0] = '\0';
        dl->status = DL_ERROR;
        snprintf(dl->err_msg, sizeof(dl->err_msg), "%s",
                 arg_err[0] ? arg_err : "Failed to prepare yt-dlp arguments");
        return false;
    }

    int fd = -1;
    pid_t pid = spawn_with_pipe(cmd.argv, &fd);
    if (pid < 0) {
        dl_rm_rf_temp_dir(dl->tmp_dir);
        dl->tmp_dir[0] = '\0';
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
            r = waitpid_eintr(dl->pid, &wstatus, WNOHANG);
            if (r == 0) {
                r = waitpid_eintr(dl->pid, &wstatus, 0);
            }
            dl->pid = 0;
        }

        /* Zero-garbage guarantee on both done and error */
        if (dl->tmp_dir[0]) {
            dl_rm_rf_temp_dir(dl->tmp_dir);
            dl->tmp_dir[0] = '\0';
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
    if (dl->pipe_fd >= 0) {
        close(dl->pipe_fd);
        dl->pipe_fd = -1;
    }
    if (dl->pid > 0) {
        dl_kill_and_reap(dl->pid);
        dl->pid = 0;
    }
    /* Zero-garbage guarantee on cancel */
    if (dl->tmp_dir[0]) {
        dl_rm_rf_temp_dir(dl->tmp_dir);
        dl->tmp_dir[0] = '\0';
    }
    dl->status = DL_CANCELLED;
    dl->speed_str[0] = '\0';
    dl->eta_str[0] = '\0';
}

int ytdlp_pump_queue(kdown_state_t *st, bool has_ffmpeg) {
    return dl_pump_queue(st, has_ffmpeg);
}
