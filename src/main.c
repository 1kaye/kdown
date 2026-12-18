#include "config.h"
#include "ipc.h"
#include "kdown.h"
#include "picker.h"
#include "ui.h"
#include "wl.h"
#include "ytdlp.h"

#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>
#include <xkbcommon/xkbcommon-keysyms.h>

#define KDOWN_VERSION "0.1.0"

static volatile sig_atomic_t g_stop_requested = 0;
static volatile sig_atomic_t g_sigchld_received = 0;

static void on_term_signal(int sig) {
    (void)sig;
    g_stop_requested = 1;
}

static void on_chld_signal(int sig) {
    (void)sig;
    g_sigchld_received = 1;
}

static void install_signal_handlers(void) {
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0; /* No SA_RESTART so poll() wakes cleanly */
    sa.sa_handler = on_term_signal;
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGINT, &sa, NULL);

    sa.sa_flags = SA_NOCLDSTOP; /* No SA_RESTART so poll() wakes to reap cancelled children */
    sa.sa_handler = on_chld_signal;
    sigaction(SIGCHLD, &sa, NULL);
}

typedef struct {
    struct kdown_wl *wl;
    kdown_state_t st;
    kdown_config_t cfg;
    char cfg_path[KDOWN_MAX_PATH];
    ipc_server_t ipc;
    ytdlp_probe_t probe;
    kdown_picker_t picker;
    bool has_ffmpeg;
    bool dirty;
    bool quit;
    int pw;
    int ph;
    int ui_scale;
    wl_cursor_t cur_cursor;
} kdown_app_t;

static int64_t now_mono_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000LL + (int64_t)(ts.tv_nsec / 1000000LL);
}

static int min_timeout(int cur, int64_t target_ms, int64_t now_ms) {
    int64_t d = target_ms - now_ms;
    int ms = (d <= 0) ? 0 : (d > INT_MAX ? INT_MAX : (int)d);
    return (cur < 0 || ms < cur) ? ms : cur;
}

static void save_current_config(kdown_app_t *app) {
    snprintf(app->cfg.download_dir, sizeof(app->cfg.download_dir),
             "%s", app->st.download_dir);
    app->cfg.default_quality = app->st.quality;
    app->cfg.max_concurrent = app->st.max_concurrent;
    app->cfg.file_dialog = app->st.file_dialog;
    if (app->cfg_path[0]) {
        config_save_file(app->cfg_path, &app->cfg);
    }
}

static void clamp_scroll(size_t count, size_t sel, size_t *scroll, int vis_rows) {
    if (vis_rows < 1) vis_rows = 1;
    size_t vr = (size_t)vis_rows;
    if (count == 0) {
        *scroll = 0;
        return;
    }
    if (sel < *scroll) *scroll = sel;
    if (sel >= *scroll + vr) *scroll = sel - vr + 1;
    if (count > vr && *scroll > count - vr) *scroll = count - vr;
    if (count <= vr) *scroll = 0;
}

static void update_title(kdown_app_t *app) {
    if (!app->wl) return;
    int running = 0;
    for (size_t i = 0; i < app->st.dl_count; i++) {
        if (app->st.dls[i].status == DL_RUNNING) running++;
    }
    char title[64];
    if (running > 0) {
        snprintf(title, sizeof(title), "kdown (%d downloading)", running);
    } else if (app->st.mode == MODE_PROBING) {
        snprintf(title, sizeof(title), "kdown - fetching...");
    } else if (app->st.mode == MODE_PICKER) {
        snprintf(title, sizeof(title), "kdown - select video");
    } else {
        snprintf(title, sizeof(title), "kdown");
    }
    wl_set_title(app->wl, title);
}

