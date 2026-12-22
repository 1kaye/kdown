#include "config.h"
#include "dl.h"
#include "ipc.h"
#include "kbit.h"
#include "kdown.h"
#include "rules.h"
#include "tor.h"
#include "ui.h"
#include "ytdlp.h"

#include <ctype.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#define KDOWN_VERSION "0.2.0"
#define KDOWN_KEY_F2  0xFFBFu

typedef enum {
    PICK_NONE = 0,
    PICK_PICKER_OVERRIDE,
    PICK_SET_CAT,
    PICK_SET_EXT,
    PICK_SET_NEW_EXT
} picker_target_t;

typedef struct {
    kbit_wl_t *wl;
    kbit_ui_t ui;
    kbit_loop_t loop;

    kdown_state_t st;
    kdown_config_t cfg;
    char cfg_path[KDOWN_MAX_PATH];
    ipc_server_t ipc;
    ytdlp_probe_t probe;
    kdown_tor_t tor;
    kbit_picker_t picker;
    picker_target_t picker_target;
    int picker_index;
    int status_timer_id;

    /* Deferred media probe while on-demand Tor is bootstrapping */
    bool pending_probe;
    char pending_url[KDOWN_MAX_URL];
    char pending_title[KDOWN_MAX_TITLE];
    char pending_extra[KDOWN_MAX_EXTRA_MEDIA][KDOWN_MAX_URL];
    size_t pending_extra_count;

    bool has_ffmpeg;
    int pw;
    int ph;
    int ui_scale;
    char win_title[64];
} kdown_app_t;

static void sync_loop_fds(kdown_app_t *app);

static void mark_dirty(kdown_app_t *app) {
    kbit_loop_mark_dirty(&app->loop);
}

static void on_status_timer(int timer_id, void *user) {
    kdown_app_t *app = (kdown_app_t *)user;
    if (app->status_timer_id == timer_id) {
        app->status_timer_id = 0;
    }
    if (app->st.status_msg[0] && app->st.status_until_ms > 0 &&
        kbit_now_ms() >= app->st.status_until_ms) {
        app->st.status_msg[0] = '\0';
        app->st.status_until_ms = 0;
        mark_dirty(app);
    }
}

static void set_status(kdown_app_t *app, const char *msg, int duration_ms) {
    if (app->status_timer_id > 0) {
        kbit_loop_cancel_timer(&app->loop, app->status_timer_id);
        app->status_timer_id = 0;
    }
    int64_t now = kbit_now_ms();
    kdown_state_set_status(&app->st, msg, now, duration_ms);
    if (msg && *msg && duration_ms > 0) {
        app->status_timer_id = kbit_loop_add_timer(&app->loop, duration_ms, 0,
                                                   on_status_timer, app);
    }
    mark_dirty(app);
}

static void refresh_privacy_status(kdown_app_t *app) {
    if (!app) return;
    bool starting = false;
    int pct = 0;
    bool ok = false;

    if (app->st.settings.privacy.mode == PRIV_TOR && app->tor.pid > 0) {
        starting = tor_mgr_is_starting(&app->tor);
        pct = app->tor.bootstrap_pct;
        ok = tor_mgr_is_ready(&app->tor);
    } else {
        ok = dl_privacy_check_proxy(&app->st.settings.privacy, 150);
        if (app->st.settings.privacy.mode == PRIV_TOR && ok) {
            pct = 100;
        }
    }

    app->st.privacy_checked_ms = kbit_now_ms();
    if (ok != app->st.privacy_proxy_ok ||
        starting != app->st.tor_starting ||
        pct != app->st.tor_bootstrap_pct) {
        app->st.privacy_proxy_ok = ok;
        app->st.tor_starting = starting;
        app->st.tor_bootstrap_pct = pct;
        mark_dirty(app);
    }
}

static void sync_tor_manager(kdown_app_t *app) {
    if (!app) return;
    tor_mgr_sync(&app->tor, &app->st.settings.privacy);
    refresh_privacy_status(app);
    sync_loop_fds(app);
}

static int pump_downloads_if_ready(kdown_app_t *app) {
    if (!app) return 0;
    if (app->st.settings.privacy.mode == PRIV_TOR && tor_mgr_is_starting(&app->tor)) {
        return 0;
    }
    int started = dl_pump_queue(&app->st, app->has_ffmpeg);
    if (started > 0) sync_loop_fds(app);
    return started;
}

static void save_current_config(kdown_app_t *app) {
    snprintf(app->cfg.download_dir, sizeof(app->cfg.download_dir),
             "%s", app->st.download_dir);
    app->cfg.default_quality = app->st.quality;
    app->cfg.max_concurrent = app->st.max_concurrent;
    app->cfg.file_dialog = app->st.file_dialog;
    app->cfg.settings = app->st.settings;
    snprintf(app->cfg.settings.cat_dirs[CAT_DEFAULT], KDOWN_MAX_PATH,
             "%s", app->st.download_dir);
    if (app->cfg_path[0]) {
        config_save_file(app->cfg_path, &app->cfg);
    }
}

static void clamp_scroll_px(size_t count, size_t sel, size_t *scroll,
                            int *scroll_px, int row_h_px, int vis_rows) {
    if (vis_rows < 1) vis_rows = 1;
    size_t vr = (size_t)vis_rows;
    if (count == 0) {
        *scroll = 0;
        if (scroll_px) *scroll_px = 0;
        return;
    }
    if (sel < *scroll) *scroll = sel;
    if (sel >= *scroll + vr) *scroll = sel - vr + 1;
    if (count > vr && *scroll > count - vr) *scroll = count - vr;
    if (count <= vr) *scroll = 0;
    if (scroll_px) {
        *scroll_px = (row_h_px > 0) ? (int)(*scroll * (size_t)row_h_px) : 0;
    }
}

static void clamp_scroll(size_t count, size_t sel, size_t *scroll, int vis_rows) {
    clamp_scroll_px(count, sel, scroll, NULL, 0, vis_rows);
}

static int settings_scroll_px_for_row(size_t row, int scale) {
    int sc = scale > 0 ? scale : 1;
    int hdr_h = 24 * sc;
    int row_h = 30 * sc;
    int y = 0;
    int prev_sec = -1;
    for (size_t i = 0; i <= row; i++) {
        int sec = (i < (size_t)SET_ROW_CAT_BASE) ? 0 :
                  (i < (size_t)SET_ROW_EXT_BASE ? 1 : 2);
        if (sec != prev_sec) {
            if (i == row) return y;
            y += hdr_h;
            prev_sec = sec;
        } else if (i == row) {
            return y;
        }
        y += row_h;
    }
    return y;
}

static void update_title(kdown_app_t *app) {
    if (!app->wl) return;
    int running = 0;
    for (size_t i = 0; i < app->st.dl_count; i++) {
        if (app->st.dls[i].status == DL_RUNNING) running++;
    }
    if (running > 0) {
        snprintf(app->win_title, sizeof(app->win_title), "kdown (%d downloading)", running);
    } else if (app->st.mode == MODE_PROBING) {
        snprintf(app->win_title, sizeof(app->win_title), "kdown - fetching...");
    } else if (app->st.mode == MODE_PICKER) {
        snprintf(app->win_title, sizeof(app->win_title),
                 app->st.picker_kind == DL_KIND_FILE
                     ? "kdown - confirm file"
                     : "kdown - select video");
    } else if (app->st.mode == MODE_SETTINGS) {
        snprintf(app->win_title, sizeof(app->win_title), "kdown - rules & privacy");
    } else {
        snprintf(app->win_title, sizeof(app->win_title), "kdown");
    }
    kbit_wl_set_title(app->wl, app->win_title);
}

static void clamp_picker_quality(kdown_state_t *st) {
    if (!st || st->picker_kind != DL_KIND_MEDIA) return;
    bool audio_only = false;
    int max_h = ytdlp_picker_max_height(st, &audio_only);
    st->quality = ytdlp_clamp_quality(st->quality, max_h, audio_only);
}

static void cycle_picker_quality(kdown_state_t *st, int dir) {
    if (!st || st->picker_kind != DL_KIND_MEDIA) return;
    bool audio_only = false;
    int max_h = ytdlp_picker_max_height(st, &audio_only);
    kdown_quality_t avail[QUAL_COUNT];
    int n = 0;
    int cur = 0;
    for (int i = 0; i < QUAL_COUNT; i++) {
        kdown_quality_t q = (kdown_quality_t)i;
        if (!ytdlp_quality_available(q, max_h, audio_only)) continue;
        if (q == st->quality) cur = n;
        avail[n++] = q;
    }
    if (n <= 0) {
        st->quality = QUAL_BEST;
        return;
    }
    int next = (cur + dir + n) % n;
    st->quality = avail[next];
    if (st->quality != QUAL_AUDIO) {
        st->last_video_quality = st->quality;
    }
}

static bool select_picker_quality_slot(kdown_state_t *st, int slot) {
    if (!st || st->picker_kind != DL_KIND_MEDIA || slot < 0) return false;
    bool audio_only = false;
    int max_h = ytdlp_picker_max_height(st, &audio_only);
    int seen = 0;
    for (int i = 0; i < QUAL_COUNT; i++) {
        kdown_quality_t q = (kdown_quality_t)i;
        if (q == QUAL_AUDIO) continue;
        if (!ytdlp_quality_available(q, max_h, audio_only)) continue;
        if (seen == slot) {
            st->quality = q;
            st->last_video_quality = q;
            return true;
        }
        seen++;
    }
    return false;
}

static void toggle_picker_media_mode(kdown_state_t *st, bool audio_mode) {
    if (!st || st->picker_kind != DL_KIND_MEDIA) return;
    if (audio_mode) {
        if (st->quality != QUAL_AUDIO) {
            st->last_video_quality = st->quality;
        }
        st->quality = QUAL_AUDIO;
    } else {
        kdown_quality_t q = st->last_video_quality;
        if (q == QUAL_AUDIO || q >= QUAL_COUNT) q = QUAL_BEST;
        bool audio_only = false;
        int max_h = ytdlp_picker_max_height(st, &audio_only);
        st->quality = ytdlp_clamp_quality(q, max_h, audio_only);
        if (st->quality == QUAL_AUDIO) st->quality = QUAL_BEST;
    }
}

static void move_picker_selection(kdown_state_t *st, int dir, int scale, int vis) {
    if (!st || st->cand_count == 0) return;
    size_t vis_map[KDOWN_MAX_CANDIDATES];
    size_t vis_cnt = 0;
    size_t n = st->cand_count > KDOWN_MAX_CANDIDATES ? KDOWN_MAX_CANDIDATES : st->cand_count;
    int cur = -1;
    for (size_t i = 0; i < n; i++) {
        if (ui_cand_matches_filter(&st->cands[i], st->cand_filter)) {
            if (i == st->cand_sel) cur = (int)vis_cnt;
            vis_map[vis_cnt++] = i;
        }
    }
    if (vis_cnt == 0) return;
    int next = (cur < 0) ? 0 : cur + dir;
    if (next < 0) next = 0;
    if ((size_t)next >= vis_cnt) next = (int)vis_cnt - 1;
    st->cand_sel = vis_map[next];
    clamp_scroll_px(vis_cnt, (size_t)next, &st->cand_scroll,
                    &st->cand_scroll_px, KDOWN_CAND_ROW_H * scale, vis);
}

static void refresh_picker_media_destinations(kdown_app_t *app) {
    kdown_state_t *st = &app->st;
    if (st->mode != MODE_PICKER || st->picker_kind != DL_KIND_MEDIA) return;
    clamp_picker_quality(st);
    if (st->picker_dest_override[0]) return;
    for (size_t i = 0; i < st->cand_count; i++) {
        kdown_candidate_t *c = &st->cands[i];
        if (c->kind == DL_KIND_MEDIA) {
            char fallback_name[KDOWN_MAX_EXT + 8];
            const char *fname = c->filename[0] ? c->filename : NULL;
            if (!fname && ytdlp_candidate_is_gif(c)) {
                snprintf(fallback_name, sizeof(fallback_name), "image.%s",
                         c->ext[0] ? c->ext : "gif");
                fname = fallback_name;
            }
            rules_resolve_dir(&st->settings, DL_KIND_MEDIA, st->quality,
                              fname, c->url,
                              c->dest_dir, sizeof(c->dest_dir),
                              c->rule_label, sizeof(c->rule_label));
        }
    }
}

static void handle_incoming_url(kdown_app_t *app, const char *url,
                                const char *title, const char *filename,
                                const char *kind_hint,
                                const char *const *extra, size_t extra_count) {
    if (!ytdlp_is_valid_url(url)) {
        set_status(app, "Invalid URL (expected http:// or https://)", 3000);
        return;
    }

    if (app->st.settings.privacy.mode == PRIV_TOR) {
        sync_tor_manager(app);
    } else {
        refresh_privacy_status(app);
    }

    if (app->st.settings.privacy.https_only && !dl_is_https_url(url)) {
        set_status(app, "Privacy block: HTTPS-only rejects http://", 4500);
        return;
    }

    kdown_dl_kind_t kind = rules_detect_kind(&app->st.settings, url, filename, kind_hint);
    if (kind == DL_KIND_FILE) {
        app->pending_probe = false;
        ytdlp_probe_cancel(&app->probe);
        kdown_state_clear_candidates(&app->st);
        app->st.probe_err[0] = '\0';
        app->st.picker_kind = DL_KIND_FILE;

        kdown_candidate_t cand;
        memset(&cand, 0, sizeof(cand));
        cand.kind = DL_KIND_FILE;
        cand.source = CAND_SRC_FILE;
        cand.selected = true;
        snprintf(cand.url, sizeof(cand.url), "%s", url);

        if (filename && *filename) {
            rules_sanitize_filename(filename, cand.filename, sizeof(cand.filename));
        } else {
            rules_filename_from_url(url, cand.filename, sizeof(cand.filename));
        }
        snprintf(cand.title, sizeof(cand.title), "%s", cand.filename);
        snprintf(cand.format_summary, sizeof(cand.format_summary), "direct file");

        rules_resolve_dir(&app->st.settings, DL_KIND_FILE, QUAL_BEST,
                          cand.filename, cand.url,
                          cand.dest_dir, sizeof(cand.dest_dir),
                          cand.rule_label, sizeof(cand.rule_label));

        kdown_state_add_candidate(&app->st, &cand);
        app->st.cand_sel = 0;
        app->st.cand_scroll = 0;
        app->st.mode = MODE_PICKER;
        set_status(app, NULL, 0);
        update_title(app);
        sync_loop_fds(app);
        mark_dirty(app);
        return;
    }

    /* Hold media probe cleanly while on-demand Tor bootstraps to 100% */
    if (app->st.settings.privacy.mode == PRIV_TOR && tor_mgr_is_starting(&app->tor)) {
        ytdlp_probe_cancel(&app->probe);
        kdown_state_clear_candidates(&app->st);
        app->pending_probe = true;
        snprintf(app->pending_url, sizeof(app->pending_url), "%s", url);
        snprintf(app->pending_title, sizeof(app->pending_title), "%s", title ? title : "");
        app->pending_extra_count = 0;
        if (extra && extra_count > 0) {
            size_t n = extra_count > KDOWN_MAX_EXTRA_MEDIA ? KDOWN_MAX_EXTRA_MEDIA : extra_count;
            for (size_t i = 0; i < n; i++) {
                if (extra[i] && extra[i][0]) {
                    snprintf(app->pending_extra[app->pending_extra_count++],
                             KDOWN_MAX_URL, "%s", extra[i]);
                }
            }
        }
        snprintf(app->st.probe_url, sizeof(app->st.probe_url), "%s", url);
        snprintf(app->st.probe_title, sizeof(app->st.probe_title), "%s", title ? title : "");
        app->st.probe_err[0] = '\0';
        app->st.mode = MODE_PROBING;
        set_status(app, NULL, 0);
        update_title(app);
        sync_loop_fds(app);
        mark_dirty(app);
        return;
    }

    app->pending_probe = false;
    if (!ytdlp_probe_start(&app->probe, &app->st, url, title, extra, extra_count,
                           &app->st.settings.privacy)) {
        set_status(app, app->st.probe_err[0] ? app->st.probe_err : "Failed to start yt-dlp", 4500);
    } else {
        set_status(app, NULL, 0);
    }
    update_title(app);
    sync_loop_fds(app);
    mark_dirty(app);
}

static bool extract_first_url(const char *data, size_t len, char *out, size_t cap) {
    if (!data || len == 0 || !out || cap < 16) return false;
    size_t pos = 0;
    while (pos < len) {
        while (pos < len && isspace((unsigned char)data[pos])) pos++;
        if (pos >= len) break;
        size_t start = pos;
        while (pos < len && !isspace((unsigned char)data[pos])) pos++;
        size_t tlen = pos - start;
        if (tlen == 1 && data[start] == '-') continue;
        if (tlen >= 10 && tlen < cap) {
            char cand[KDOWN_MAX_URL];
            if (tlen < sizeof(cand)) {
                memcpy(cand, data + start, tlen);
                cand[tlen] = '\0';
                if (ytdlp_is_valid_url(cand)) {
                    snprintf(out, cap, "%s", cand);
                    return true;
                }
            }
        }
    }
    return false;
}

/* ---- Unified Inline Editing & Folder Picker ---- */

static void begin_edit(kdown_app_t *app, kdown_edit_target_t target, int index,
                       const char *prompt, const char *initial) {
    kdown_state_t *st = &app->st;
    st->edit_target = target;
    st->edit_index = index;
    snprintf(st->edit_prompt, sizeof(st->edit_prompt), "%s", prompt ? prompt : "");
    snprintf(st->edit_buf, sizeof(st->edit_buf), "%.*s",
             (int)(sizeof(st->edit_buf) - 1), initial ? initial : "");
    st->edit_suffix[0] = '\0';
    kbit_ui_clear_focus(&app->ui);
    mark_dirty(app);
}

static void begin_filename_edit(kdown_app_t *app) {
    kdown_state_t *st = &app->st;
    if (st->mode != MODE_PICKER || st->cand_count == 0) return;
    if (st->edit_target == EDIT_PICKER_NAME) {
        kbit_ui_set_focus(&app->ui, "edit_picker_name");
        app->ui.text_focus_select_all = true;
        mark_dirty(app);
        return;
    }
    size_t idx = (st->picker_kind == DL_KIND_MEDIA && st->cand_sel < st->cand_count)
                 ? st->cand_sel : 0;
    const kdown_candidate_t *cand = &st->cands[idx];
    const char *cur = cand->filename[0] ? cand->filename : cand->title;
    char stem[KDOWN_MAX_TITLE];
    char ext[KDOWN_MAX_EXT + 2];
    if (st->picker_kind == DL_KIND_FILE) {
        rules_split_filename_ext(&st->settings, cur, stem, sizeof(stem), ext, sizeof(ext));
    } else {
        /* Derive the real media container extension when known; otherwise leave empty
         * (no fake ".ext" suffix pill). yt-dlp still appends ".%(ext)s" on download. */
        clamp_picker_quality(st);
        kdown_dl_opts_t eff_opts = st->dl_opts;
        if (!app->has_ffmpeg) {
            eff_opts.video_fmt = VID_FMT_AUTO;
            eff_opts.audio_fmt = AUD_FMT_ORIG;
        }
        ytdlp_candidate_rename_suffix_ex(cand, st->quality, &eff_opts, ext, sizeof(ext));
        if (ext[0]) {
            size_t clen = strlen(cur);
            size_t elen = strlen(ext);
            if (clen > elen && strcasecmp(cur + clen - elen, ext) == 0) {
                snprintf(stem, sizeof(stem), "%.*s", (int)(clen - elen), cur);
            } else {
                snprintf(stem, sizeof(stem), "%s", cur);
            }
        } else {
            snprintf(stem, sizeof(stem), "%s", cur);
        }
    }
    begin_edit(app, EDIT_PICKER_NAME, (int)idx, "Filename:", stem);
    snprintf(st->edit_suffix, sizeof(st->edit_suffix), "%s", ext);
    mark_dirty(app);
}