static void start_probe(kdown_app_t *app, const char *url, const char *title,
                        const char *const *extra, size_t extra_count) {
    if (!ytdlp_is_valid_url(url)) {
        kdown_state_set_status(&app->st, "Invalid URL (expected http:// or https://)",
                               now_mono_ms(), 3000);
        app->dirty = true;
        return;
    }
    if (!ytdlp_probe_start(&app->probe, &app->st, url, title, extra, extra_count)) {
        kdown_state_set_status(&app->st,
                               app->st.probe_err[0] ? app->st.probe_err : "Failed to start yt-dlp",
                               now_mono_ms(), 4000);
    } else {
        kdown_state_set_status(&app->st, NULL, 0, 0);
    }
    update_title(app);
    app->dirty = true;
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
        if (tlen == 1 && data[start] == '-') continue; /* Never treat "-" as URL */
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

static void begin_dir_edit(kdown_app_t *app) {
    app->st.dir_editing = true;
    snprintf(app->st.dir_buf, sizeof(app->st.dir_buf), "%s", app->st.download_dir);
    app->st.dir_cursor = strlen(app->st.dir_buf);
    app->dirty = true;
}

static void trigger_dir_change(kdown_app_t *app, bool force_inline) {
    if (!force_inline && app->st.file_dialog) {
        if (app->picker.pipe_fd >= 0) return; /* Already open */
        if (picker_open_dir(&app->picker, app->st.download_dir)) {
            kdown_state_set_status(&app->st, "Choose download folder...", now_mono_ms(), 3000);
            app->dirty = true;
            return;
        }
    }
    begin_dir_edit(app);
}

static void commit_dir_edit(kdown_app_t *app) {
    char expanded[KDOWN_MAX_PATH];
    config_expand_tilde(app->st.dir_buf, expanded, sizeof(expanded));
    size_t len = strlen(expanded);
    while (len > 1 && expanded[len - 1] == '/') expanded[--len] = '\0';

    if (!expanded[0]) {
        kdown_state_set_status(&app->st, "Folder path cannot be empty", now_mono_ms(), 3000);
    } else if (!config_mkdir_p(expanded)) {
        kdown_state_set_status(&app->st, "Cannot access or create folder", now_mono_ms(), 3500);
    } else {
        snprintf(app->st.download_dir, sizeof(app->st.download_dir), "%s", expanded);
        save_current_config(app);
        kdown_state_set_status(&app->st, "Download folder saved", now_mono_ms(), 2500);
    }
    app->st.dir_editing = false;
    app->dirty = true;
}

static void start_selected_downloads(kdown_app_t *app) {
    if (app->st.mode != MODE_PICKER || app->st.cand_count == 0) return;

    size_t sel_cnt = kdown_state_selected_cand_count(&app->st);
    int added = 0;

    if (sel_cnt == 0) {
        size_t idx = app->st.cand_sel < app->st.cand_count ? app->st.cand_sel : 0;
        const kdown_candidate_t *c = &app->st.cands[idx];
        if (kdown_state_add_download(&app->st, c->url, c->title,
                                     app->st.download_dir, app->st.quality)) {
            added++;
        }
    } else {
        for (size_t i = 0; i < app->st.cand_count; i++) {
            if (!app->st.cands[i].selected) continue;
            const kdown_candidate_t *c = &app->st.cands[i];
            if (kdown_state_add_download(&app->st, c->url, c->title,
                                         app->st.download_dir, app->st.quality)) {
                added++;
            }
        }
    }

    kdown_state_clear_candidates(&app->st);
    app->st.mode = MODE_DOWNLOADS;
    if (app->st.dl_count > 0) {
        app->st.dl_sel = app->st.dl_count - 1;
        clamp_scroll(app->st.dl_count, app->st.dl_sel, &app->st.dl_scroll,
                     ui_visible_rows(app->ph, app->ui_scale, MODE_DOWNLOADS));
    }

    ytdlp_pump_queue(&app->st, app->has_ffmpeg);
    if (added > 0) {
        char msg[64];
        snprintf(msg, sizeof(msg), "Queued %d download%s (%s)",
                 added, added == 1 ? "" : "s",
                 kdown_quality_label(app->st.quality));
        kdown_state_set_status(&app->st, msg, now_mono_ms(), 2500);
    }
    save_current_config(app);
    update_title(app);
    app->dirty = true;
}

/* ---- Wayland Callbacks ---- */

static void on_dir_edit_key(kdown_app_t *app, uint32_t sym, uint32_t mods, const char *utf8) {
    kdown_state_t *st = &app->st;
    size_t len = strlen(st->dir_buf);
    if (st->dir_cursor > len) st->dir_cursor = len;

    if (sym == XKB_KEY_Escape) {
        st->dir_editing = false;
        app->dirty = true;
        return;
    }
    if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) {
        commit_dir_edit(app);
        return;
    }
    if ((mods & WL_MOD_CTRL) && (sym == XKB_KEY_u || sym == XKB_KEY_U)) {
        st->dir_buf[0] = '\0';
        st->dir_cursor = 0;
        app->dirty = true;
        return;
    }
    if (sym == XKB_KEY_BackSpace) {
        if (st->dir_cursor > 0) {
            memmove(st->dir_buf + st->dir_cursor - 1,
                    st->dir_buf + st->dir_cursor,
                    len - st->dir_cursor + 1);
            st->dir_cursor--;
            app->dirty = true;
        }
        return;
    }
    if (sym == XKB_KEY_Delete) {
        if (st->dir_cursor < len) {
            memmove(st->dir_buf + st->dir_cursor,
                    st->dir_buf + st->dir_cursor + 1,
                    len - st->dir_cursor);
            app->dirty = true;
        }
        return;
    }
    if (sym == XKB_KEY_Left) {
        if (st->dir_cursor > 0) { st->dir_cursor--; app->dirty = true; }
        return;
    }
    if (sym == XKB_KEY_Right) {
        if (st->dir_cursor < len) { st->dir_cursor++; app->dirty = true; }
        return;
    }
    if (sym == XKB_KEY_Home) {
        st->dir_cursor = 0; app->dirty = true;
        return;
    }
    if (sym == XKB_KEY_End) {
        st->dir_cursor = len; app->dirty = true;
        return;
    }
    if (!(mods & (WL_MOD_CTRL | WL_MOD_ALT | WL_MOD_LOGO)) && utf8 && utf8[0]) {
        size_t ulen = strlen(utf8);
        bool printable = true;
        for (size_t i = 0; i < ulen; i++) {
            if ((unsigned char)utf8[i] < 0x20 || (unsigned char)utf8[i] == 0x7f) {
                printable = false;
                break;
            }
        }
        if (printable && len + ulen < sizeof(st->dir_buf)) {
            memmove(st->dir_buf + st->dir_cursor + ulen,
                    st->dir_buf + st->dir_cursor,
                    len - st->dir_cursor + 1);
            memcpy(st->dir_buf + st->dir_cursor, utf8, ulen);
            st->dir_cursor += ulen;
            app->dirty = true;
        }
    }
}