static void cancel_edit(kdown_app_t *app) {
    kdown_state_t *st = &app->st;
    st->edit_target = EDIT_NONE;
    st->edit_index = 0;
    st->edit_prompt[0] = '\0';
    st->edit_buf[0] = '\0';
    st->edit_suffix[0] = '\0';
    st->new_ext_pending[0] = '\0';
    kbit_ui_clear_focus(&app->ui);
    mark_dirty(app);
}

static void apply_folder_choice(kdown_app_t *app, picker_target_t target,
                                int idx, const char *raw_dir) {
    kdown_state_t *st = &app->st;
    char expanded[KDOWN_MAX_PATH];
    config_expand_tilde(raw_dir, expanded, sizeof(expanded));
    size_t len = strlen(expanded);
    while (len > 1 && expanded[len - 1] == '/') expanded[--len] = '\0';

    if (!expanded[0]) {
        set_status(app, "Folder path cannot be empty", 3000);
        return;
    }
    if (!config_mkdir_p(expanded)) {
        set_status(app, "Cannot access or create folder", 3500);
        return;
    }

    switch (target) {
        case PICK_PICKER_OVERRIDE:
            snprintf(st->picker_dest_override, sizeof(st->picker_dest_override), "%s", expanded);
            for (size_t i = 0; i < st->cand_count; i++) {
                snprintf(st->cands[i].dest_dir, sizeof(st->cands[i].dest_dir), "%s", expanded);
                snprintf(st->cands[i].rule_label, sizeof(st->cands[i].rule_label), "Custom");
            }
            set_status(app, "Destination overridden for this download", 2500);
            break;
        case PICK_SET_CAT:
            if (idx >= 0 && idx < CAT_COUNT) {
                snprintf(st->settings.cat_dirs[idx], KDOWN_MAX_PATH, "%s", expanded);
                if (idx == CAT_DEFAULT) {
                    snprintf(st->download_dir, sizeof(st->download_dir), "%s", expanded);
                }
                save_current_config(app);
                set_status(app, "Category folder saved", 2500);
            }
            break;
        case PICK_SET_EXT:
            if (idx >= 0 && (size_t)idx < st->settings.ext_rule_count) {
                snprintf(st->settings.ext_rules[idx].dir, KDOWN_MAX_PATH, "%s", expanded);
                save_current_config(app);
                set_status(app, "Extension rule updated", 2500);
            }
            break;
        case PICK_SET_NEW_EXT:
            if (st->new_ext_pending[0]) {
                if (rules_set_ext_rule(&st->settings, st->new_ext_pending, expanded)) {
                    save_current_config(app);
                    char msg[128];
                    snprintf(msg, sizeof(msg), "Added rule .%s -> %s",
                             st->new_ext_pending, expanded);
                    set_status(app, msg, 3000);
                } else {
                    set_status(app, "Failed to add extension rule", 3000);
                }
                st->new_ext_pending[0] = '\0';
            }
            break;
        case PICK_NONE:
            break;
    }
    mark_dirty(app);
}

static void trigger_folder_select(kdown_app_t *app, picker_target_t ptarget,
                                  kdown_edit_target_t etarget, int index,
                                  const char *initial_dir, const char *prompt,
                                  bool force_inline) {
    if (!force_inline && app->st.file_dialog) {
        if (app->picker.pipe_fd >= 0) return;
        const char *init = (initial_dir && *initial_dir) ? initial_dir : app->st.download_dir;
        if (kbit_picker_open_dir(&app->picker, init, NULL)) {
            app->picker_target = ptarget;
            app->picker_index = index;
            set_status(app, "Choose folder...", 3000);
            sync_loop_fds(app);
            return;
        }
    }
    begin_edit(app, etarget, index, prompt,
               (initial_dir && *initial_dir) ? initial_dir : app->st.download_dir);
}

static void commit_edit(kdown_app_t *app) {
    kdown_state_t *st = &app->st;
    kdown_edit_target_t target = st->edit_target;
    int index = st->edit_index;
    char buf[KDOWN_MAX_PATH];
    char suffix[KDOWN_MAX_EXT + 2];
    snprintf(buf, sizeof(buf), "%s", st->edit_buf);
    snprintf(suffix, sizeof(suffix), "%s", st->edit_suffix);

    char *s = buf;
    while (*s && isspace((unsigned char)*s)) s++;
    size_t slen = strlen(s);
    while (slen > 0 && isspace((unsigned char)s[slen - 1])) s[--slen] = '\0';

    st->edit_target = EDIT_NONE;
    st->edit_index = 0;
    st->edit_prompt[0] = '\0';
    st->edit_buf[0] = '\0';
    st->edit_suffix[0] = '\0';
    kbit_ui_clear_focus(&app->ui);

    switch (target) {
        case EDIT_PICKER_NAME: {
            size_t idx = (index >= 0 && (size_t)index < st->cand_count)
                         ? (size_t)index : 0;
            if (st->cand_count > 0 && *s) {
                kdown_candidate_t *cand = &st->cands[idx];
                char combined[KDOWN_MAX_TITLE];
                if (st->picker_kind == DL_KIND_FILE && suffix[0]) {
                    size_t suflen = strlen(suffix);
                    bool already_has = (slen > suflen &&
                                        strcasecmp(s + slen - suflen, suffix) == 0);
                    if (already_has) {
                        snprintf(combined, sizeof(combined), "%s", s);
                    } else {
                        snprintf(combined, sizeof(combined), "%s%s", s, suffix);
                    }
                } else {
                    snprintf(combined, sizeof(combined), "%s", s);
                }
                char clean[KDOWN_MAX_TITLE];
                rules_sanitize_filename(combined, clean, sizeof(clean));
                if (clean[0]) {
                    snprintf(cand->filename, sizeof(cand->filename), "%s", clean);
                    snprintf(cand->title, sizeof(cand->title), "%s", clean);
                    if (st->picker_kind == DL_KIND_FILE && !st->picker_dest_override[0]) {
                        rules_resolve_dir(&st->settings, DL_KIND_FILE, QUAL_BEST,
                                          cand->filename, cand->url,
                                          cand->dest_dir, sizeof(cand->dest_dir),
                                          cand->rule_label, sizeof(cand->rule_label));
                    }
                    set_status(app, "Filename updated", 2000);
                }
            }
            break;
        }
        case EDIT_PICKER_DIR:
            apply_folder_choice(app, PICK_PICKER_OVERRIDE, 0, s);
            break;
        case EDIT_SET_CAT_DIR:
            apply_folder_choice(app, PICK_SET_CAT, index, s);
            break;
        case EDIT_SET_EXT_DIR:
            apply_folder_choice(app, PICK_SET_EXT, index, s);
            break;
        case EDIT_SET_NEW_EXT_DIR:
            apply_folder_choice(app, PICK_SET_NEW_EXT, 0, s);
            break;
        case EDIT_SET_PROXY_URL:
            snprintf(st->settings.privacy.proxy_url,
                     sizeof(st->settings.privacy.proxy_url), "%s", s);
            save_current_config(app);
            refresh_privacy_status(app);
            set_status(app, "Proxy URL saved", 2500);
            break;
        case EDIT_SET_DOH_URL:
            if (!*s || dl_is_https_url(s)) {
                snprintf(st->settings.privacy.doh_url,
                         sizeof(st->settings.privacy.doh_url), "%s", s);
                save_current_config(app);
                refresh_privacy_status(app);
                set_status(app, "DoH URL saved", 2500);
            } else {
                set_status(app, "DoH URL must start with https://", 3500);
            }
            break;
        case EDIT_SET_NEW_EXT: {
            char norm[KDOWN_MAX_EXT];
            if (!rules_normalize_ext(s, norm, sizeof(norm))) {
                set_status(app, "Invalid extension (example: pdf or tar.gz)", 3500);
                break;
            }
            snprintf(st->new_ext_pending, sizeof(st->new_ext_pending), "%s", norm);
            char prompt[KDOWN_MAX_STR];
            snprintf(prompt, sizeof(prompt), "Folder for .%s:", norm);
            trigger_folder_select(app, PICK_SET_NEW_EXT, EDIT_SET_NEW_EXT_DIR, 0,
                                  st->download_dir, prompt, false);
            break;
        }
        case EDIT_PICKER_FILTER:
        case EDIT_NONE:
            break;
    }
    mark_dirty(app);
}