static void on_key(void *user, uint32_t sym, uint32_t mods, const char *utf8) {
    kdown_app_t *app = (kdown_app_t *)user;
    kdown_state_t *st = &app->st;

    if (st->dir_editing) {
        on_dir_edit_key(app, sym, mods, utf8);
        return;
    }

    /* Global shortcuts */
    if ((mods & WL_MOD_CTRL) && (sym == XKB_KEY_q || sym == XKB_KEY_Q)) {
        app->quit = true;
        return;
    }
    if (!(mods & (WL_MOD_CTRL | WL_MOD_ALT | WL_MOD_LOGO)) && sym == XKB_KEY_q) {
        app->quit = true;
        return;
    }
    if ((mods & WL_MOD_CTRL) && (sym == XKB_KEY_v || sym == XKB_KEY_V)) {
        char clip[4096];
        size_t clen = 0;
        if (wl_clipboard_read(app->wl, clip, sizeof(clip), &clen)) {
            char url[KDOWN_MAX_URL];
            if (extract_first_url(clip, clen, url, sizeof(url))) {
                start_probe(app, url, NULL, NULL, 0);
            } else {
                kdown_state_set_status(st, "Clipboard does not contain an HTTP(S) URL",
                                       now_mono_ms(), 3000);
                app->dirty = true;
            }
        } else {
            kdown_state_set_status(st, "Clipboard is empty", now_mono_ms(), 2000);
            app->dirty = true;
        }
        return;
    }
    if (((mods & WL_MOD_CTRL) && (sym == XKB_KEY_o || sym == XKB_KEY_O)) ||
        (!(mods & (WL_MOD_CTRL | WL_MOD_ALT | WL_MOD_LOGO)) && sym == XKB_KEY_d)) {
        trigger_dir_change(app, false);
        return;
    }
    if (!(mods & (WL_MOD_CTRL | WL_MOD_ALT | WL_MOD_LOGO)) && sym == XKB_KEY_D) {
        trigger_dir_change(app, true);
        return;
    }

    /* Mode-specific shortcuts */
    if (st->mode == MODE_PROBING) {
        if (sym == XKB_KEY_Escape) {
            ytdlp_probe_cancel(&app->probe);
            st->mode = MODE_DOWNLOADS;
            kdown_state_set_status(st, "Cancelled fetch", now_mono_ms(), 2000);
            update_title(app);
            app->dirty = true;
        }
        return;
    }

    if (st->mode == MODE_PICKER) {
        int vis = ui_visible_rows(app->ph, app->ui_scale, MODE_PICKER);
        if (sym == XKB_KEY_Escape) {
            kdown_state_clear_candidates(st);
            st->mode = MODE_DOWNLOADS;
            update_title(app);
            app->dirty = true;
            return;
        }
        if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) {
            start_selected_downloads(app);
            return;
        }
        if (sym == XKB_KEY_Down || sym == XKB_KEY_j) {
            if (st->cand_count > 0 && st->cand_sel + 1 < st->cand_count) {
                st->cand_sel++;
                clamp_scroll(st->cand_count, st->cand_sel, &st->cand_scroll, vis);
                app->dirty = true;
            }
            return;
        }
        if (sym == XKB_KEY_Up || sym == XKB_KEY_k) {
            if (st->cand_sel > 0) {
                st->cand_sel--;
                clamp_scroll(st->cand_count, st->cand_sel, &st->cand_scroll, vis);
                app->dirty = true;
            }
            return;
        }
        if (sym == XKB_KEY_space) {
            if (st->cand_sel < st->cand_count) {
                st->cands[st->cand_sel].selected = !st->cands[st->cand_sel].selected;
                app->dirty = true;
            }
            return;
        }
        if (sym == XKB_KEY_a) {
            bool any_unselected = (kdown_state_selected_cand_count(st) < st->cand_count);
            for (size_t i = 0; i < st->cand_count; i++) {
                st->cands[i].selected = any_unselected;
            }
            app->dirty = true;
            return;
        }
        if (sym == XKB_KEY_Left || sym == XKB_KEY_h) {
            st->quality = (kdown_quality_t)((st->quality + QUAL_COUNT - 1) % QUAL_COUNT);
            app->dirty = true;
            return;
        }
        if (sym == XKB_KEY_Right || sym == XKB_KEY_l || sym == XKB_KEY_Tab) {
            st->quality = (kdown_quality_t)((st->quality + 1) % QUAL_COUNT);
            app->dirty = true;
            return;
        }
        if (sym >= XKB_KEY_1 && sym <= XKB_KEY_5) {
            st->quality = (kdown_quality_t)(sym - XKB_KEY_1);
            app->dirty = true;
            return;
        }
        return;
    }

    /* MODE_DOWNLOADS */
    int vis = ui_visible_rows(app->ph, app->ui_scale, MODE_DOWNLOADS);
    if (sym == XKB_KEY_Down || sym == XKB_KEY_j) {
        if (st->dl_count > 0 && st->dl_sel + 1 < st->dl_count) {
            st->dl_sel++;
            clamp_scroll(st->dl_count, st->dl_sel, &st->dl_scroll, vis);
            app->dirty = true;
        }
    } else if (sym == XKB_KEY_Up || sym == XKB_KEY_k) {
        if (st->dl_sel > 0) {
            st->dl_sel--;
            clamp_scroll(st->dl_count, st->dl_sel, &st->dl_scroll, vis);
            app->dirty = true;
        }
    } else if (sym == XKB_KEY_c || sym == XKB_KEY_x) {
        if (st->dl_sel < st->dl_count) {
            kdown_dl_t *dl = &st->dls[st->dl_sel];
            if (dl->status == DL_RUNNING || dl->status == DL_QUEUED) {
                ytdlp_dl_cancel(dl);
                ytdlp_pump_queue(st, app->has_ffmpeg);
                update_title(app);
                app->dirty = true;
            } else {
                kdown_state_remove_download(st, st->dl_sel);
                clamp_scroll(st->dl_count, st->dl_sel, &st->dl_scroll, vis);
                app->dirty = true;
            }
        }
    } else if (sym == XKB_KEY_Delete || sym == XKB_KEY_BackSpace) {
        if (st->dl_sel < st->dl_count) {
            kdown_state_remove_download(st, st->dl_sel);
            clamp_scroll(st->dl_count, st->dl_sel, &st->dl_scroll, vis);
            ytdlp_pump_queue(st, app->has_ffmpeg);
            update_title(app);
            app->dirty = true;
        }
    } else if (sym == XKB_KEY_r) {
        if (st->dl_sel < st->dl_count) {
            kdown_dl_t *dl = &st->dls[st->dl_sel];
            if (dl->status == DL_ERROR || dl->status == DL_CANCELLED) {
                dl->status = DL_QUEUED;
                dl->percent = 0.0f;
                dl->err_msg[0] = '\0';
                ytdlp_pump_queue(st, app->has_ffmpeg);
                update_title(app);
                app->dirty = true;
            }
        }
    } else if (sym == XKB_KEY_C) {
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
        clamp_scroll(st->dl_count, st->dl_sel, &st->dl_scroll, vis);
        app->dirty = true;
    }
}