static void start_selected_downloads(kdown_app_t *app) {
    kdown_state_t *st = &app->st;
    if (st->mode != MODE_PICKER || st->cand_count == 0) return;

    size_t sel_cnt = kdown_state_selected_cand_count(st);
    int added = 0;
    clamp_picker_quality(st);

    kdown_picker_info_t pinfo;
    kdown_effective_opts_t peff;
    ytdlp_compute_picker_info(st, st->quality, st->dl_opts.video_fmt, app->has_ffmpeg, &pinfo);
    ytdlp_resolve_effective_opts(st->quality, &st->dl_opts, &pinfo, app->has_ffmpeg, &peff);

    for (size_t i = 0; i < st->cand_count; i++) {
        if (sel_cnt == 0) {
            size_t focus = st->cand_sel < st->cand_count ? st->cand_sel : 0;
            if (i != focus) continue;
        } else if (!st->cands[i].selected) {
            continue;
        }
        const kdown_candidate_t *c = &st->cands[i];
        const char *dest = st->picker_dest_override[0] ? st->picker_dest_override : c->dest_dir;
        if (c->kind == DL_KIND_FILE) {
            if (kdown_state_add_file_download(st, c->url, c->filename, dest, c->rule_label)) added++;
        } else {
            kdown_dl_t *dl = kdown_state_add_download(st, c->url, c->title, dest, st->quality);
            if (dl) {
                if (c->filename[0]) {
                    snprintf(dl->filename, sizeof(dl->filename), "%s", c->filename);
                }
                if (c->rule_label[0]) {
                    snprintf(dl->rule_label, sizeof(dl->rule_label), "%s", c->rule_label);
                }
                dl->sub_known = c->sub_known;
                dl->has_manual_subs = c->has_manual_subs;
                dl->has_auto_subs = c->has_auto_subs;
                dl->thumb_known = c->thumb_known;
                dl->has_thumbnail = c->has_thumbnail;
                snprintf(dl->probed_ext, sizeof(dl->probed_ext), "%s", c->ext);

                /* Normalize per-candidate effective download options */
                dl->opts.video_fmt = peff.video_fmt;
                dl->opts.audio_fmt = peff.audio_fmt;
                if (st->quality == QUAL_AUDIO ||
                    (c->sub_known && !ytdlp_candidate_has_subs(c))) {
                    dl->opts.sub_mode = SUB_OFF;
                    dl->opts.sub_lang[0] = '\0';
                } else {
                    dl->opts.sub_mode = peff.sub_mode;
                    if (dl->opts.sub_mode != SUB_OFF) {
                        ytdlp_candidate_resolve_sub_lang(c, st->dl_opts.sub_lang,
                                                         dl->opts.sub_lang,
                                                         sizeof(dl->opts.sub_lang));
                    } else {
                        dl->opts.sub_lang[0] = '\0';
                    }
                }
                dl->opts.embed_metadata = peff.embed_metadata;
                bool cand_webm = (st->quality != QUAL_AUDIO &&
                                  ((app->has_ffmpeg && dl->opts.video_fmt == VID_FMT_WEBM) ||
                                   (dl->opts.video_fmt == VID_FMT_AUTO && c->ext[0] &&
                                    strcasecmp(c->ext, "webm") == 0)));
                bool cand_thumb_ok = app->has_ffmpeg && !cand_webm &&
                                     (!c->thumb_known || c->has_thumbnail);
                dl->opts.embed_thumbnail = peff.embed_thumbnail && cand_thumb_ok;
                added++;
            }
        }
    }

    bool was_file = (st->picker_kind == DL_KIND_FILE);
    kdown_state_clear_candidates(st);
    st->cand_filter[0] = '\0';
    st->mode = MODE_DOWNLOADS;
    if (st->dl_count > 0) {
        st->dl_sel = st->dl_count - 1;
        clamp_scroll(st->dl_count, st->dl_sel, &st->dl_scroll,
                     ui_visible_rows(app->ph, app->ui_scale, MODE_DOWNLOADS));
    }

    if (st->settings.privacy.mode == PRIV_TOR) {
        sync_tor_manager(app);
    } else {
        refresh_privacy_status(app);
    }
    pump_downloads_if_ready(app);
    if (added > 0) {
        char msg[160];
        if (was_file) {
            snprintf(msg, sizeof(msg), "Queued %d file download%s", added, added == 1 ? "" : "s");
        } else {
            char sum[128];
            kdown_dl_opts_summary_eff(st->quality, &peff, sum, sizeof(sum));
            snprintf(msg, sizeof(msg), "Queued %d download%s (%s)",
                     added, added == 1 ? "" : "s", sum);
        }
        set_status(app, msg, 2500);
    }
    save_current_config(app);
    update_title(app);
    mark_dirty(app);
}

static void toggle_settings_mode(kdown_app_t *app) {
    kdown_state_t *st = &app->st;
    if (st->mode == MODE_SETTINGS) {
        st->mode = MODE_DOWNLOADS;
    } else {
        if (st->mode == MODE_PROBING) {
            app->pending_probe = false;
            ytdlp_probe_cancel(&app->probe);
            sync_loop_fds(app);
        }
        st->mode = MODE_SETTINGS;
        refresh_privacy_status(app);
        size_t total = kdown_settings_row_count(st);
        if (st->settings_sel >= total) st->settings_sel = total > 0 ? total - 1 : 0;
        clamp_scroll(total, st->settings_sel, &st->settings_scroll,
                     ui_visible_rows(app->ph, app->ui_scale, MODE_SETTINGS));
    }
    update_title(app);
    mark_dirty(app);
}

static void activate_settings_row(kdown_app_t *app, size_t row, bool force_inline) {
    kdown_state_t *st = &app->st;
    size_t total = kdown_settings_row_count(st);
    if (row >= total) return;

    if (row == SET_ROW_PRIV_MODE) {
        st->settings.privacy.mode =
            (kdown_privacy_mode_t)((st->settings.privacy.mode + 1) % PRIV_COUNT);
        save_current_config(app);
        sync_tor_manager(app);
        mark_dirty(app);
    } else if (row == SET_ROW_PRIV_STRICT) {
        st->settings.privacy.strict_privacy = !st->settings.privacy.strict_privacy;
        save_current_config(app);
        mark_dirty(app);
    } else if (row == SET_ROW_PRIV_HTTPS) {
        st->settings.privacy.https_only = !st->settings.privacy.https_only;
        save_current_config(app);
        mark_dirty(app);
    } else if (row == SET_ROW_PRIV_PROXY_URL) {
        begin_edit(app, EDIT_SET_PROXY_URL, 0, "Proxy URL (socks5h://...):",
                   st->settings.privacy.proxy_url);
    } else if (row == SET_ROW_PRIV_DOH_URL) {
        begin_edit(app, EDIT_SET_DOH_URL, 0, "DoH URL (https://...):",
                   st->settings.privacy.doh_url);
    } else if (row >= SET_ROW_CAT_BASE && row < SET_ROW_EXT_BASE) {
        int cat = (int)(row - SET_ROW_CAT_BASE);
        char prompt[KDOWN_MAX_STR];
        snprintf(prompt, sizeof(prompt), "%s folder:", kdown_cat_label((kdown_cat_t)cat));
        trigger_folder_select(app, PICK_SET_CAT, EDIT_SET_CAT_DIR, cat,
                              st->settings.cat_dirs[cat], prompt, force_inline);
    } else if (row >= SET_ROW_EXT_BASE &&
               row < SET_ROW_EXT_BASE + st->settings.ext_rule_count) {
        int ridx = (int)(row - SET_ROW_EXT_BASE);
        char prompt[KDOWN_MAX_STR];
        snprintf(prompt, sizeof(prompt), ".%s folder:", st->settings.ext_rules[ridx].ext);
        trigger_folder_select(app, PICK_SET_EXT, EDIT_SET_EXT_DIR, ridx,
                              st->settings.ext_rules[ridx].dir, prompt, force_inline);
    } else if (row == SET_ROW_EXT_BASE + st->settings.ext_rule_count) {
        begin_edit(app, EDIT_SET_NEW_EXT, 0, "Extension (e.g. .iso, .pdf):", "");
    }
}

static void delete_settings_ext_rule(kdown_app_t *app, size_t ridx) {
    kdown_state_t *st = &app->st;
    if (ridx >= st->settings.ext_rule_count) return;
    char removed[KDOWN_MAX_EXT];
    snprintf(removed, sizeof(removed), "%s", st->settings.ext_rules[ridx].ext);
    if (rules_remove_ext_rule(&st->settings, ridx)) {
        save_current_config(app);
        size_t total = kdown_settings_row_count(st);
        if (st->settings_sel >= total && total > 0) st->settings_sel = total - 1;
        clamp_scroll(total, st->settings_sel, &st->settings_scroll,
                     ui_visible_rows(app->ph, app->ui_scale, MODE_SETTINGS));
        char msg[80];
        snprintf(msg, sizeof(msg), "Removed .%s rule", removed);
        set_status(app, msg, 2500);
    }
}

/* ---- Immediate-Mode UI Dispatch ---- */

static void handle_ui_hit(kdown_app_t *app, kdown_hit_t hit) {
    kdown_state_t *st = &app->st;
    switch (hit.kind) {
        case HIT_PRIVACY_BADGE:
            if (st->edit_target != EDIT_NONE) cancel_edit(app);
            if (st->mode != MODE_SETTINGS) toggle_settings_mode(app);
            break;
        case HIT_SETTINGS_BTN:
            if (st->edit_target != EDIT_NONE) cancel_edit(app);
            toggle_settings_mode(app);
            break;
        case HIT_MODE_PILL:
            if (hit.index == 0 || hit.index == 1) {
                toggle_picker_media_mode(st, hit.index == 1);
                refresh_picker_media_destinations(app);
                mark_dirty(app);
            }
            break;
        case HIT_QUALITY_PILL:
            if (hit.index >= 0 && hit.index < QUAL_COUNT) {
                bool audio_only = false;
                int max_h = ytdlp_picker_max_height(st, &audio_only);
                if (ytdlp_quality_available((kdown_quality_t)hit.index, max_h, audio_only)) {
                    st->quality = (kdown_quality_t)hit.index;
                    if (st->quality != QUAL_AUDIO) {
                        st->last_video_quality = st->quality;
                    }
                    refresh_picker_media_destinations(app);
                    mark_dirty(app);
                }
            }
            break;
        case HIT_VIDEO_FMT_PILL:
            if (hit.index >= 0 && hit.index < VID_FMT_COUNT &&
                (hit.index == VID_FMT_AUTO || app->has_ffmpeg)) {
                st->dl_opts.video_fmt = (kdown_video_fmt_t)hit.index;
                mark_dirty(app);
            }
            break;
        case HIT_AUDIO_FMT_PILL:
            if (hit.index >= 0 && hit.index < AUD_FMT_COUNT &&
                (hit.index == AUD_FMT_ORIG || app->has_ffmpeg)) {
                st->dl_opts.audio_fmt = (kdown_audio_fmt_t)hit.index;
                mark_dirty(app);
            }
            break;
        case HIT_OPTIONS_TOGGLE:
            st->picker_opts_open = !st->picker_opts_open;
            mark_dirty(app);
            break;
        case HIT_SUB_MODE_PILL: {
            kdown_picker_info_t pinfo;
            ytdlp_compute_picker_info(st, st->quality, st->dl_opts.video_fmt,
                                      app->has_ffmpeg, &pinfo);
            if (pinfo.can_subs && hit.index >= 0 && hit.index < SUB_COUNT &&
                !(hit.index == SUB_EMBED && !pinfo.can_embed_subs)) {
                st->dl_opts.sub_mode = (kdown_sub_mode_t)hit.index;
                mark_dirty(app);
            }
            break;
        }
        case HIT_SUB_LANG_BTN: {
            kdown_picker_info_t pinfo;
            ytdlp_compute_picker_info(st, st->quality, st->dl_opts.video_fmt,
                                      app->has_ffmpeg, &pinfo);
            if (pinfo.can_subs && pinfo.sub_lang_count > 1) {
                ytdlp_cycle_sub_lang(&pinfo, st->dl_opts.sub_lang,
                                     sizeof(st->dl_opts.sub_lang));
                mark_dirty(app);
            }
            break;
        }
        case HIT_META_TOGGLE:
            if (app->has_ffmpeg) {
                st->dl_opts.embed_metadata = !st->dl_opts.embed_metadata;
                mark_dirty(app);
            }
            break;
        case HIT_THUMB_TOGGLE: {
            kdown_picker_info_t pinfo;
            ytdlp_compute_picker_info(st, st->quality, st->dl_opts.video_fmt,
                                      app->has_ffmpeg, &pinfo);
            if (pinfo.can_thumb) {
                st->dl_opts.embed_thumbnail = !st->dl_opts.embed_thumbnail;
                mark_dirty(app);
            }
            break;
        }
        case HIT_SELECT_ALL_BTN: {
            for (size_t i = 0; i < st->cand_count; i++) {
                if (ui_cand_matches_filter(&st->cands[i], st->cand_filter)) {
                    st->cands[i].selected = true;
                }
            }
            refresh_picker_media_destinations(app);
            mark_dirty(app);
            break;
        }
        case HIT_SELECT_NONE_BTN: {
            for (size_t i = 0; i < st->cand_count; i++) {
                if (ui_cand_matches_filter(&st->cands[i], st->cand_filter)) {
                    st->cands[i].selected = false;
                }
            }
            refresh_picker_media_destinations(app);
            mark_dirty(app);
            break;
        }
        case HIT_CAND_CHECK:
            if (hit.index >= 0 && (size_t)hit.index < st->cand_count) {
                st->cand_sel = (size_t)hit.index;
                st->cands[hit.index].selected = !st->cands[hit.index].selected;
                refresh_picker_media_destinations(app);
                mark_dirty(app);
            }
            break;
        case HIT_CAND_ROW:
            if (hit.index >= 0 && (size_t)hit.index < st->cand_count) {
                st->cand_sel = (size_t)hit.index;
                mark_dirty(app);
            }
            break;
        case HIT_PICKER_NAME_BTN:
            begin_filename_edit(app);
            break;
        case HIT_PICKER_DIR_BTN: {
            const char *cur = st->picker_dest_override[0]
                              ? st->picker_dest_override
                              : (st->cand_count > 0 && st->cands[0].dest_dir[0]
                                     ? st->cands[0].dest_dir : st->download_dir);
            trigger_folder_select(app, PICK_PICKER_OVERRIDE, EDIT_PICKER_DIR, 0,
                                  cur, "Destination folder:", false);
            break;
        }
        case HIT_DOWNLOAD_BTN:
            if (st->edit_target == EDIT_PICKER_NAME || st->edit_target == EDIT_PICKER_DIR) {
                commit_edit(app);
            }
            start_selected_downloads(app);
            break;
        case HIT_CANCEL_BTN:
            if (st->mode == MODE_PROBING) {
                app->pending_probe = false;
                ytdlp_probe_cancel(&app->probe);
                st->mode = MODE_DOWNLOADS;
                update_title(app);
                sync_loop_fds(app);
                mark_dirty(app);
            } else if (st->mode == MODE_PICKER) {
                kdown_state_clear_candidates(st);
                st->cand_filter[0] = '\0';
                st->mode = MODE_DOWNLOADS;
                update_title(app);
                mark_dirty(app);
            } else if (st->mode == MODE_SETTINGS) {
                st->mode = MODE_DOWNLOADS;
                update_title(app);
                mark_dirty(app);
            }
            break;
        case HIT_DL_ROW:
            if (hit.index >= 0 && (size_t)hit.index < st->dl_count) {
                st->dl_sel = (size_t)hit.index;
                mark_dirty(app);
            }
            break;
        case HIT_SETTINGS_ROW:
            if (hit.index >= 0 && (size_t)hit.index < kdown_settings_row_count(st)) {
                st->settings_sel = (size_t)hit.index;
                activate_settings_row(app, (size_t)hit.index, false);
            }
            break;
        case HIT_SETTINGS_DEL_BTN:
            if (hit.index >= 0 && (size_t)hit.index < st->settings.ext_rule_count) {
                delete_settings_ext_rule(app, (size_t)hit.index);
            }
            break;
        case HIT_EDIT_SUBMIT:
            if (st->edit_target == EDIT_PICKER_FILTER) {
                st->edit_target = EDIT_NONE;
                kbit_ui_clear_focus(&app->ui);
                mark_dirty(app);
            } else if (st->edit_target != EDIT_NONE) {
                commit_edit(app);
            }
            break;
        case HIT_EDIT_CANCEL:
            if (st->edit_target == EDIT_PICKER_FILTER) {
                st->edit_target = EDIT_NONE;
                kbit_ui_clear_focus(&app->ui);
                mark_dirty(app);
            } else if (st->edit_target != EDIT_NONE) {
                cancel_edit(app);
            }
            break;
        case HIT_EDIT_ACTIVE:
            if (hit.index == 1) {
                st->edit_target = EDIT_PICKER_FILTER;
                mark_dirty(app);
            }
            break;
        case HIT_NONE:
            break;
    }
}

static void draw_kdown_ui(kbit_ui_t *ui, void *user) {
    kdown_app_t *app = (kdown_app_t *)user;
    app->pw = ui->canvas.w;
    app->ph = ui->canvas.h;
    app->ui_scale = ui->canvas.scale > 0 ? ui->canvas.scale : 1;

    if (app->wl) {
        kbit_ui_handle_csd(ui, app->wl, &app->loop, app->win_title);
    }

    kdown_hit_t hit = { .kind = HIT_NONE, .index = -1 };
    ui_draw(ui, &app->st, &hit);
    if (hit.kind != HIT_NONE) {
        handle_ui_hit(app, hit);
        ui->wants_redraw = true;
    } else if (ui->mouse_pressed && app->st.edit_target != EDIT_NONE) {
        if (app->st.edit_target == EDIT_PICKER_FILTER) {
            app->st.edit_target = EDIT_NONE;
            kbit_ui_clear_focus(&app->ui);
        } else {
            cancel_edit(app);
        }
        ui->wants_redraw = true;
    }
}

/* ---- Wayland Input Callbacks ---- */