static void on_pointer_move(void *user, int x, int y) {
    kdown_app_t *app = (kdown_app_t *)user;
    kdown_hit_t hit = ui_hit_test(app->pw, app->ph, app->ui_scale, &app->st, x, y);

    bool new_hover_dir = (hit.kind == HIT_DIR_BAR);
    int new_hover_qual = (hit.kind == HIT_QUALITY_PILL) ? hit.index : -1;
    bool new_hover_btn = (hit.kind == HIT_DOWNLOAD_BTN);

    if (new_hover_dir != app->st.hover_dir ||
        new_hover_qual != app->st.hover_quality ||
        new_hover_btn != app->st.hover_dl_btn) {
        app->st.hover_dir = new_hover_dir;
        app->st.hover_quality = new_hover_qual;
        app->st.hover_dl_btn = new_hover_btn;
        app->dirty = true;
    }

    wl_cursor_t want = WL_CURSOR_DEFAULT;
    if (hit.kind == HIT_DIR_BAR) {
        want = app->st.dir_editing ? WL_CURSOR_TEXT : WL_CURSOR_POINTER;
    } else if (hit.kind == HIT_QUALITY_PILL || hit.kind == HIT_DOWNLOAD_BTN ||
               hit.kind == HIT_CANCEL_BTN || hit.kind == HIT_CAND_ROW ||
               hit.kind == HIT_DL_ROW) {
        want = WL_CURSOR_POINTER;
    }
    if (want != app->cur_cursor) {
        app->cur_cursor = want;
        wl_set_cursor(app->wl, want);
    }
}