static void on_key(void *user, uint32_t sym, uint32_t utf32, uint32_t mods, const char *utf8) {
    (void)utf32;
    kdown_app_t *app = (kdown_app_t *)user;
    kdown_state_t *st = &app->st;

    if (st->edit_target != EDIT_NONE) {
        if (st->edit_target == EDIT_PICKER_FILTER) {
            if (sym == KBIT_KEY_ESCAPE) {
                st->cand_filter[0] = '\0';
                st->cand_scroll = 0;
                st->cand_scroll_px = 0;
                st->edit_target = EDIT_NONE;
                kbit_ui_clear_focus(&app->ui);
                mark_dirty(app);
                return;
            }
            if (sym == KBIT_KEY_RETURN || sym == KBIT_KEY_KP_ENTER) {
                st->edit_target = EDIT_NONE;
                kbit_ui_clear_focus(&app->ui);
                mark_dirty(app);
                return;
            }
            kbit_ui_key(&app->ui, sym, mods, utf8);
            st->cand_scroll = 0;
            st->cand_scroll_px = 0;
            mark_dirty(app);
            return;
        }
        kbit_ui_key(&app->ui, sym, mods, utf8);
        mark_dirty(app);
        return;
    }

    if ((mods & KBIT_MOD_CTRL) && (sym == 'q' || sym == 'Q')) {
        kbit_loop_quit(&app->loop);
        return;
    }
    if (!(mods & (KBIT_MOD_CTRL | KBIT_MOD_ALT | KBIT_MOD_LOGO)) && sym == 'q') {
        kbit_loop_quit(&app->loop);
        return;
    }
    if ((mods & KBIT_MOD_CTRL) && (sym == 'v' || sym == 'V')) {
        char clip[4096];
        size_t clen = 0;
        if (kbit_wl_clipboard_read(app->wl, clip, sizeof(clip), &clen)) {
            char url[KDOWN_MAX_URL];
            if (extract_first_url(clip, clen, url, sizeof(url))) {
                handle_incoming_url(app, url, NULL, NULL, "auto", NULL, 0);
            } else {
                set_status(app, "Clipboard does not contain an HTTP(S) URL", 3000);
            }
        } else {
            set_status(app, "Clipboard is empty", 2000);
        }
        return;
    }
    if (!(mods & (KBIT_MOD_CTRL | KBIT_MOD_ALT | KBIT_MOD_LOGO)) && sym == 's') {
        toggle_settings_mode(app);
        return;
    }

    if (st->mode == MODE_SETTINGS) {
        size_t total = kdown_settings_row_count(st);
        int vis = ui_visible_rows(app->ph, app->ui_scale, MODE_SETTINGS);
        if (sym == KBIT_KEY_ESCAPE) {
            st->mode = MODE_DOWNLOADS;
            update_title(app);
            mark_dirty(app);
            return;
        }
        if (sym == KBIT_KEY_DOWN || sym == 'j') {
            if (total > 0 && st->settings_sel + 1 < total) {
                st->settings_sel++;
                clamp_scroll(total, st->settings_sel, &st->settings_scroll, vis);
                st->settings_scroll_px = settings_scroll_px_for_row(st->settings_scroll, app->ui_scale);
                mark_dirty(app);
            }
            return;
        }
        if (sym == KBIT_KEY_UP || sym == 'k') {
            if (st->settings_sel > 0) {
                st->settings_sel--;
                clamp_scroll(total, st->settings_sel, &st->settings_scroll, vis);
                st->settings_scroll_px = settings_scroll_px_for_row(st->settings_scroll, app->ui_scale);
                mark_dirty(app);
            }
            return;
        }
        if (sym == KBIT_KEY_LEFT || sym == 'h') {
            if (st->settings_sel == SET_ROW_PRIV_MODE) {
                st->settings.privacy.mode =
                    (kdown_privacy_mode_t)((st->settings.privacy.mode + PRIV_COUNT - 1) % PRIV_COUNT);
                save_current_config(app);
                sync_tor_manager(app);
                mark_dirty(app);
            }
            return;
        }
        if (sym == KBIT_KEY_RIGHT || sym == 'l') {
            if (st->settings_sel == SET_ROW_PRIV_MODE) {
                st->settings.privacy.mode =
                    (kdown_privacy_mode_t)((st->settings.privacy.mode + 1) % PRIV_COUNT);
                save_current_config(app);
                sync_tor_manager(app);
                mark_dirty(app);
            }
            return;
        }
        if (sym == KBIT_KEY_RETURN || sym == KBIT_KEY_KP_ENTER || sym == KBIT_KEY_SPACE) {
            activate_settings_row(app, st->settings_sel, false);
            return;
        }
        if (sym == 'e') {
            activate_settings_row(app, st->settings_sel, true);
            return;
        }
        if (sym == 'a') {
            begin_edit(app, EDIT_SET_NEW_EXT, 0, "Extension (e.g. .iso, .pdf):", "");
            return;
        }
        if (sym == 'x' || sym == KBIT_KEY_DELETE || sym == KBIT_KEY_BACKSPACE) {
            if (st->settings_sel >= SET_ROW_EXT_BASE &&
                st->settings_sel < SET_ROW_EXT_BASE + st->settings.ext_rule_count) {
                delete_settings_ext_rule(app, st->settings_sel - SET_ROW_EXT_BASE);
            }
            return;
        }
        return;
    }

    if (st->mode == MODE_PROBING) {
        if (sym == KBIT_KEY_ESCAPE) {
            app->pending_probe = false;
            ytdlp_probe_cancel(&app->probe);
            st->mode = MODE_DOWNLOADS;
            set_status(app, "Cancelled fetch", 2000);
            update_title(app);
            sync_loop_fds(app);
        }
        return;
    }

    if (st->mode == MODE_PICKER) {
        int vis = ui_visible_rows(app->ph, app->ui_scale, MODE_PICKER);
        if (sym == KBIT_KEY_ESCAPE) {
            if (st->cand_filter[0]) {
                st->cand_filter[0] = '\0';
                st->cand_scroll = 0;
                st->cand_scroll_px = 0;
                mark_dirty(app);
                return;
            }
            kdown_state_clear_candidates(st);
            st->cand_filter[0] = '\0';
            st->mode = MODE_DOWNLOADS;
            update_title(app);
            mark_dirty(app);
            return;
        }
        if (sym == KBIT_KEY_RETURN || sym == KBIT_KEY_KP_ENTER) {
            start_selected_downloads(app);
            return;
        }
        if (st->cand_count > 1 && sym == '/') {
            st->edit_target = EDIT_PICKER_FILTER;
            kbit_ui_set_focus(&app->ui, "cand_filter");
            mark_dirty(app);
            return;
        }
        if (st->cand_count > 0 &&
            (sym == 'n' || sym == 'N' ||
             sym == 'r' || sym == 'R' ||
             sym == KDOWN_KEY_F2)) {
            begin_filename_edit(app);
            return;
        }
        if (sym == 'd' || sym == 'D') {
            const char *cur = st->picker_dest_override[0]
                              ? st->picker_dest_override
                              : (st->cand_count > 0 && st->cands[0].dest_dir[0]
                                     ? st->cands[0].dest_dir : st->download_dir);
            trigger_folder_select(app, PICK_PICKER_OVERRIDE, EDIT_PICKER_DIR, 0,
                                  cur, "Destination folder:", sym == 'D');
            return;
        }
        if (st->picker_kind == DL_KIND_MEDIA) {
            if (sym == 'v' || sym == 'V') {
                toggle_picker_media_mode(st, st->quality != QUAL_AUDIO);
                refresh_picker_media_destinations(app);
                mark_dirty(app);
                return;
            }
            if (sym == KBIT_KEY_DOWN || sym == 'j') {
                move_picker_selection(st, 1, app->ui_scale, vis);
                mark_dirty(app);
                return;
            }
            if (sym == KBIT_KEY_UP || sym == 'k') {
                move_picker_selection(st, -1, app->ui_scale, vis);
                mark_dirty(app);
                return;
            }
            if (sym == KBIT_KEY_SPACE) {
                if (st->cand_sel < st->cand_count) {
                    st->cands[st->cand_sel].selected = !st->cands[st->cand_sel].selected;
                    refresh_picker_media_destinations(app);
                    mark_dirty(app);
                }
                return;
            }
            if (sym == 'a') {
                size_t vis_total = 0, vis_sel = 0;
                for (size_t i = 0; i < st->cand_count; i++) {
                    if (ui_cand_matches_filter(&st->cands[i], st->cand_filter)) {
                        vis_total++;
                        if (st->cands[i].selected) vis_sel++;
                    }
                }
                bool any_unselected = (vis_sel < vis_total);
                for (size_t i = 0; i < st->cand_count; i++) {
                    if (ui_cand_matches_filter(&st->cands[i], st->cand_filter)) {
                        st->cands[i].selected = any_unselected;
                    }
                }
                refresh_picker_media_destinations(app);
                mark_dirty(app);
                return;
            }
            if (sym == KBIT_KEY_LEFT || sym == 'h') {
                cycle_picker_quality(st, -1);
                refresh_picker_media_destinations(app);
                mark_dirty(app);
                return;
            }
            if (sym == KBIT_KEY_RIGHT || sym == 'l' || sym == KBIT_KEY_TAB) {
                cycle_picker_quality(st, 1);
                refresh_picker_media_destinations(app);
                mark_dirty(app);
                return;
            }
            if (sym == 'f' || sym == 'F') {
                if (!app->has_ffmpeg) {
                    set_status(app, "Format conversion requires ffmpeg", 2500);
                    return;
                }
                if (st->quality == QUAL_AUDIO) {
                    st->dl_opts.audio_fmt =
                        (kdown_audio_fmt_t)((st->dl_opts.audio_fmt + 1) % AUD_FMT_COUNT);
                } else {
                    st->dl_opts.video_fmt =
                        (kdown_video_fmt_t)((st->dl_opts.video_fmt + 1) % VID_FMT_COUNT);
                }
                mark_dirty(app);
                return;
            }
            if (sym == 'c' || sym == 'C') {
                kdown_picker_info_t pinfo;
                ytdlp_compute_picker_info(st, st->quality, st->dl_opts.video_fmt,
                                          app->has_ffmpeg, &pinfo);
                if (!pinfo.can_subs) {
                    set_status(app, pinfo.sub_disabled_reason
                                    ? pinfo.sub_disabled_reason
                                    : "Subtitles unavailable", 2000);
                    return;
                }
                kdown_sub_mode_t next = (kdown_sub_mode_t)((st->dl_opts.sub_mode + 1) % SUB_COUNT);
                if (next == SUB_EMBED && !pinfo.can_embed_subs) next = SUB_OFF;
                st->dl_opts.sub_mode = next;
                mark_dirty(app);
                return;
            }
            if (sym == 'g' || sym == 'G') {
                kdown_picker_info_t pinfo;
                ytdlp_compute_picker_info(st, st->quality, st->dl_opts.video_fmt,
                                          app->has_ffmpeg, &pinfo);
                if (pinfo.can_subs && pinfo.sub_lang_count > 1) {
                    ytdlp_cycle_sub_lang(&pinfo, st->dl_opts.sub_lang,
                                         sizeof(st->dl_opts.sub_lang));
                    mark_dirty(app);
                }
                return;
            }
            if (sym == 'm' || sym == 'M') {
                if (!app->has_ffmpeg) {
                    set_status(app, "Metadata embedding requires ffmpeg", 2500);
                    return;
                }
                st->dl_opts.embed_metadata = !st->dl_opts.embed_metadata;
                mark_dirty(app);
                return;
            }
            if (sym == 't' || sym == 'T') {
                kdown_picker_info_t pinfo;
                ytdlp_compute_picker_info(st, st->quality, st->dl_opts.video_fmt,
                                          app->has_ffmpeg, &pinfo);
                if (!pinfo.can_thumb) {
                    set_status(app, pinfo.thumb_disabled_reason
                                    ? pinfo.thumb_disabled_reason
                                    : "Thumbnail embedding unavailable", 2500);
                    return;
                }
                st->dl_opts.embed_thumbnail = !st->dl_opts.embed_thumbnail;
                mark_dirty(app);
                return;
            }
            if (sym >= '1' && sym <= '7') {
                if (select_picker_quality_slot(st, (int)(sym - '1'))) {
                    refresh_picker_media_destinations(app);
                    mark_dirty(app);
                }
                return;
            }
        }
        return;
    }

    /* MODE_DOWNLOADS */
    int vis = ui_visible_rows(app->ph, app->ui_scale, MODE_DOWNLOADS);
    if (sym == KBIT_KEY_DOWN || sym == 'j') {
        if (st->dl_count > 0 && st->dl_sel + 1 < st->dl_count) {
            st->dl_sel++;
            clamp_scroll_px(st->dl_count, st->dl_sel, &st->dl_scroll,
                            &st->dl_scroll_px, 58 * app->ui_scale, vis);
            mark_dirty(app);
        }
    } else if (sym == KBIT_KEY_UP || sym == 'k') {
        if (st->dl_sel > 0) {
            st->dl_sel--;
            clamp_scroll_px(st->dl_count, st->dl_sel, &st->dl_scroll,
                            &st->dl_scroll_px, 58 * app->ui_scale, vis);
            mark_dirty(app);
        }
    } else if (sym == 'c' || sym == 'x') {
        if (st->dl_sel < st->dl_count) {
            kdown_dl_t *dl = &st->dls[st->dl_sel];
            if (dl->status == DL_RUNNING || dl->status == DL_QUEUED) {
                dl_cancel_item(dl);
                pump_downloads_if_ready(app);
                sync_loop_fds(app);
                set_status(app, "Cancelled & cleaned temporary files", 2500);
                update_title(app);
            } else {
                kdown_state_remove_download(st, st->dl_sel);
                clamp_scroll_px(st->dl_count, st->dl_sel, &st->dl_scroll,
                                &st->dl_scroll_px, 58 * app->ui_scale, vis);
                mark_dirty(app);
            }
        }
    } else if (sym == KBIT_KEY_DELETE || sym == KBIT_KEY_BACKSPACE) {
        if (st->dl_sel < st->dl_count) {
            kdown_state_remove_download(st, st->dl_sel);
            clamp_scroll_px(st->dl_count, st->dl_sel, &st->dl_scroll,
                            &st->dl_scroll_px, 58 * app->ui_scale, vis);
            pump_downloads_if_ready(app);
            sync_loop_fds(app);
            update_title(app);
            mark_dirty(app);
        }
    } else if (sym == 'r') {
        if (st->dl_sel < st->dl_count) {
            kdown_dl_t *dl = &st->dls[st->dl_sel];
            if (dl->status == DL_ERROR || dl->status == DL_CANCELLED) {
                dl->status = DL_QUEUED;
                dl->percent = 0.0f;
                dl->err_msg[0] = '\0';
                if (st->settings.privacy.mode == PRIV_TOR) sync_tor_manager(app);
                else refresh_privacy_status(app);
                pump_downloads_if_ready(app);
                update_title(app);
                mark_dirty(app);
            }
        }
    } else if (sym == 'C') {
        size_t i = 0;
        while (i < st->dl_count) {
            if (st->dls[i].status == DL_DONE ||
                st->dls[i].status == DL_CANCELLED ||
                st->dls[i].status == DL_ERROR) {
                kdown_state_remove_download(st, i);
            } else {
                i++;
            }
        }
        clamp_scroll_px(st->dl_count, st->dl_sel, &st->dl_scroll,
                        &st->dl_scroll_px, 58 * app->ui_scale, vis);
        mark_dirty(app);
    }
}

static void on_pointer_move(void *user, int x, int y) {
    kdown_app_t *app = (kdown_app_t *)user;
    if (kbit_ui_mouse_move(&app->ui, x, y)) {
        mark_dirty(app);
    }
}

static void on_pointer_button_time(void *user, int x, int y, uint32_t button,
                                   bool pressed, uint32_t time_ms) {
    kdown_app_t *app = (kdown_app_t *)user;
    kbit_ui_mouse_button_time(&app->ui, x, y, button, pressed, time_ms);
    mark_dirty(app);
}

static void on_pointer_leave(void *user) {
    kdown_app_t *app = (kdown_app_t *)user;
    kbit_ui_mouse_leave(&app->ui);
    mark_dirty(app);
}

static void on_scroll_xy(void *user, double delta_x, double delta_y,
                         double px, double py) {
    kdown_app_t *app = (kdown_app_t *)user;
    (void)kbit_ui_mouse_move(&app->ui, (int)px, (int)py);
    kbit_ui_scroll_xy(&app->ui, delta_x, delta_y);
    mark_dirty(app);
}

static void on_resize(void *user, int pw, int ph, int scale_120, int ui_scale) {
    (void)scale_120;
    kdown_app_t *app = (kdown_app_t *)user;
    app->pw = pw;
    app->ph = ph;
    app->ui_scale = ui_scale > 0 ? ui_scale : 1;
    clamp_scroll_px(app->st.dl_count, app->st.dl_sel, &app->st.dl_scroll,
                    &app->st.dl_scroll_px, 58 * app->ui_scale,
                    ui_visible_rows(app->ph, app->ui_scale, MODE_DOWNLOADS));
    clamp_scroll_px(app->st.cand_count, app->st.cand_sel, &app->st.cand_scroll,
                    &app->st.cand_scroll_px, KDOWN_CAND_ROW_H * app->ui_scale,
                    ui_visible_rows(app->ph, app->ui_scale, MODE_PICKER));
    clamp_scroll(kdown_settings_row_count(&app->st), app->st.settings_sel,
                 &app->st.settings_scroll,
                 ui_visible_rows(app->ph, app->ui_scale, MODE_SETTINGS));
    app->st.settings_scroll_px = settings_scroll_px_for_row(app->st.settings_scroll,
                                                            app->ui_scale);
    mark_dirty(app);
}

static void on_drop(void *user, const char *data, size_t len) {
    kdown_app_t *app = (kdown_app_t *)user;
    char url[KDOWN_MAX_URL];
    if (extract_first_url(data, len, url, sizeof(url))) {
        handle_incoming_url(app, url, NULL, NULL, "auto", NULL, 0);
    }
}

static void on_close(void *user) {
    kdown_app_t *app = (kdown_app_t *)user;
    kbit_loop_quit(&app->loop);
}

static void on_text_preedit(void *user, const char *utf8, int c0, int c1) {
    kdown_app_t *app = (kdown_app_t *)user;
    kbit_ui_ime_preedit(&app->ui, utf8, c0, c1);
    mark_dirty(app);
}

static void on_text_commit(void *user, const char *utf8) {
    kdown_app_t *app = (kdown_app_t *)user;
    kbit_ui_ime_commit(&app->ui, utf8);
    mark_dirty(app);
}

/* ---- Watched Event-Loop File Descriptor Callbacks ---- */

static void on_ipc_line(const char *line, void *user) {
    kdown_app_t *app = (kdown_app_t *)user;
    bool is_raise = false;
    ipc_native_msg_t msg;
    if (!ipc_parse_line(line, &is_raise, &msg)) return;

    if (is_raise) {
        mark_dirty(app);
        return;
    }

    const char *media_ptrs[KDOWN_MAX_EXTRA_MEDIA];
    for (size_t i = 0; i < msg.media_count; i++) media_ptrs[i] = msg.media[i];
    handle_incoming_url(app, msg.url, msg.title, msg.filename, msg.kind,
                        media_ptrs, msg.media_count);
}

static void on_ipc_listen_fd(int fd, short revents, void *user) {
    (void)fd;
    (void)revents;
    kdown_app_t *app = (kdown_app_t *)user;
    ipc_server_accept(&app->ipc);
    sync_loop_fds(app);
}

static void on_ipc_client_fd(int fd, short revents, void *user) {
    (void)revents;
    kdown_app_t *app = (kdown_app_t *)user;
    for (int i = 0; i < IPC_MAX_CLIENTS; i++) {
        if (app->ipc.clients[i].fd == fd) {
            ipc_server_read_client(&app->ipc, i, on_ipc_line, app);
            sync_loop_fds(app);
            return;
        }
    }
}

static void on_picker_fd(int fd, short revents, void *user) {
    (void)revents;
    kdown_app_t *app = (kdown_app_t *)user;
    if (app->picker.pipe_fd != fd) return;
    char chosen[KDOWN_MAX_PATH];
    if (kbit_picker_poll(&app->picker, chosen, sizeof(chosen))) {
        picker_target_t pt = app->picker_target;
        int pidx = app->picker_index;
        app->picker_target = PICK_NONE;
        app->picker_index = 0;
        sync_loop_fds(app);
        if (chosen[0]) {
            apply_folder_choice(app, pt, pidx, chosen);
        } else {
            app->st.new_ext_pending[0] = '\0';
            set_status(app, NULL, 0);
        }
    }
}

static void on_probe_fd(int fd, short revents, void *user) {
    (void)revents;
    kdown_app_t *app = (kdown_app_t *)user;
    if (!app->probe.active || app->probe.pipe_fd != fd) return;
    bool finished = false;
    if (ytdlp_probe_poll(&app->probe, &app->st, &finished)) {
        if (finished) {
            if (app->st.probe_err[0]) set_status(app, app->st.probe_err, 4000);
            update_title(app);
            sync_loop_fds(app);
        }
        mark_dirty(app);
    }
}

static void on_tor_fd(int fd, short revents, void *user) {
    (void)revents;
    kdown_app_t *app = (kdown_app_t *)user;
    if (app->tor.pipe_fd != fd) return;
    bool just_ready = false;
    bool exited = false;
    if (tor_mgr_poll(&app->tor, &just_ready, &exited)) {
        refresh_privacy_status(app);
        if (just_ready) {
            if (app->pending_probe) {
                app->pending_probe = false;
                const char *ep[KDOWN_MAX_EXTRA_MEDIA];
                for (size_t k = 0; k < app->pending_extra_count; k++) ep[k] = app->pending_extra[k];
                if (!ytdlp_probe_start(&app->probe, &app->st,
                                       app->pending_url, app->pending_title,
                                       ep, app->pending_extra_count,
                                       &app->st.settings.privacy)) {
                    set_status(app,
                               app->st.probe_err[0] ? app->st.probe_err : "Failed to start yt-dlp",
                               4500);
                }
            }
            (void)pump_downloads_if_ready(app);
            update_title(app);
        } else if (exited) {
            if (app->pending_probe) {
                app->pending_probe = false;
                app->st.mode = MODE_DOWNLOADS;
                set_status(app,
                           app->tor.last_err[0] ? app->tor.last_err
                                                : "Privacy block: Tor exited before ready",
                           4500);
            }
            (void)pump_downloads_if_ready(app);
            update_title(app);
        }
        sync_loop_fds(app);
        mark_dirty(app);
    }
}

static void on_dl_fd(int fd, short revents, void *user) {
    (void)revents;
    kdown_app_t *app = (kdown_app_t *)user;
    for (size_t i = 0; i < app->st.dl_count; i++) {
        kdown_dl_t *dl = &app->st.dls[i];
        if (dl->status == DL_RUNNING && dl->pipe_fd == fd) {
            kdown_dl_status_t prev = dl->status;
            if (dl_poll_item(dl)) {
                mark_dirty(app);
                if (dl->status != prev) {
                    (void)pump_downloads_if_ready(app);
                    update_title(app);
                    sync_loop_fds(app);
                }
            }
            return;
        }
    }
}

static void on_sigchld(void *user) {
    (void)user;
    ytdlp_reap_cancelled(false);
}