static void on_pointer_leave(void *user) {
    kdown_app_t *app = (kdown_app_t *)user;
    if (app->st.hover_dir || app->st.hover_quality != -1 || app->st.hover_dl_btn) {
        app->st.hover_dir = false;
        app->st.hover_quality = -1;
        app->st.hover_dl_btn = false;
        app->dirty = true;
    }
}

static void on_pointer_button(void *user, int x, int y, uint32_t button, bool pressed) {
    kdown_app_t *app = (kdown_app_t *)user;
    if (!pressed || button != WL_BTN_LEFT) return;

    kdown_hit_t hit = ui_hit_test(app->pw, app->ph, app->ui_scale, &app->st, x, y);
    switch (hit.kind) {
        case HIT_DIR_BAR:
            if (!app->st.dir_editing) trigger_dir_change(app, false);
            break;
        case HIT_QUALITY_PILL:
            if (hit.index >= 0 && hit.index < QUAL_COUNT) {
                app->st.quality = (kdown_quality_t)hit.index;
                app->dirty = true;
            }
            break;
        case HIT_CAND_ROW:
            if (hit.index >= 0 && (size_t)hit.index < app->st.cand_count) {
                app->st.cand_sel = (size_t)hit.index;
                app->st.cands[hit.index].selected = !app->st.cands[hit.index].selected;
                app->dirty = true;
            }
            break;
        case HIT_DOWNLOAD_BTN:
            start_selected_downloads(app);
            break;
        case HIT_CANCEL_BTN:
            if (app->st.mode == MODE_PROBING) {
                ytdlp_probe_cancel(&app->probe);
                app->st.mode = MODE_DOWNLOADS;
                update_title(app);
                app->dirty = true;
            } else if (app->st.mode == MODE_PICKER) {
                kdown_state_clear_candidates(&app->st);
                app->st.mode = MODE_DOWNLOADS;
                update_title(app);
                app->dirty = true;
            }
            break;
        case HIT_DL_ROW:
            if (hit.index >= 0 && (size_t)hit.index < app->st.dl_count) {
                app->st.dl_sel = (size_t)hit.index;
                app->dirty = true;
            }
            break;
        case HIT_NONE:
            if (app->st.dir_editing) {
                app->st.dir_editing = false;
                app->dirty = true;
            }
            break;
    }
}

static void on_scroll(void *user, double delta_y) {
    kdown_app_t *app = (kdown_app_t *)user;
    int step = delta_y > 0.0 ? 1 : (delta_y < 0.0 ? -1 : 0);
    if (step == 0) return;

    if (app->st.mode == MODE_PICKER && app->st.cand_count > 0) {
        int vis = ui_visible_rows(app->ph, app->ui_scale, MODE_PICKER);
        size_t max_scroll = app->st.cand_count > (size_t)vis
                            ? app->st.cand_count - (size_t)vis : 0;
        if (step > 0 && app->st.cand_scroll < max_scroll) {
            app->st.cand_scroll++;
            app->dirty = true;
        } else if (step < 0 && app->st.cand_scroll > 0) {
            app->st.cand_scroll--;
            app->dirty = true;
        }
    } else if (app->st.mode == MODE_DOWNLOADS && app->st.dl_count > 0) {
        int vis = ui_visible_rows(app->ph, app->ui_scale, MODE_DOWNLOADS);
        size_t max_scroll = app->st.dl_count > (size_t)vis
                            ? app->st.dl_count - (size_t)vis : 0;
        if (step > 0 && app->st.dl_scroll < max_scroll) {
            app->st.dl_scroll++;
            app->dirty = true;
        } else if (step < 0 && app->st.dl_scroll > 0) {
            app->st.dl_scroll--;
            app->dirty = true;
        }
    }
}