static void sync_loop_fds(kdown_app_t *app) {
    app->loop.fd_count = 0;
    if (app->ipc.listen_fd >= 0) {
        kbit_loop_watch_fd(&app->loop, app->ipc.listen_fd, POLLIN, on_ipc_listen_fd, app);
    }
    for (int i = 0; i < IPC_MAX_CLIENTS; i++) {
        if (app->ipc.clients[i].fd >= 0) {
            kbit_loop_watch_fd(&app->loop, app->ipc.clients[i].fd, POLLIN, on_ipc_client_fd, app);
        }
    }
    if (app->picker.pipe_fd >= 0) {
        kbit_loop_watch_fd(&app->loop, app->picker.pipe_fd, POLLIN, on_picker_fd, app);
    }
    if (app->probe.active && app->probe.pipe_fd >= 0) {
        kbit_loop_watch_fd(&app->loop, app->probe.pipe_fd, POLLIN, on_probe_fd, app);
    }
    if (app->tor.pipe_fd >= 0) {
        kbit_loop_watch_fd(&app->loop, app->tor.pipe_fd, POLLIN, on_tor_fd, app);
    }
    for (size_t i = 0; i < app->st.dl_count; i++) {
        if (app->st.dls[i].status == DL_RUNNING && app->st.dls[i].pipe_fd >= 0) {
            kbit_loop_watch_fd(&app->loop, app->st.dls[i].pipe_fd, POLLIN, on_dl_fd, app);
        }
    }
}

/* ---- Firefox Native Messaging Host Mode ---- */

static int run_native_msg_mode(void) {
    signal(SIGPIPE, SIG_IGN);

    char *json = NULL;
    size_t jlen = 0;
    if (!ipc_read_native_frame(STDIN_FILENO, &json, &jlen)) {
        const char *err = "{\"ok\":false,\"error\":\"invalid native messaging frame\"}";
        ipc_write_native_frame(STDOUT_FILENO, err, strlen(err));
        return 1;
    }

    ipc_native_msg_t msg;
    bool parsed = ipc_parse_native_json(json, jlen, &msg);
    free(json);
    if (!parsed) {
        const char *err = "{\"ok\":false,\"error\":\"missing or invalid url\"}";
        ipc_write_native_frame(STDOUT_FILENO, err, strlen(err));
        return 0;
    }

    char cmd[IPC_CLIENT_BUF_SIZE];
    size_t clen = 0;
    if (!ipc_format_add_cmd(&msg, cmd, sizeof(cmd), &clen)) {
        const char *err = "{\"ok\":false,\"error\":\"failed to format IPC command\"}";
        ipc_write_native_frame(STDOUT_FILENO, err, strlen(err));
        return 0;
    }

    char sock_path[KDOWN_MAX_PATH];
    if (!ipc_socket_path(sock_path, sizeof(sock_path)) ||
        !ipc_launch_and_send(sock_path, cmd, clen)) {
        const char *err = "{\"ok\":false,\"error\":\"could not reach kdown\"}";
        ipc_write_native_frame(STDOUT_FILENO, err, strlen(err));
        return 0;
    }

    const char *ok = "{\"ok\":true}";
    ipc_write_native_frame(STDOUT_FILENO, ok, strlen(ok));
    return 0;
}

static void print_usage(void) {
    puts("Usage: kdown [OPTIONS] [URL]\n"
         "Minimalist native Wayland file & yt-dlp download manager with ISP privacy.\n\n"
         "Options:\n"
         "  --add URL       Send URL to running kdown (or launch kdown)\n"
         "  --file          Treat URL as a direct file download (curl)\n"
         "  --media         Treat URL as a media page (yt-dlp)\n"
         "  --native-msg    Run as Firefox Native Messaging host on stdin/stdout\n"
         "  -d, --dir DIR   Override default download directory for this session\n"
         "  -v, --version   Show version\n"
         "  -h, --help      Show this help");
}

int main(int argc, char **argv) {
    signal(SIGPIPE, SIG_IGN);

    /* Support symlink invocation as kdown-native-host */
    if (argc > 0 && argv[0]) {
        const char *base = strrchr(argv[0], '/');
        base = base ? base + 1 : argv[0];
        if (strcmp(base, "kdown-native-host") == 0) {
            return run_native_msg_mode();
        }
    }

    const char *cli_url = NULL;
    const char *cli_dir = NULL;
    const char *cli_kind = "auto";
    bool add_only = false;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--native-msg") == 0) {
            return run_native_msg_mode();
        } else if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            print_usage();
            return 0;
        } else if (strcmp(argv[i], "-v") == 0 || strcmp(argv[i], "--version") == 0) {
            printf("kdown %s\n", KDOWN_VERSION);
            return 0;
        } else if (strcmp(argv[i], "--add") == 0 && i + 1 < argc) {
            cli_url = argv[++i];
            add_only = true;
        } else if (strcmp(argv[i], "--file") == 0) {
            cli_kind = "file";
        } else if (strcmp(argv[i], "--media") == 0) {
            cli_kind = "media";
        } else if ((strcmp(argv[i], "-d") == 0 || strcmp(argv[i], "--dir") == 0) &&
                   i + 1 < argc) {
            cli_dir = argv[++i];
        } else if (argv[i][0] != '-') {
            cli_url = argv[i];
        } else {
            fprintf(stderr, "kdown: unknown option '%s'\n", argv[i]);
            return 1;
        }
    }

    char sock_path[KDOWN_MAX_PATH];
    if (ipc_socket_path(sock_path, sizeof(sock_path))) {
        if (cli_url && ytdlp_is_valid_url(cli_url)) {
            ipc_native_msg_t m;
            memset(&m, 0, sizeof(m));
            snprintf(m.url, sizeof(m.url), "%s", cli_url);
            snprintf(m.kind, sizeof(m.kind), "%s", cli_kind);
            char cmd[IPC_CLIENT_BUF_SIZE];
            size_t clen = 0;
            if (ipc_format_add_cmd(&m, cmd, sizeof(cmd), &clen)) {
                if (add_only) return ipc_launch_and_send(sock_path, cmd, clen) ? 0 : 1;
                if (ipc_send_line(sock_path, cmd, clen)) return 0;
            }
        } else if (add_only) {
            fprintf(stderr, "kdown: invalid URL for --add\n");
            return 1;
        }
    }

    kdown_app_t app;
    memset(&app, 0, sizeof(app));
    snprintf(app.win_title, sizeof(app.win_title), "kdown");
    kdown_state_init(&app.st);
    ytdlp_probe_init(&app.probe);
    tor_mgr_init(&app.tor);
    kbit_picker_init(&app.picker);
    ipc_server_reset(&app.ipc);
    kbit_ui_init(&app.ui);

    config_default(&app.cfg);
    if (config_user_path(app.cfg_path, sizeof(app.cfg_path))) {
        config_bootstrap(app.cfg_path, KDOWN_SYS_CONFIG_PATH);
        config_load_file(app.cfg_path, &app.cfg);
    }

    if (cli_dir && *cli_dir) {
        config_expand_tilde(cli_dir, app.cfg.download_dir, sizeof(app.cfg.download_dir));
        snprintf(app.cfg.settings.cat_dirs[CAT_DEFAULT], KDOWN_MAX_PATH,
                 "%s", app.cfg.download_dir);
    }

    app.st.settings = app.cfg.settings;
    kdown_state_set_download_dir(&app.st, app.cfg.download_dir);
    app.st.quality = app.cfg.default_quality;
    app.st.max_concurrent = app.cfg.max_concurrent;
    app.st.file_dialog = app.cfg.file_dialog;
    app.has_ffmpeg = ytdlp_has_binary("ffmpeg");
    app.st.has_ffmpeg = app.has_ffmpeg;
    app.st.has_ffmpeg_checked = true;

    if (!ipc_server_init(&app.ipc, NULL)) {
        if (sock_path[0] && ipc_send_line(sock_path, "RAISE\n", 6)) {
            kdown_state_free(&app.st);
            return 0;
        }
    }

    kbit_wl_config_t wcfg = {
        .app_id = KDOWN_APP_ID,
        .title = "kdown",
        .init_w = KDOWN_DEFAULT_W,
        .init_h = KDOWN_DEFAULT_H,
        .enable_dnd = true,
        .enable_clipboard = true,
        .subsurface_mode = false,
    };
    kbit_wl_callbacks_t wcbs = {
        .on_key = on_key,
        .on_pointer_move = on_pointer_move,
        .on_pointer_button_time = on_pointer_button_time,
        .on_pointer_leave = on_pointer_leave,
        .on_scroll_xy = on_scroll_xy,
        .on_resize = on_resize,
        .on_drop = on_drop,
        .on_close = on_close,
        .on_text_commit = on_text_commit,
        .on_text_preedit = on_text_preedit,
    };

    app.wl = kbit_wl_create(&wcfg, &wcbs, &app);
    if (!app.wl) {
        fprintf(stderr, "kdown: failed to connect to Wayland display\n");
        ipc_server_close(&app.ipc);
        kdown_state_free(&app.st);
        return 1;
    }

    int scale_120 = 120;
    kbit_wl_get_size(app.wl, &app.pw, &app.ph, &scale_120, &app.ui_scale);
    kbit_loop_init(&app.loop, app.wl);
    kbit_loop_set_ui(&app.loop, &app.ui, draw_kdown_ui, &app);
    kbit_loop_set_sigchld(&app.loop, on_sigchld, &app);

    refresh_privacy_status(&app);
    sync_tor_manager(&app);
    sync_loop_fds(&app);

    if (cli_url && *cli_url) {
        handle_incoming_url(&app, cli_url, NULL, NULL, cli_kind, NULL, 0);
    }

    kbit_loop_run(&app.loop);

    kbit_loop_free(&app.loop);
    kbit_picker_cancel(&app.picker);
    ytdlp_probe_cancel(&app.probe);
    kdown_state_free(&app.st);
    tor_mgr_stop(&app.tor);
    ytdlp_reap_cancelled(true);
    ipc_server_close(&app.ipc);
    kbit_wl_destroy(app.wl);
    return 0;
}