static void on_resize(void *user, int pw, int ph, int ui_scale) {
    kdown_app_t *app = (kdown_app_t *)user;
    app->pw = pw;
    app->ph = ph;
    app->ui_scale = ui_scale > 0 ? ui_scale : 1;
    clamp_scroll(app->st.dl_count, app->st.dl_sel, &app->st.dl_scroll,
                 ui_visible_rows(app->ph, app->ui_scale, MODE_DOWNLOADS));
    clamp_scroll(app->st.cand_count, app->st.cand_sel, &app->st.cand_scroll,
                 ui_visible_rows(app->ph, app->ui_scale, MODE_PICKER));
    app->dirty = true;
}

static void on_drop(void *user, const char *data, size_t len) {
    kdown_app_t *app = (kdown_app_t *)user;
    char url[KDOWN_MAX_URL];
    if (extract_first_url(data, len, url, sizeof(url))) {
        start_probe(app, url, NULL, NULL, 0);
    }
}

static void on_close(void *user) {
    kdown_app_t *app = (kdown_app_t *)user;
    app->quit = true;
}

static void on_ipc_line(const char *line, void *user) {
    kdown_app_t *app = (kdown_app_t *)user;
    bool is_raise = false;
    ipc_native_msg_t msg;
    if (!ipc_parse_line(line, &is_raise, &msg)) return;

    if (is_raise) {
        app->dirty = true;
        return;
    }

    const char *media_ptrs[KDOWN_MAX_EXTRA_MEDIA];
    for (size_t i = 0; i < msg.media_count; i++) {
        media_ptrs[i] = msg.media[i];
    }
    start_probe(app, msg.url, msg.title, media_ptrs, msg.media_count);
}

static void redraw(kdown_app_t *app) {
    int pw = 0, ph = 0, stride = 0, scale = 1;
    uint32_t *px = wl_begin_frame(app->wl, &pw, &ph, &stride, &scale);
    if (!px) {
        /* Clear dirty on unrecoverable draw failure to avoid busy loop */
        app->dirty = false;
        return;
    }
    app->pw = pw;
    app->ph = ph;
    app->ui_scale = scale > 0 ? scale : 1;
    ui_render(px, pw, ph, stride, app->ui_scale, &app->st);
    wl_end_frame(app->wl);
    app->dirty = false;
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
         "Minimalist native Wayland yt-dlp download manager.\n\n"
         "Options:\n"
         "  --add URL       Send URL to running kdown (or launch kdown)\n"
         "  --native-msg    Run as Firefox Native Messaging host on stdin/stdout\n"
         "  -d, --dir DIR   Override download directory for this session\n"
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

    /* If --add or URL passed and an instance is already running, forward via IPC */
    char sock_path[KDOWN_MAX_PATH];
    if (ipc_socket_path(sock_path, sizeof(sock_path))) {
        if (cli_url && ytdlp_is_valid_url(cli_url)) {
            ipc_native_msg_t m;
            memset(&m, 0, sizeof(m));
            snprintf(m.url, sizeof(m.url), "%s", cli_url);
            char cmd[IPC_CLIENT_BUF_SIZE];
            size_t clen = 0;
            if (ipc_format_add_cmd(&m, cmd, sizeof(cmd), &clen)) {
                if (add_only) {
                    return ipc_launch_and_send(sock_path, cmd, clen) ? 0 : 1;
                }
                if (ipc_send_line(sock_path, cmd, clen)) {
                    return 0;
                }
            }
        } else if (add_only) {
            fprintf(stderr, "kdown: invalid URL for --add\n");
            return 1;
        }
    }

    kdown_app_t app;
    memset(&app, 0, sizeof(app));
    kdown_state_init(&app.st);
    ytdlp_probe_init(&app.probe);
    picker_init(&app.picker);
    ipc_server_reset(&app.ipc);

    config_default(&app.cfg);
    if (config_user_path(app.cfg_path, sizeof(app.cfg_path))) {
        config_bootstrap(app.cfg_path, KDOWN_SYS_CONFIG_PATH);
        config_load_file(app.cfg_path, &app.cfg);
    }

    if (cli_dir && *cli_dir) {
        config_expand_tilde(cli_dir, app.cfg.download_dir, sizeof(app.cfg.download_dir));
    }

    snprintf(app.st.download_dir, sizeof(app.st.download_dir), "%s", app.cfg.download_dir);
    app.st.quality = app.cfg.default_quality;
    app.st.max_concurrent = app.cfg.max_concurrent;
    app.st.file_dialog = app.cfg.file_dialog;
    app.has_ffmpeg = ytdlp_has_binary("ffmpeg");

    /* Single-instance IPC server */
    if (!ipc_server_init(&app.ipc, NULL)) {
        /* Another instance owns the socket -> raise it and exit cleanly */
        if (sock_path[0] && ipc_send_line(sock_path, "RAISE\n", 6)) {
            kdown_state_free(&app.st);
            return 0;
        }
    }

    kdown_wl_cb_t cb = {
        .on_key = on_key,
        .on_pointer_move = on_pointer_move,
        .on_pointer_button = on_pointer_button,
        .on_pointer_leave = on_pointer_leave,
        .on_scroll = on_scroll,
        .on_resize = on_resize,
        .on_drop = on_drop,
        .on_close = on_close,
    };

    app.wl = wl_create(KDOWN_APP_ID, "kdown", KDOWN_DEFAULT_W, KDOWN_DEFAULT_H, &cb, &app);
    if (!app.wl) {
        fprintf(stderr, "kdown: failed to connect to Wayland display\n");
        ipc_server_close(&app.ipc);
        kdown_state_free(&app.st);
        return 1;
    }

    wl_get_size(app.wl, &app.pw, &app.ph, &app.ui_scale);
    app.dirty = true;
    install_signal_handlers();

    if (cli_url && *cli_url) {
        start_probe(&app, cli_url, NULL, NULL, 0);
    }

    /* Main single-threaded poll() loop (0.0% idle CPU) */
    while (!app.quit && !g_stop_requested) {
        if (g_sigchld_received) {
            g_sigchld_received = 0;
            ytdlp_reap_cancelled(false);
        }

        int64_t now = now_mono_ms();
        if (app.st.status_msg[0] && app.st.status_until_ms > 0 && now >= app.st.status_until_ms) {
            app.st.status_msg[0] = '\0';
            app.st.status_until_ms = 0;
            app.dirty = true;
        }

        if (app.dirty && wl_can_draw(app.wl)) {
            redraw(&app);
        }

        if (g_stop_requested) break;
        if (!wl_prepare_read(app.wl)) break;
        if (g_stop_requested || (app.dirty && wl_can_draw(app.wl))) {
            wl_finish_read(app.wl, false);
            continue;
        }

        /* Build dynamic pollfd array:
         * [0] Wayland fd
         * [1] IPC listen fd (optional)
         * [..] IPC client fds
         * [..] Picker pipe fd (optional)
         * [..] Probe pipe fd (optional)
         * [..] Running download pipe fds */
        enum { MAX_PFDS = 4 + IPC_MAX_CLIENTS + KDOWN_MAX_DOWNLOADS };
        struct pollfd pfds[MAX_PFDS];
        int pfd_kind[MAX_PFDS]; /* 0=wl, 1=ipc_listen, 2=ipc_client, 3=picker, 4=probe, 5=dl */
        int pfd_idx[MAX_PFDS];
        nfds_t nfds = 0;

        pfds[nfds].fd = wl_fd(app.wl);
        pfds[nfds].events = POLLIN | (wl_needs_flush(app.wl) ? POLLOUT : 0);
        pfds[nfds].revents = 0;
        pfd_kind[nfds] = 0;
        pfd_idx[nfds] = 0;
        nfds++;

        if (app.ipc.listen_fd >= 0) {
            pfds[nfds].fd = app.ipc.listen_fd;
            pfds[nfds].events = POLLIN;
            pfds[nfds].revents = 0;
            pfd_kind[nfds] = 1;
            pfd_idx[nfds] = 0;
            nfds++;
        }
        for (int i = 0; i < IPC_MAX_CLIENTS; i++) {
            if (app.ipc.clients[i].fd >= 0) {
                pfds[nfds].fd = app.ipc.clients[i].fd;
                pfds[nfds].events = POLLIN;
                pfds[nfds].revents = 0;
                pfd_kind[nfds] = 2;
                pfd_idx[nfds] = i;
                nfds++;
            }
        }
        if (app.picker.pipe_fd >= 0) {
            pfds[nfds].fd = app.picker.pipe_fd;
            pfds[nfds].events = POLLIN;
            pfds[nfds].revents = 0;
            pfd_kind[nfds] = 3;
            pfd_idx[nfds] = 0;
            nfds++;
        }
        if (app.probe.active && app.probe.pipe_fd >= 0) {
            pfds[nfds].fd = app.probe.pipe_fd;
            pfds[nfds].events = POLLIN;
            pfds[nfds].revents = 0;
            pfd_kind[nfds] = 4;
            pfd_idx[nfds] = 0;
            nfds++;
        }
        for (size_t i = 0; i < app.st.dl_count && nfds < MAX_PFDS; i++) {
            if (app.st.dls[i].status == DL_RUNNING && app.st.dls[i].pipe_fd >= 0) {
                pfds[nfds].fd = app.st.dls[i].pipe_fd;
                pfds[nfds].events = POLLIN;
                pfds[nfds].revents = 0;
                pfd_kind[nfds] = 5;
                pfd_idx[nfds] = (int)i;
                nfds++;
            }
        }

        int timeout = -1;
        now = now_mono_ms();
        int64_t rep_ms = wl_repeat_next_ms(app.wl);
        if (rep_ms >= 0) {
            timeout = min_timeout(timeout, rep_ms, now);
        }
        if (app.st.status_msg[0] && app.st.status_until_ms > 0) {
            timeout = min_timeout(timeout, app.st.status_until_ms, now);
        }

        int pr = poll(pfds, nfds, timeout);
        if (pr < 0) {
            wl_finish_read(app.wl, false);
            if (errno == EINTR) {
                if (g_sigchld_received) {
                    g_sigchld_received = 0;
                    ytdlp_reap_cancelled(false);
                }
                continue;
            }
            break;
        }

        if (pr > 0 && (pfds[0].revents & POLLOUT)) {
            wl_flush(app.wl);
        }
        if (!wl_finish_read(app.wl, pr > 0 && (pfds[0].revents & POLLIN))) {
            break;
        }
        if (pr > 0 && (pfds[0].revents & (POLLERR | POLLHUP))) {
            break;
        }

        /* Key repeat tick */
        now = now_mono_ms();
        wl_repeat_tick(app.wl, now);

        /* Dispatch ready non-Wayland fds */
        bool dl_status_changed = false;
        for (nfds_t i = 1; i < nfds && pr > 0; i++) {
            if (!(pfds[i].revents & (POLLIN | POLLHUP | POLLERR))) continue;
            switch (pfd_kind[i]) {
                case 1:
                    ipc_server_accept(&app.ipc);
                    break;
                case 2:
                    ipc_server_read_client(&app.ipc, pfd_idx[i], on_ipc_line, &app);
                    break;
                case 3: {
                    char chosen[KDOWN_MAX_PATH];
                    if (picker_poll(&app.picker, chosen, sizeof(chosen))) {
                        if (chosen[0]) {
                            snprintf(app.st.download_dir, sizeof(app.st.download_dir),
                                     "%s", chosen);
                            save_current_config(&app);
                            kdown_state_set_status(&app.st, "Download folder updated",
                                                   now_mono_ms(), 2500);
                        } else {
                            kdown_state_set_status(&app.st, NULL, 0, 0);
                        }
                        app.dirty = true;
                    }
                    break;
                }
                case 4: {
                    bool finished = false;
                    if (ytdlp_probe_poll(&app.probe, &app.st, &finished)) {
                        if (finished) {
                            if (app.st.probe_err[0]) {
                                kdown_state_set_status(&app.st, app.st.probe_err,
                                                       now_mono_ms(), 4000);
                            }
                            update_title(&app);
                        }
                        app.dirty = true;
                    }
                    break;
                }
                case 5: {
                    size_t idx = (size_t)pfd_idx[i];
                    if (idx < app.st.dl_count &&
                        app.st.dls[idx].status == DL_RUNNING &&
                        app.st.dls[idx].pipe_fd == pfds[i].fd) {
                        kdown_dl_status_t prev = app.st.dls[idx].status;
                        if (ytdlp_dl_poll(&app.st.dls[idx])) {
                            app.dirty = true;
                            if (app.st.dls[idx].status != prev) {
                                dl_status_changed = true;
                            }
                        }
                    }
                    break;
                }
            }
        }

        if (dl_status_changed) {
            if (ytdlp_pump_queue(&app.st, app.has_ffmpeg) > 0) {
                app.dirty = true;
            }
            update_title(&app);
        }
    }

    picker_cancel(&app.picker);
    ytdlp_probe_cancel(&app.probe);
    kdown_state_free(&app.st);
    ytdlp_reap_cancelled(true);
    ipc_server_close(&app.ipc);
    wl_destroy(app.wl);
    return 0;
}
