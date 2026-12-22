#include "ui.h"
#include "ytdlp.h"

#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TOP_BAR_H         32
#define BOT_BAR_H         24
#define PAD_X             14
#define DL_ROW_H          58
#define PICKER_HDR_H      36
#define PICKER_FILE_HDR_H 40
#define PICKER_ACT_H      40
#define CAND_ROW_H        KDOWN_CAND_ROW_H
#define FILE_ROW_H        36
#define SETTINGS_TOP_H    34
#define SET_ROW_H         29

#define COL_PROG_CANCEL   0x525252u

typedef struct {
    char label[24];
    uint32_t fg;
    uint32_t bg;
    uint32_t bdr;
} privacy_badge_t;

typedef struct {
    kdown_picker_info_t pinfo;
    kdown_effective_opts_t peff;
    kdown_quality_t active_q;
} picker_opts_t;

static const char *shorten_home_path(const char *path, char *out, size_t cap) {
    if (!out || cap == 0) return "";
    if (!path || !path[0]) {
        out[0] = '\0';
        return out;
    }
    const char *home = getenv("HOME");
    if (home && home[0]) {
        size_t hlen = strlen(home);
        while (hlen > 1 && home[hlen - 1] == '/') hlen--;
        if (hlen > 0 && strncmp(path, home, hlen) == 0 &&
            (path[hlen] == '\0' || path[hlen] == '/')) {
            snprintf(out, cap, "~%s", path + hlen);
            return out;
        }
    }
    snprintf(out, cap, "%s", path);
    return out;
}

static privacy_badge_t compute_privacy_badge(const kbit_theme_t *t, const kdown_state_t *st) {
    kdown_privacy_mode_t mode = st ? st->settings.privacy.mode : PRIV_TOR;
    bool ok = st ? st->privacy_proxy_ok : false;
    bool strict = st ? st->settings.privacy.strict_privacy : true;
    privacy_badge_t b;
    memset(&b, 0, sizeof(b));

    if (mode == PRIV_TOR) {
        if (ok) {
            snprintf(b.label, sizeof(b.label), "[TOR]");
            b.fg = t->green; b.bg = t->green_bg; b.bdr = t->green_bdr;
            return b;
        }
        if (st && st->tor_starting) {
            int pct = st->tor_bootstrap_pct;
            if (pct < 0) pct = 0;
            if (pct > 99) pct = 99;
            snprintf(b.label, sizeof(b.label), "[TOR %d%%]", pct);
            b.fg = t->amber; b.bg = t->amber_bg; b.bdr = t->amber_bdr;
            return b;
        }
        snprintf(b.label, sizeof(b.label), "[TOR:OFF]");
        if (strict) {
            b.fg = t->red; b.bg = t->red_bg; b.bdr = t->red_bdr;
        } else {
            b.fg = t->amber; b.bg = t->amber_bg; b.bdr = t->amber_bdr;
        }
        return b;
    }
    if (mode == PRIV_PROXY) {
        bool has_url = st && st->settings.privacy.proxy_url[0] != '\0';
        if (ok && has_url) {
            snprintf(b.label, sizeof(b.label), "[PROXY]");
            b.fg = t->amber; b.bg = t->amber_bg; b.bdr = t->amber_bdr;
            return b;
        }
        snprintf(b.label, sizeof(b.label), "[PROXY:OFF]");
        if (strict) {
            b.fg = t->red; b.bg = t->red_bg; b.bdr = t->red_bdr;
        } else {
            b.fg = t->amber; b.bg = t->amber_bg; b.bdr = t->amber_bdr;
        }
        return b;
    }
    snprintf(b.label, sizeof(b.label), "[DOH]");
    b.fg = t->amber; b.bg = t->amber_bg; b.bdr = t->amber_bdr;
    return b;
}

static void record_hit(kdown_hit_t *out, kdown_hit_kind_t kind, int index) {
    if (out && out->kind == HIT_NONE) {
        out->kind = kind;
        out->index = index;
    }
}

static void compute_picker_opts(const kdown_state_t *st, picker_opts_t *po) {
    memset(po, 0, sizeof(*po));
    bool has_ff = (!st || !st->has_ffmpeg_checked) ? true : st->has_ffmpeg;
    kdown_quality_t req_q = st ? st->quality : QUAL_BEST;
    kdown_video_fmt_t req_vfmt = st ? st->dl_opts.video_fmt : VID_FMT_AUTO;
    kdown_dl_opts_t def_opts;
    kdown_dl_opts_default(&def_opts);
    const kdown_dl_opts_t *opts_ptr = st ? &st->dl_opts : &def_opts;

    ytdlp_compute_picker_info(st, req_q, req_vfmt, has_ff, &po->pinfo);
    po->active_q = ytdlp_clamp_quality(req_q, po->pinfo.max_height, po->pinfo.audio_only);
    if (po->active_q != req_q) {
        ytdlp_compute_picker_info(st, po->active_q, req_vfmt, has_ff, &po->pinfo);
    }
    ytdlp_resolve_effective_opts(po->active_q, opts_ptr, &po->pinfo, has_ff, &po->peff);
}

static size_t safe_ext_rule_count(const kdown_state_t *st) {
    if (!st) return 0;
    size_t n = st->settings.ext_rule_count;
    return n > KDOWN_MAX_EXT_RULES ? KDOWN_MAX_EXT_RULES : n;
}

static int settings_vidx_for_row(size_t row, bool skip_hdr) {
    int sec = (row >= (size_t)SET_ROW_EXT_BASE) ? 2 :
              (row >= (size_t)SET_ROW_CAT_BASE ? 1 : 0);
    return (int)row + sec + (skip_hdr ? 1 : 0);
}

static bool settings_vidx_decode(int vidx, size_t ext_cnt, bool *is_hdr,
                                 const char **hdr_title, size_t *out_row) {
    int h1 = 1 + SET_ROW_CAT_BASE;
    int h2 = 2 + SET_ROW_EXT_BASE;
    if (vidx == 0) {
        *is_hdr = true; *hdr_title = "PRIVACY"; return true;
    }
    if (vidx == h1) {
        *is_hdr = true; *hdr_title = "DEFAULT FOLDERS (CATEGORIES)"; return true;
    }
    if (vidx == h2) {
        *is_hdr = true; *hdr_title = "CUSTOM EXTENSION RULES"; return true;
    }
    int r = (vidx < h1) ? vidx - 1 :
            (vidx < h2 ? vidx - 2 : vidx - 3);
    if (r < 0 || (size_t)r > (size_t)SET_ROW_EXT_BASE + ext_cnt) return false;
    *is_hdr = false;
    *out_row = (size_t)r;
    return true;
}

static bool reg_hit(kbit_ui_t *ui, const char *id, const char *label,
                    kbit_rect_t r, kbit_rect_t clip_bounds,
                    kdown_hit_t *out_hit, kdown_hit_kind_t kind, int index) {
    kbit_rect_t vp = { 0, 0, ui->canvas.w, ui->canvas.h };
    kbit_rect_t vis = kbit_rect_intersect(kbit_rect_intersect(r, clip_bounds), vp);
    if (vis.w <= 0 || vis.h <= 0) return false;

    bool clicked = false, hovered = false;
    (void)kbit_register_custom(ui, id, label ? label : "", vis, true, &clicked, &hovered);
    if (clicked) record_hit(out_hit, kind, index);
    return hovered;
}

static void draw_sel_label_in(kbit_ui_t *ui, const char *id,
                              kbit_rect_t box, kbit_rect_t clip_bounds,
                              const char *text, uint32_t color) {
    if (!ui || !text || !text[0] || box.w <= 0 || box.h <= 0 || ui->stack_depth <= 0) return;
    int sc = ui->canvas.scale;
    int lh = KBIT_FONT_H * sc;
    int ly = box.y + (box.h - lh) / 2;
    kbit_rect_t target = { box.x, ly, box.w, lh };
    kbit_rect_t vp = { 0, 0, ui->canvas.w, ui->canvas.h };
    kbit_rect_t vis = kbit_rect_intersect(kbit_rect_intersect(target, clip_bounds), vp);
    if (vis.w <= 0 || vis.h <= 0) return;
    if (vis.h < lh) {
        kbit_rect_t prev = kbit_canvas_clip(&ui->canvas, clip_bounds);
        kbit_draw_text_clipped(&ui->canvas, target.x, target.y, target.w, text, color);
        kbit_canvas_unclip(&ui->canvas, prev);
        return;
    }
    kbit_layout_t *lay = &ui->stack[ui->stack_depth - 1];
    kbit_layout_t saved = *lay;
    kbit_rect_t prev = kbit_canvas_clip(&ui->canvas, vis);
    lay->bounds = vis;
    lay->clip = ui->canvas.clip;
    lay->cur_x = vis.x;
    lay->cur_y = vis.y;
    lay->dir = 0;
    lay->pad = 0;
    lay->gap = 0;
    (void)kbit_label_selectable(ui, id, text, color);
    *lay = saved;
    kbit_canvas_unclip(&ui->canvas, prev);
}

static void run_text_input(kbit_ui_t *ui, const char *id, char *buf, size_t cap,
                           int width_log, const char *prefix, const char *suffix,
                           bool select_all, bool read_only, kdown_hit_t *out_hit,
                           kdown_hit_kind_t submit_kind) {
    const char *prev_focus = kbit_ui_focused_id(ui);
    bool was_focused = (prev_focus && strcmp(prev_focus, id) == 0);
    bool submitted = false;
    kbit_text_input_opts_t opts;
    memset(&opts, 0, sizeof(opts));
    opts.prefix = prefix;
    opts.locked_suffix = (suffix && suffix[0]) ? suffix : NULL;
    opts.select_all_on_focus = select_all;
    opts.read_only = read_only;
    opts.auto_focus = !read_only;
    opts.out_submitted = &submitted;

    (void)kbit_text_input_ex(ui, id, buf, cap, width_log, &opts);
    if (read_only) return;
    if (submitted) {
        record_hit(out_hit, submit_kind, 0);
    } else if (was_focused && strcmp(kbit_ui_focused_id(ui), id) != 0) {
        record_hit(out_hit, HIT_EDIT_CANCEL, 0);
    } else if (ui->mouse_pressed) {
        const kbit_node_t *n = kbit_ui_find_node(ui, id);
        if (n && kbit_rect_contains(n->rect, ui->mouse_x, ui->mouse_y)) {
            record_hit(out_hit, HIT_EDIT_ACTIVE, 0);
        }
    }
}

static void run_text_input_in(kbit_ui_t *ui, const char *id, kbit_rect_t box,
                              char *buf, size_t cap, const char *prefix,
                              kdown_hit_t *out_hit) {
    if (!ui || !id || !buf || cap < 2 || ui->stack_depth <= 0) return;
    int sc = ui->canvas.scale;
    int ih = KBIT_FONT_H * sc + 8 * sc;
    kbit_rect_t vp = { 0, 0, ui->canvas.w, ui->canvas.h };
    kbit_rect_t vis = kbit_rect_intersect(box, vp);
    if (vis.w <= 8 * sc || vis.h < ih) return;
    if (vis.h > ih) {
        vis.y += (vis.h - ih) / 2;
        vis.h = ih;
    }
    kbit_layout_t *lay = &ui->stack[ui->stack_depth - 1];
    kbit_layout_t saved = *lay;
    kbit_rect_t prev = kbit_canvas_clip(&ui->canvas, vis);
    lay->bounds = vis;
    lay->clip = ui->canvas.clip;
    lay->cur_x = vis.x;
    lay->cur_y = vis.y;
    lay->dir = 0;
    lay->pad = 0;
    lay->gap = 0;
    run_text_input(ui, id, buf, cap, 0, prefix, NULL, false, false, out_hit, HIT_EDIT_SUBMIT);
    *lay = saved;
    kbit_canvas_unclip(&ui->canvas, prev);
}

static void draw_bar_strip(kbit_ui_t *ui, bool bottom_line, bool top_line) {
    if (ui->stack_depth <= 0) return;
    kbit_rect_t b = ui->stack[ui->stack_depth - 1].bounds;
    int sc = ui->canvas.scale;
    kbit_draw_rect(&ui->canvas, b, ui->theme.sub_bg);
    if (top_line) kbit_draw_hline(&ui->canvas, b.x, b.y, b.w, ui->theme.hairline, sc);
    if (bottom_line) kbit_draw_hline(&ui->canvas, b.x, b.y + b.h - sc, b.w, ui->theme.hairline, sc);
}

static void draw_row_label(kbit_ui_t *ui, const char *text, int w_log, int h_log, uint32_t col) {
    int sc = ui->canvas.scale;
    kbit_rect_t r = kbit_alloc_rect(ui, w_log * sc, h_log * sc);
    if (r.w <= 0 || r.h <= 0 || !text) return;
    kbit_draw_text_clipped(&ui->canvas, r.x, r.y + (r.h - KBIT_FONT_H * sc) / 2, r.w, text, col);
}

static void draw_center_text(kbit_ui_t *ui, const char *text, int h_log, uint32_t col) {
    int sc = ui->canvas.scale;
    kbit_rect_t r = kbit_alloc_rect(ui, 0, h_log * sc);
    if (r.w <= 0 || r.h <= 0 || !text) return;
    int tw = kbit_font_text_width(text, sc);
    int x = r.x + (r.w > tw ? (r.w - tw) / 2 : 0);
    kbit_draw_text_clipped(&ui->canvas, x, r.y + (r.h - KBIT_FONT_H * sc) / 2, r.w, text, col);
}

static void draw_center_sel_label(kbit_ui_t *ui, const char *id, const char *text,
                                  int h_log, uint32_t col) {
    int sc = ui->canvas.scale;
    kbit_rect_t r = kbit_alloc_rect(ui, 0, h_log * sc);
    if (r.w <= 0 || r.h <= 0 || !text || !text[0]) return;
    int tw = kbit_font_text_width(text, sc);
    if (tw > r.w) tw = r.w;
    kbit_rect_t box = { r.x + (r.w - tw) / 2, r.y, tw, r.h };
    draw_sel_label_in(ui, id, box, r, text, col);
}

static bool tip_button(kbit_ui_t *ui, const char *id, const char *label,
                       bool active, bool disabled, const char *tooltip) {
    kbit_btn_style_t bs = disabled ? KBIT_BTN_DISABLED
                        : (active ? KBIT_BTN_ACTIVE : KBIT_BTN_NORMAL);
    bool clicked = kbit_button(ui, id, label, bs);
    if (tooltip && tooltip[0]) {
        const kbit_node_t *n = kbit_ui_find_node(ui, id);
        if (n) kbit_tooltip(ui, n->rect, tooltip);
    }
    return disabled ? false : clicked;
}

static int draw_micro_badge(kbit_canvas_t *c, int x, int y, int max_x,
                            const char *text, uint32_t fg, uint32_t bg, uint32_t bdr) {
    if (!text || !text[0] || x >= max_x) return x;
    int sc = c->scale;
    int pad = 4 * sc;
    int bw = kbit_font_text_width(text, sc) + 2 * pad;
    int bh = KBIT_FONT_H * sc + 2 * sc;
    if (x + bw > max_x) return x;
    kbit_rect_t r = { x, y, bw, bh };
    kbit_draw_rect(c, r, bg);
    kbit_draw_rect_outline(c, r, bdr, sc);
    kbit_draw_text(c, x + pad, y + sc, text, fg);
    return x + bw + 4 * sc;
}

static int clamped_body_h(int h, int scale) {
    int sc = kbit_font_clamp_scale(scale);
    int top_h = TOP_BAR_H * sc;
    int bot_h = BOT_BAR_H * sc;
    int avail_h = h > 0 ? h : 0;
    if (top_h + bot_h > avail_h) {
        top_h = avail_h / 2;
        bot_h = avail_h - top_h;
    }
    int body_h = avail_h - top_h - bot_h;
    return body_h > 0 ? body_h : 0;
}

int ui_visible_rows(int h, int scale, kdown_mode_t mode) {
    int sc = kbit_font_clamp_scale(scale);
    int body_h = clamped_body_h(h, scale);
    if (body_h <= 0) return 0;

    if (mode == MODE_DOWNLOADS) {
        return body_h / (DL_ROW_H * sc);
    }
    if (mode == MODE_PICKER) {
        int list_h = body_h - (PICKER_HDR_H + PICKER_ACT_H) * sc;
        return list_h > 0 ? list_h / (CAND_ROW_H * sc) : 0;
    }
    if (mode == MODE_SETTINGS) {
        int list_h = body_h - SETTINGS_TOP_H * sc;
        if (list_h <= 0) return 0;
        int rows = list_h / (SET_ROW_H * sc);
        return rows > 3 ? rows - 3 : (rows > 0 ? 1 : 0);
    }
    return 0;
}

static void render_top_bar(kbit_ui_t *ui, const kdown_state_t *st, kdown_hit_t *hit) {
    const kbit_theme_t *t = &ui->theme;
    int sc = ui->canvas.scale;
    if (ui->canvas.h < TOP_BAR_H * sc) return;

    kbit_topbar_begin(ui, "topbar", TOP_BAR_H);
    kbit_layout_t *tl = &ui->stack[ui->stack_depth - 1];
    if (tl->bounds.w >= 64 * sc) {
        kbit_label(ui, "brand", "kdown", t->text_pri);
    }

    privacy_badge_t pb = compute_privacy_badge(t, st);
    int badge_w = kbit_measure_badge_w(ui, pb.label);
    if (tl->cur_x + badge_w <= tl->bounds.x + tl->bounds.w - tl->pad) {
        if (kbit_badge(ui, "privacy_badge", pb.label, pb.fg, pb.bg, pb.bdr, true)) {
            record_hit(hit, HIT_PRIVACY_BADGE, 0);
        }
    }

    int set_w = kbit_measure_button_w(ui, "Rules/Settings");
    int rem = (tl->bounds.x + tl->bounds.w - tl->pad) - tl->cur_x;
    if (rem >= set_w) {
        kbit_spacer_flex(ui, set_w);
        kbit_btn_style_t bs = (st->mode == MODE_SETTINGS) ? KBIT_BTN_ACTIVE : KBIT_BTN_NORMAL;
        if (kbit_button(ui, "btn_settings", "Rules/Settings", bs)) {
            record_hit(hit, HIT_SETTINGS_BTN, 0);
        }
    }
    kbit_topbar_end(ui);
}

static void render_bot_bar(kbit_ui_t *ui, const kdown_state_t *st, const picker_opts_t *po) {
    const kbit_theme_t *t = &ui->theme;
    int sc = ui->canvas.scale;
    if (ui->canvas.h < (TOP_BAR_H + BOT_BAR_H) * sc) return;

    kbit_statusbar_begin(ui, "statusbar", BOT_BAR_H);
    kbit_layout_t *sl = &ui->stack[ui->stack_depth - 1];
    int max_w = sl->bounds.w - 2 * sl->pad;
    int ty = sl->bounds.y + (sl->bounds.h - KBIT_FONT_H * sc) / 2;

    if (st->status_msg[0]) {
        kbit_draw_text_clipped(&ui->canvas, sl->bounds.x + sl->pad, ty, max_w,
                               st->status_msg, t->text_pri);
        kbit_statusbar_end(ui);
        return;
    }

    char hint_buf[128];
    const char *hint = "";
    if (st->edit_target == EDIT_PICKER_NAME) {
        hint = "Type to rename   Ctrl+Z/Y undo   Ctrl+A/C/V   Enter save   Esc cancel";
    } else if (st->edit_target == EDIT_PICKER_FILTER) {
        hint = "Type to filter videos   Enter done   Esc clear & close";
    } else if (st->edit_target != EDIT_NONE) {
        hint = "Enter save   Esc cancel   Ctrl+A/C/X/V   Ctrl+U clear";
    } else if (st->mode == MODE_DOWNLOADS) {
        hint = "Ctrl+V paste   s settings   x cancel/remove   j/k select   q quit";
    } else if (st->mode == MODE_PROBING) {
        hint = "Esc cancel";
    } else if (st->mode == MODE_PICKER) {
        if (st->picker_kind == DL_KIND_FILE) {
            hint = "Enter download   n rename file   d override folder   Esc cancel";
        } else {
            int avail_q = 0;
            for (int i = 0; i < QUAL_COUNT; i++) {
                if (i == QUAL_AUDIO) continue;
                if (ytdlp_quality_available((kdown_quality_t)i, po->pinfo.max_height, po->pinfo.audio_only)) {
                    avail_q++;
                }
            }
            if (avail_q < 1) avail_q = 1;
            if (st->cand_count > 1) {
                if (po->active_q == QUAL_AUDIO || po->pinfo.audio_only) {
                    snprintf(hint_buf, sizeof(hint_buf),
                             "/ filter  Space check  a all  v mode  f fmt  n name  d dir  Enter dl");
                } else {
                    snprintf(hint_buf, sizeof(hint_buf),
                             "/ filter  Space check  a all  1-%d qual  f fmt  n name  d dir  Enter dl",
                             avail_q);
                }
            } else if (po->active_q == QUAL_AUDIO || po->pinfo.audio_only) {
                snprintf(hint_buf, sizeof(hint_buf),
                         "v mode  f fmt  m meta  t thumb  n rename  d dir  Enter dl");
            } else if (po->pinfo.can_subs && po->pinfo.sub_lang_count > 1) {
                snprintf(hint_buf, sizeof(hint_buf),
                         "1-%d qual  f fmt  c subs  g lang  m meta  t thumb  n name  d dir  Enter dl",
                         avail_q);
            } else {
                snprintf(hint_buf, sizeof(hint_buf),
                         "1-%d qual  f fmt  m meta  t thumb  n rename  d dir  Enter dl",
                         avail_q);
            }
            hint = hint_buf;
        }
    } else if (st->mode == MODE_SETTINGS) {
        hint = "Enter change/toggle   e edit inline   a add rule   x delete rule   j/k move   Esc back";
    }
    if (max_w > 0) {
        kbit_draw_text_clipped(&ui->canvas, sl->bounds.x + sl->pad, ty, max_w, hint, t->text_dim);
    }
    kbit_statusbar_end(ui);
}

static void render_downloads(kbit_ui_t *ui, kdown_state_t *st,
                             int *dl_scroll_px, kdown_hit_t *hit) {
    kbit_canvas_t *c = &ui->canvas;
    const kbit_theme_t *t = &ui->theme;
    int sc = c->scale;

    kbit_body_begin(ui, "body", BOT_BAR_H, 0, 0);
    kbit_layout_t *bl = &ui->stack[ui->stack_depth - 1];
    if (bl->bounds.h <= 0 || bl->bounds.w <= 0) {
        kbit_body_end(ui);
        return;
    }

    if (st->dl_count == 0) {
        int top_pad = (bl->bounds.h / sc - 72) / 2;
        if (top_pad > 0) kbit_spacer(ui, top_pad);
        draw_center_text(ui, "kdown", 24, t->text_pri);
        draw_center_text(ui, "Super+Alt+D in Firefox (video) \xC2\xB7 right-click link (file)",
                         24, t->text_sec);
        draw_center_text(ui, "Ctrl+V (paste) \xC2\xB7 s (rules, folders & privacy)",
                         24, t->text_dim);
        *dl_scroll_px = 0;
        st->dl_scroll = 0;
        kbit_body_end(ui);
        return;
    }

    kbit_scroll_state_t lst;
    memset(&lst, 0, sizeof(lst));
    lst.scroll_px = *dl_scroll_px;
    lst.selected_idx = (int)st->dl_sel;
    kbit_scroll_list_begin(ui, "dl_list", &lst, (int)st->dl_count, DL_ROW_H, 0);

    kbit_layout_t *cur_lay = &ui->stack[ui->stack_depth - 1];
    int saved_parent = cur_lay->node_idx;
    cur_lay->node_idx = lst.list_node_idx;

    int pad_x = PAD_X * sc;
    int rh = DL_ROW_H * sc;
    int vis = rh > 0 ? (lst.list_rect.h / rh) : 0;
    if (vis < 1) vis = 1;
    int sb_reserve = (st->dl_count > (size_t)vis ||
                      (int64_t)st->dl_count * rh > lst.list_rect.h) ? 8 * sc : 0;
    int content_r = lst.list_rect.x + lst.list_rect.w - pad_x - sb_reserve;

    for (int idx = lst.visible_first; idx < lst.visible_last; idx++) {
        size_t i = (size_t)idx;
        int ry = lst.list_rect.y + idx * rh - lst.scroll_px;
        if (ry + rh <= lst.list_rect.y || ry >= lst.list_rect.y + lst.list_rect.h) continue;

        const kdown_dl_t *dl = &st->dls[i];
        bool selected = (i == st->dl_sel);
        kbit_rect_t rr = { lst.list_rect.x, ry, lst.list_rect.w - sb_reserve, rh };
        int y2 = ry + 39 * sc;
        kbit_rect_t row_hit_r = { rr.x, rr.y, rr.w, (y2 - ry) > 0 ? (y2 - ry - sc) : rh };

        char id[32];
        snprintf(id, sizeof(id), "dl_row_%zu", i);
        const char *title = dl->title[0] ? dl->title :
                            (dl->filename[0] ? dl->filename :
                            (dl->url[0] ? dl->url : "Untitled"));

        bool hov = reg_hit(ui, id, title, row_hit_r, lst.list_rect, hit, HIT_DL_ROW, (int)i);
        if (selected) {
            kbit_draw_rect(c, rr, t->row_sel);
            kbit_draw_vline(c, rr.x, ry, rh, t->accent, 2 * sc);
        } else {
            if (hov) kbit_draw_rect(c, rr, t->row_hover);
            kbit_draw_hline(c, rr.x + pad_x, ry + rh - sc, content_r - (rr.x + pad_x), t->row_sep, sc);
        }

        char status_buf[160];
        uint32_t status_col = t->text_sec;
        uint32_t fill_col = t->prog_run;
        float pct = isfinite(dl->percent) ? dl->percent : 0.0f;
        if (pct < 0.0f) pct = 0.0f;
        if (pct > 100.0f) pct = 100.0f;

        if (dl->status == DL_DONE) {
            pct = 100.0f;
            snprintf(status_buf, sizeof(status_buf), "Done");
            status_col = t->prog_done;
            fill_col = t->prog_done;
        } else if (dl->status == DL_ERROR) {
            snprintf(status_buf, sizeof(status_buf), "Error");
            status_col = t->prog_err;
            fill_col = t->prog_err;
        } else if (dl->status == DL_CANCELLED) {
            snprintf(status_buf, sizeof(status_buf), "Cancelled (cleaned)");
            status_col = t->text_dim;
            fill_col = COL_PROG_CANCEL;
        } else if (dl->status == DL_QUEUED) {
            if (st->settings.privacy.mode == PRIV_TOR && st->tor_starting) {
                snprintf(status_buf, sizeof(status_buf), "Starting Tor (%d%%)",
                         st->tor_bootstrap_pct);
                status_col = t->amber;
            } else {
                snprintf(status_buf, sizeof(status_buf), "Queued");
                status_col = t->text_sec;
            }
            fill_col = t->prog_queue;
        } else {
            if (dl->speed_str[0] && dl->eta_str[0]) {
                snprintf(status_buf, sizeof(status_buf), "%.1f%%  %s  ETA %s",
                         (double)pct, dl->speed_str, dl->eta_str);
            } else if (dl->speed_str[0]) {
                snprintf(status_buf, sizeof(status_buf), "%.1f%%  %s",
                         (double)pct, dl->speed_str);
            } else {
                snprintf(status_buf, sizeof(status_buf), "%.1f%%", (double)pct);
            }
            status_col = t->text_pri;
            fill_col = t->prog_run;
        }

        int y1 = ry + 8 * sc;
        int lx = rr.x + pad_x;
        int status_w = kbit_font_text_width(status_buf, sc);
        int status_x = content_r - status_w;
        if (status_x < lx) status_x = lx;
        kbit_draw_text_clipped(c, status_x, y1, content_r - status_x, status_buf, status_col);

        char badge[40];
        if (dl->kind == DL_KIND_FILE) {
            snprintf(badge, sizeof(badge), "[FILE]");
        } else {
            const char *qlbl = kdown_quality_label(dl->quality);
            const char *fext = (dl->quality == QUAL_AUDIO)
                ? kdown_audio_fmt_label(dl->opts.audio_fmt)
                : kdown_video_fmt_label(dl->opts.video_fmt);
            bool has_fmt = (dl->quality == QUAL_AUDIO)
                ? (dl->opts.audio_fmt != AUD_FMT_ORIG)
                : (dl->opts.video_fmt != VID_FMT_AUTO);
            if (has_fmt) {
                snprintf(badge, sizeof(badge), "[%s\xC2\xB7%s]", qlbl, fext);
            } else {
                snprintf(badge, sizeof(badge), "[%s]", qlbl);
            }
        }
        int badge_w = kbit_font_text_width(badge, sc);
        int left_limit = status_x - 12 * sc;
        int title_max_w = left_limit - lx - badge_w - 8 * sc;
        if (title_max_w > 0) {
            int tx_end = kbit_draw_text_clipped(c, lx, y1, title_max_w, title, t->text_pri);
            kbit_draw_text(c, tx_end + 8 * sc, y1, badge, t->text_sec);
        } else if (left_limit > lx) {
            kbit_draw_text_clipped(c, lx, y1, left_limit - lx, title, t->text_pri);
        }

        int bar_y = ry + 29 * sc;
        int bar_h = 6 * sc;
        int bar_w = content_r - lx;
        if (bar_w > 0 && bar_y + bar_h <= ry + rh) {
            kbit_draw_progress(c, (kbit_rect_t){ lx, bar_y, bar_w, bar_h },
                               pct / 100.0f, t->track_bg, fill_col);
        }

        if (y2 + KBIT_FONT_H * sc <= ry + rh + 2 * sc) {
            int size_w = dl->size_str[0] ? kbit_font_text_width(dl->size_str, sc) : 0;
            int meta_max = content_r - lx;
            if (size_w > 0 && size_w + 12 * sc < meta_max) {
                kbit_draw_text(c, content_r - size_w, y2, dl->size_str, t->text_dim);
                meta_max -= (size_w + 12 * sc);
            }
            if (meta_max > 0) {
                char mid[32];
                snprintf(mid, sizeof(mid), "dl_meta_%zu", i);
                kbit_rect_t mbox = { lx, y2, meta_max, KBIT_FONT_H * sc };
                if (dl->status == DL_ERROR && dl->err_msg[0]) {
                    char err_line[KDOWN_MAX_TITLE + 16];
                    if (strncmp(dl->err_msg, "Error:", 6) == 0) {
                        snprintf(err_line, sizeof(err_line), "%s", dl->err_msg);
                    } else {
                        snprintf(err_line, sizeof(err_line), "Error: %s", dl->err_msg);
                    }
                    draw_sel_label_in(ui, mid, mbox, lst.list_rect, err_line, t->prog_err);
                } else if (dl->dest_dir[0]) {
                    char short_dest[KDOWN_MAX_PATH];
                    char meta_line[KDOWN_MAX_PATH + KDOWN_MAX_RULE_LABEL + 16];
                    shorten_home_path(dl->dest_dir, short_dest, sizeof(short_dest));
                    if (dl->rule_label[0]) {
                        snprintf(meta_line, sizeof(meta_line), "-> %s  [%s]", short_dest, dl->rule_label);
                    } else {
                        snprintf(meta_line, sizeof(meta_line), "-> %s", short_dest);
                    }
                    draw_sel_label_in(ui, mid, mbox, lst.list_rect, meta_line, t->text_dim);
                } else if (dl->filename[0]) {
                    draw_sel_label_in(ui, mid, mbox, lst.list_rect, dl->filename, t->text_dim);
                }
            }
        }
    }

    cur_lay->node_idx = saved_parent;
    kbit_scroll_list_end(ui, &lst);
    kbit_body_end(ui);

    *dl_scroll_px = lst.scroll_px;
    st->dl_scroll = (rh > 0) ? (size_t)(lst.scroll_px / rh) : 0;
}

static void render_probing(kbit_ui_t *ui, const kdown_state_t *st, kdown_hit_t *hit) {
    const kbit_theme_t *t = &ui->theme;
    int sc = ui->canvas.scale;

    kbit_body_begin(ui, "body", BOT_BAR_H, PAD_X, 6);
    kbit_layout_t *bl = &ui->stack[ui->stack_depth - 1];
    int top_pad = (bl->bounds.h / sc - 130) / 2;
    if (top_pad > 0) kbit_spacer(ui, top_pad);

    if (st->tor_starting && !st->probe_err[0]) {
        char hdr[64];
        snprintf(hdr, sizeof(hdr), "Starting Tor (%d%%)...", st->tor_bootstrap_pct);
        draw_center_text(ui, hdr, 24, t->amber);
    } else {
        draw_center_text(ui, "Fetching videos...", 24, t->text_pri);
    }
    if (st->probe_url[0]) {
        draw_center_sel_label(ui, "probe_url", st->probe_url, 22, t->text_sec);
    }
    if (st->probe_err[0]) {
        draw_center_sel_label(ui, "probe_err", st->probe_err, 22, t->prog_err);
    } else {
        draw_center_text(ui, "Esc to cancel", 22, t->text_dim);
    }

    kbit_spacer(ui, 6);
    int bw = kbit_measure_button_w(ui, "Cancel");
    if (bl->bounds.w - 2 * bl->pad >= bw && bl->cur_y + 26 * sc <= bl->bounds.y + bl->bounds.h) {
        kbit_row_begin(ui, "probe_btn_row", 26, 0);
        kbit_layout_t *rl = &ui->stack[ui->stack_depth - 1];
        int pad = (rl->bounds.w - bw) / 2;
        if (pad > 0) (void)kbit_alloc_rect(ui, pad, 24 * sc);
        if (kbit_button(ui, "btn_cancel", "Cancel", KBIT_BTN_NORMAL)) {
            record_hit(hit, HIT_CANCEL_BTN, 0);
        }
        kbit_row_end(ui);
    }
    kbit_body_end(ui);
}

static const char *picker_resolved_dir(const kdown_state_t *st) {
    if (st->picker_dest_override[0]) return st->picker_dest_override;
    if (st->cand_count > 0) {
        size_t idx = (st->cand_sel < st->cand_count) ? st->cand_sel : 0;
        if (st->cands[idx].dest_dir[0]) return st->cands[idx].dest_dir;
        if (st->cands[0].dest_dir[0]) return st->cands[0].dest_dir;
    }
    if (st->picker_kind == DL_KIND_MEDIA && st->settings.cat_dirs[CAT_VIDEO][0]) {
        return st->settings.cat_dirs[CAT_VIDEO];
    }
    return st->download_dir[0] ? st->download_dir : "~";
}

static void render_picker_footer(kbit_ui_t *ui, const char *left_info,
                                 const char *dl_lbl, bool dl_enabled, kdown_hit_t *hit) {
    const kbit_theme_t *t = &ui->theme;
    int sc = ui->canvas.scale;

    kbit_row_begin(ui, "picker_act_row", PICKER_ACT_H, 8);
    draw_bar_strip(ui, false, true);
    kbit_layout_t *rl = &ui->stack[ui->stack_depth - 1];
    rl->cur_x += PAD_X * sc;
    int can_w = kbit_measure_button_w(ui, "Cancel");
    int dl_w = kbit_measure_button_w(ui, dl_lbl);
    int btns_w = can_w + dl_w + 8 * sc + PAD_X * sc;
    int info_w = (rl->bounds.x + rl->bounds.w) - rl->cur_x - btns_w - rl->gap;
    if (info_w > 0 && left_info && left_info[0]) {
        kbit_rect_t ir = kbit_alloc_rect(ui, info_w, PICKER_ACT_H * sc);
        kbit_draw_text_clipped(&ui->canvas, ir.x, ir.y + (ir.h - KBIT_FONT_H * sc) / 2,
                               ir.w, left_info, t->text_sec);
    }
    if ((rl->bounds.x + rl->bounds.w) - rl->cur_x >= btns_w) {
        kbit_spacer_flex(ui, btns_w);
        if (kbit_button(ui, "btn_cancel", "Cancel", KBIT_BTN_NORMAL)) {
            record_hit(hit, HIT_CANCEL_BTN, 0);
        }
        if (kbit_button(ui, "btn_download", dl_lbl,
                        dl_enabled ? KBIT_BTN_PRIMARY : KBIT_BTN_DISABLED)) {
            record_hit(hit, HIT_DOWNLOAD_BTN, 0);
        }
    }
    kbit_row_end(ui);
}

static void file_sel_row(kbit_ui_t *ui, const char *row_id, const char *val_id,
                         const char *label, const char *value, uint32_t col,
                         bool divider) {
    kbit_row_begin(ui, row_id, FILE_ROW_H, 8);
    draw_row_label(ui, label, 84, FILE_ROW_H, ui->theme.text_dim);
    kbit_layout_t *r = &ui->stack[ui->stack_depth - 1];
    int vw = (r->bounds.x + r->bounds.w) - r->cur_x;
    if (vw > 0) {
        kbit_rect_t vr = kbit_alloc_rect(ui, vw, FILE_ROW_H * ui->canvas.scale);
        draw_sel_label_in(ui, val_id, vr, r->bounds, value, col);
    }
    kbit_row_end(ui);
    if (divider) kbit_divider(ui);
}

static void render_picker_file(kbit_ui_t *ui, const kdown_state_t *st,
                               char *edit_buf, size_t edit_cap, kdown_hit_t *hit) {
    const kbit_theme_t *t = &ui->theme;
    int sc = ui->canvas.scale;

    kbit_body_begin(ui, "body", BOT_BAR_H, 0, 0);
    kbit_layout_t *bl = &ui->stack[ui->stack_depth - 1];
    if (bl->bounds.h < (PICKER_FILE_HDR_H + PICKER_ACT_H) * sc) {
        kbit_body_end(ui);
        return;
    }

    kbit_row_begin(ui, "file_hdr_row", PICKER_FILE_HDR_H, 8);
    draw_bar_strip(ui, true, false);
    kbit_layout_t *hl = &ui->stack[ui->stack_depth - 1];
    hl->cur_x += PAD_X * sc;
    kbit_label(ui, "file_hdr_title", "Confirm file download", t->text_pri);
    int tag_w = kbit_measure_badge_w(ui, "[FILE]");
    if (hl->cur_x + tag_w + PAD_X * sc <= hl->bounds.x + hl->bounds.w) {
        kbit_spacer_flex(ui, tag_w + PAD_X * sc);
        (void)kbit_badge(ui, "file_hdr_badge", "[FILE]", t->text_sec, t->pill_bg, t->pill_bdr, false);
    }
    kbit_row_end(ui);

    int form_h = bl->bounds.h - (PICKER_FILE_HDR_H + PICKER_ACT_H) * sc;
    kbit_panel_begin(ui, "file_form", 0, form_h, PAD_X, 0, t->bg, t->bg);
    const kdown_candidate_t *cand = (st->cand_count > 0) ? &st->cands[0] : NULL;
    int lbl_w = 84;

    if (!cand) {
        draw_center_text(ui, "No file selected", 24, t->text_sec);
    } else if (form_h >= 40 * sc) {
        const char *fname = cand->filename[0] ? cand->filename :
                            (cand->title[0] ? cand->title : cand->url);
        const char *rl = cand->rule_label[0] ? cand->rule_label : "Default";

        kbit_row_begin(ui, "file_row_name", FILE_ROW_H, 8);
        draw_row_label(ui, "File", lbl_w, FILE_ROW_H, t->text_dim);
        if (st->edit_target == EDIT_PICKER_NAME) {
            run_text_input(ui, "edit_picker_name", edit_buf, edit_cap, 0,
                           NULL, st->edit_suffix, true, false, hit, HIT_EDIT_SUBMIT);
        } else {
            int btn_w = kbit_measure_button_w(ui, "Rename (n)");
            kbit_layout_t *r0 = &ui->stack[ui->stack_depth - 1];
            int nw = (r0->bounds.x + r0->bounds.w) - r0->cur_x - btn_w - r0->gap;
            if (nw > 0) {
                kbit_rect_t nr = kbit_alloc_rect(ui, nw, FILE_ROW_H * sc);
                draw_sel_label_in(ui, "file_name", nr, r0->bounds, fname, t->text_pri);
            }
            if ((r0->bounds.x + r0->bounds.w) - r0->cur_x >= btn_w) {
                kbit_spacer_flex(ui, btn_w);
                if (kbit_button(ui, "btn_picker_name", "Rename (n)", KBIT_BTN_NORMAL)) {
                    record_hit(hit, HIT_PICKER_NAME_BTN, 0);
                }
            }
        }
        kbit_row_end(ui);
        kbit_divider(ui);

        file_sel_row(ui, "file_row_url", "file_url", "URL", cand->url, t->text_sec, true);
        file_sel_row(ui, "file_row_rule", "file_rule", "Rule", rl, t->text_sec, true);

        kbit_row_begin(ui, "file_row_dir", FILE_ROW_H, 8);
        draw_row_label(ui, "Folder", lbl_w, FILE_ROW_H, t->text_dim);
        if (st->edit_target == EDIT_PICKER_DIR) {
            run_text_input(ui, "edit_picker_dir", edit_buf, edit_cap, 0,
                           NULL, NULL, false, false, hit, HIT_EDIT_SUBMIT);
        } else {
            char short_dir[KDOWN_MAX_PATH];
            char dest_line[KDOWN_MAX_PATH + 8];
            shorten_home_path(picker_resolved_dir(st), short_dir, sizeof(short_dir));
            snprintf(dest_line, sizeof(dest_line), "-> %s", short_dir);
            int btn_w = kbit_measure_button_w(ui, "Change (d)");
            kbit_layout_t *r3 = &ui->stack[ui->stack_depth - 1];
            int pw = (r3->bounds.x + r3->bounds.w) - r3->cur_x - btn_w - r3->gap;
            if (pw > 0) {
                kbit_rect_t pr = kbit_alloc_rect(ui, pw, FILE_ROW_H * sc);
                draw_sel_label_in(ui, "file_folder", pr, r3->bounds, dest_line, t->text_pri);
            }
            if ((r3->bounds.x + r3->bounds.w) - r3->cur_x >= btn_w) {
                kbit_spacer_flex(ui, btn_w);
                if (kbit_button(ui, "btn_picker_dir", "Change (d)", KBIT_BTN_NORMAL)) {
                    record_hit(hit, HIT_PICKER_DIR_BTN, 0);
                }
            }
        }
        kbit_row_end(ui);
        kbit_divider(ui);

        privacy_badge_t pb = compute_privacy_badge(t, st);
        char priv_line[160];
        const char *mlbl = kdown_privacy_label(st->settings.privacy.mode);
        if (st->settings.privacy.mode == PRIV_TOR ||
            st->settings.privacy.mode == PRIV_PROXY) {
            const char *st_str = st->privacy_proxy_ok ? "active" :
                (st->settings.privacy.strict_privacy ? "unreachable (blocked)" : "unreachable");
            snprintf(priv_line, sizeof(priv_line), "%s  %s - %s%s",
                     pb.label, mlbl, st_str,
                     st->settings.privacy.https_only ? "  [HTTPS-only]" : "");
        } else {
            snprintf(priv_line, sizeof(priv_line), "%s  %s%s",
                     pb.label, mlbl,
                     st->settings.privacy.https_only ? "  [HTTPS-only]" : "");
        }
        file_sel_row(ui, "file_row_priv", "file_privacy", "Privacy", priv_line, pb.fg, false);
    }
    kbit_panel_end(ui);

    char short_dir[KDOWN_MAX_PATH];
    char info[KDOWN_MAX_PATH + 16];
    shorten_home_path(picker_resolved_dir(st), short_dir, sizeof(short_dir));
    snprintf(info, sizeof(info), "-> %s", short_dir);
    render_picker_footer(ui, info, "Download", st->cand_count > 0, hit);
    kbit_body_end(ui);
}

static bool str_contains_ci(const char *hay, const char *needle) {
    if (!needle || !needle[0]) return true;
    if (!hay || !hay[0]) return false;
    size_t nlen = strlen(needle);
    for (const char *p = hay; *p; p++) {
        size_t k = 0;
        while (k < nlen && p[k]) {
            unsigned char a = (unsigned char)p[k];
            unsigned char b = (unsigned char)needle[k];
            if (a >= 'A' && a <= 'Z') a = (unsigned char)(a + ('a' - 'A'));
            if (b >= 'A' && b <= 'Z') b = (unsigned char)(b + ('a' - 'A'));
            if (a != b) break;
            k++;
        }
        if (k == nlen) return true;
    }
    return false;
}

bool ui_cand_matches_filter(const kdown_candidate_t *cand, const char *filter) {
    if (!cand) return false;
    if (!filter || !filter[0]) return true;
    return str_contains_ci(cand->title, filter) ||
           str_contains_ci(cand->filename, filter) ||
           str_contains_ci(cand->format_summary, filter) ||
           str_contains_ci(cand->codec, filter) ||
           str_contains_ci(cand->ext, filter) ||
           str_contains_ci(cand->duration, filter) ||
           str_contains_ci(cand->size_str, filter) ||
           str_contains_ci(cand->url, filter);
}

static const char *cand_source_tag(kdown_cand_source_t src) {
    switch (src) {
        case CAND_SRC_YTDLP: return "yt-dlp";
        case CAND_SRC_PAGE:  return "page";
        case CAND_SRC_DOM:   return "DOM";
        case CAND_SRC_FILE:  return "file";
        default:             return "media";
    }
}

static void format_bytes_human(uint64_t bytes, char *out, size_t cap) {
    if (!out || cap == 0) return;
    if (bytes == 0) {
        out[0] = '\0';
        return;
    }
    if (bytes >= 1073741824ULL) {
        snprintf(out, cap, "%.2f GiB", (double)bytes / 1073741824.0);
    } else if (bytes >= 1048576ULL) {
        snprintf(out, cap, "%.1f MiB", (double)bytes / 1048576.0);
    } else if (bytes >= 1024ULL) {
        snprintf(out, cap, "%.0f KiB", (double)bytes / 1024.0);
    } else {
        snprintf(out, cap, "%llu B", (unsigned long long)bytes);
    }
}

static void picker_cand_stem_and_suffix(const kdown_candidate_t *cand,
                                        const picker_opts_t *po,
                                        char *stem, size_t stem_cap,
                                        char *suf, size_t suf_cap) {
    if (stem && stem_cap > 0) stem[0] = '\0';
    if (suf && suf_cap > 0) suf[0] = '\0';
    if (!cand) return;

    const char *base = cand->filename[0] ? cand->filename : cand->title;
    kdown_dl_opts_t opts;
    kdown_dl_opts_default(&opts);
    opts.video_fmt = po->peff.video_fmt;
    opts.audio_fmt = po->peff.audio_fmt;
    ytdlp_candidate_rename_suffix_ex(cand, po->active_q, &opts, suf, suf_cap);
    if (!base || !base[0]) return;

    size_t bl = strlen(base);
    size_t sl = suf ? strlen(suf) : 0;
    if (sl > 0 && bl > sl && strcasecmp(base + bl - sl, suf) == 0) {
        snprintf(stem, stem_cap, "%.*s", (int)(bl - sl), base);
    } else {
        snprintf(stem, stem_cap, "%s", base);
    }
}

static void picker_format_preview_path(const kdown_state_t *st, const picker_opts_t *po,
                                       char *out, size_t cap) {
    if (!out || cap == 0) return;
    out[0] = '\0';
    if (!st) return;

    char short_dir[KDOWN_MAX_PATH];
    shorten_home_path(picker_resolved_dir(st), short_dir, sizeof(short_dir));
    if (!short_dir[0]) snprintf(short_dir, sizeof(short_dir), "~");

    size_t sel_cnt = kdown_state_selected_cand_count(st);
    const kdown_candidate_t *single = NULL;
    if (sel_cnt == 1) {
        for (size_t i = 0; i < st->cand_count; i++) {
            if (st->cands[i].selected) { single = &st->cands[i]; break; }
        }
    } else if (sel_cnt == 0 && st->cand_count > 0) {
        size_t focus = (st->cand_sel < st->cand_count) ? st->cand_sel : 0;
        single = &st->cands[focus];
    }

    if (single) {
        char stem[KDOWN_MAX_TITLE];
        char suf[KDOWN_MAX_EXT + 2];
        picker_cand_stem_and_suffix(single, po, stem, sizeof(stem), suf, sizeof(suf));
        size_t dl = strlen(short_dir);
        const char *sep = (dl > 0 && short_dir[dl - 1] == '/') ? "" : "/";
        snprintf(out, cap, "-> %s%s%s%s", short_dir, sep, stem[0] ? stem : "video", suf);
    } else if (sel_cnt > 1) {
        const char *ext = (po->active_q == QUAL_AUDIO)
            ? kdown_audio_fmt_ext(po->peff.audio_fmt)
            : kdown_video_fmt_ext(po->peff.video_fmt);
        if (ext && ext[0]) {
            snprintf(out, cap, "-> %s  (%zu files \xC2\xB7 .%s)", short_dir, sel_cnt, ext);
        } else {
            snprintf(out, cap, "-> %s  (%zu files)", short_dir, sel_cnt);
        }
    } else {
        snprintf(out, cap, "-> %s", short_dir);
    }
}

static uint64_t picker_selected_size_bytes(const kdown_state_t *st) {
    uint64_t total = 0;
    for (size_t i = 0; i < st->cand_count; i++) {
        if (st->cands[i].selected) total += st->cands[i].filesize_bytes;
    }
    return total;
}

static void picker_render_cand_list(kbit_ui_t *ui, kdown_state_t *st,
                                    const size_t *vis_map, size_t vis_cnt,
                                    int *cand_scroll_px, kdown_hit_t *hit) {
    kbit_canvas_t *c = &ui->canvas;
    const kbit_theme_t *t = &ui->theme;
    int sc = c->scale;

    if (st->cand_count == 0) {
        kbit_layout_t *lay = &ui->stack[ui->stack_depth - 1];
        int top_pad = (lay->bounds.h / sc - 24) / 2;
        if (top_pad > 0) kbit_spacer(ui, top_pad);
        draw_center_text(ui, "No videos found", 24, t->text_sec);
        *cand_scroll_px = 0;
        st->cand_scroll = 0;
        return;
    }

    if (vis_cnt == 0) {
        kbit_vbox_begin(ui, "cand_empty_filter", 0, 0, 12, 8);
        kbit_label_centered(ui, "cand_no_match", "No matching videos", t->text_sec);
        kbit_row_begin(ui, "cand_clear_row", 26, 6);
        int bw = kbit_measure_button_w(ui, "Clear filter");
        kbit_layout_t *rl = &ui->stack[ui->stack_depth - 1];
        int pad = (rl->bounds.w - bw) / 2;
        if (pad > 0) (void)kbit_alloc_rect(ui, pad, 24 * sc);
        if (kbit_button(ui, "btn_clear_filter", "Clear filter", KBIT_BTN_NORMAL)) {
            st->cand_filter[0] = '\0';
            if (st->edit_target == EDIT_PICKER_FILTER) {
                st->edit_target = EDIT_NONE;
                kbit_ui_clear_focus(ui);
            }
            ui->wants_redraw = true;
        }
        kbit_row_end(ui);
        kbit_vbox_end(ui);
        *cand_scroll_px = 0;
        st->cand_scroll = 0;
        return;
    }

    kbit_scroll_state_t lst;
    memset(&lst, 0, sizeof(lst));
    lst.scroll_px = *cand_scroll_px;
    int sel_vis = 0;
    for (size_t k = 0; k < vis_cnt; k++) {
        if (vis_map[k] == st->cand_sel) { sel_vis = (int)k; break; }
    }
    lst.selected_idx = sel_vis;

    kbit_scroll_list_begin(ui, "cand_list", &lst, (int)vis_cnt, CAND_ROW_H, 0);
    kbit_layout_t *cur_lay = &ui->stack[ui->stack_depth - 1];
    int saved_parent = cur_lay->node_idx;
    cur_lay->node_idx = lst.list_node_idx;

    int row_h = CAND_ROW_H * sc;
    int sb_reserve = ((int64_t)vis_cnt * row_h > lst.list_rect.h) ? 8 * sc : 0;
    int lx = lst.list_rect.x;
    int row_w = lst.list_rect.w - sb_reserve;
    int pad_x = 10 * sc;
    int content_r = lx + row_w - pad_x;
    int chk_w = kbit_font_text_width("[x]", sc);

    for (int vidx = lst.visible_first; vidx < lst.visible_last; vidx++) {
        size_t i = vis_map[vidx];
        int ry = lst.list_rect.y + vidx * row_h - lst.scroll_px;
        if (ry + row_h <= lst.list_rect.y || ry >= lst.list_rect.y + lst.list_rect.h) continue;

        const kdown_candidate_t *cand = &st->cands[i];
        bool focused = (i == st->cand_sel);
        const char *title = cand->title[0] ? cand->title : cand->url;

        kbit_rect_t rr = { lx, ry, row_w, row_h };
        kbit_rect_t chk_r = { lx + pad_x - 3 * sc, ry + 5 * sc, chk_w + 6 * sc, 20 * sc };
        int body_x = chk_r.x + chk_r.w + 2 * sc;
        kbit_rect_t body_r = { body_x, ry, (lx + row_w) - body_x, row_h };

        char chkid[32], cid[32];
        snprintf(chkid, sizeof(chkid), "cand_chk_%zu", i);
        snprintf(cid, sizeof(cid), "cand_row_%zu", i);
        bool chk_hov = reg_hit(ui, chkid, cand->selected ? "[x]" : "[ ]",
                               chk_r, lst.list_rect, hit, HIT_CAND_CHECK, (int)i);
        bool row_hov = reg_hit(ui, cid, title, body_r, lst.list_rect,
                               hit, HIT_CAND_ROW, (int)i);

        if (focused) {
            kbit_draw_rect(c, rr, t->row_sel);
            kbit_draw_vline(c, lx, ry, row_h, t->accent, 2 * sc);
        } else {
            if (row_hov || chk_hov) kbit_draw_rect(c, rr, t->row_hover);
            kbit_draw_hline(c, lx + pad_x, ry + row_h - sc, row_w - 2 * pad_x, t->row_sep, sc);
        }

        int y1 = ry + 7 * sc;
        int y2 = ry + 26 * sc;
        uint32_t chk_col = cand->selected ? t->accent : (chk_hov ? t->text_pri : t->text_dim);
        kbit_draw_text(c, lx + pad_x, y1, cand->selected ? "[x]" : "[ ]", chk_col);

        int text_x = body_x + 2 * sc;
        int dur_w = cand->duration[0] ? kbit_font_text_width(cand->duration, sc) : 0;
        int title_max = content_r - text_x;
        if (dur_w > 0 && dur_w + 10 * sc < title_max) {
            kbit_draw_text(c, content_r - dur_w, y1, cand->duration, t->text_sec);
            title_max -= (dur_w + 10 * sc);
        }
        if (title_max > 0) {
            kbit_draw_text_clipped(c, text_x, y1, title_max, title,
                                   cand->selected ? t->text_pri : t->text_sec);
        }

        int bx = text_x;
        int badge_y = y2 - sc;
        if (cand->max_height >= 2160) {
            bx = draw_micro_badge(c, bx, badge_y, content_r, "4K", t->accent, t->pill_bg, t->pill_bdr);
        } else if (cand->max_height >= 1440) {
            bx = draw_micro_badge(c, bx, badge_y, content_r, "1440p", t->text_pri, t->pill_bg, t->pill_bdr);
        } else if (cand->max_height >= 1080) {
            bx = draw_micro_badge(c, bx, badge_y, content_r, "1080p", t->text_sec, t->pill_bg, t->pill_bdr);
        } else if (cand->max_height >= 720) {
            bx = draw_micro_badge(c, bx, badge_y, content_r, "720p", t->text_sec, t->pill_bg, t->pill_bdr);
        } else if (ytdlp_candidate_is_audio_only(cand)) {
            bx = draw_micro_badge(c, bx, badge_y, content_r, "AUDIO", t->amber, t->amber_bg, t->amber_bdr);
        }
        if (cand->has_manual_subs) {
            char sb[32];
            if (cand->manual_total > 1) snprintf(sb, sizeof(sb), "SUB:%zu", cand->manual_total);
            else snprintf(sb, sizeof(sb), "SUB");
            bx = draw_micro_badge(c, bx, badge_y, content_r, sb, t->green, t->green_bg, t->green_bdr);
        } else if (cand->has_auto_subs) {
            bx = draw_micro_badge(c, bx, badge_y, content_r, "CC", t->text_sec, t->pill_bg, t->pill_bdr);
        }
        if (cand->size_str[0] && bx + kbit_font_text_width(cand->size_str, sc) + 8 * sc <= content_r) {
            kbit_draw_text(c, bx + 2 * sc, y2, cand->size_str, t->text_dim);
            bx += kbit_font_text_width(cand->size_str, sc) + 10 * sc;
        }
        const char *stag = cand_source_tag(cand->source);
        int sw = kbit_font_text_width(stag, sc) + 8 * sc;
        if (bx + sw <= content_r) {
            uint32_t sfg = (cand->source == CAND_SRC_YTDLP) ? t->text_sec : t->amber;
            uint32_t sbg = (cand->source == CAND_SRC_YTDLP) ? t->pill_bg : t->amber_bg;
            uint32_t sbdr = (cand->source == CAND_SRC_YTDLP) ? t->pill_bdr : t->amber_bdr;
            (void)draw_micro_badge(c, content_r - sw, badge_y, content_r, stag, sfg, sbg, sbdr);
        }
    }

    cur_lay->node_idx = saved_parent;
    kbit_scroll_list_end(ui, &lst);
    *cand_scroll_px = lst.scroll_px;
    st->cand_scroll = (row_h > 0) ? (size_t)(lst.scroll_px / row_h) : 0;
}

static void picker_render_single_card(kbit_ui_t *ui, kdown_state_t *st, kdown_hit_t *hit) {
    const kbit_theme_t *t = &ui->theme;
    const kdown_candidate_t *cand = &st->cands[0];
    int sc = ui->canvas.scale;

    kbit_panel_begin(ui, "picker_single_card", 0, 0, 12, 8, t->panel_bg, t->hairline);

    kbit_row_begin(ui, "single_top_row", 22, 6);
    {
        const char *clbl = cand->selected ? "[x] Include" : "[ ] Include";
        int cw = kbit_font_text_width(clbl, sc) + 8 * sc;
        kbit_rect_t cr = kbit_alloc_rect(ui, cw, 22 * sc);
        bool hov = reg_hit(ui, "cand_chk_0", clbl, cr, ui->stack[ui->stack_depth - 1].bounds,
                           hit, HIT_CAND_CHECK, 0);
        if (hov) kbit_draw_rect(&ui->canvas, cr, t->row_hover);
        int cy = cr.y + (cr.h - KBIT_FONT_H * sc) / 2;
        int cx = kbit_draw_text(&ui->canvas, cr.x + 2 * sc, cy,
                                cand->selected ? "[x]" : "[ ]",
                                cand->selected ? t->accent : (hov ? t->text_pri : t->text_dim));
        kbit_draw_text(&ui->canvas, cx + 8 * sc, cy, "Include",
                       cand->selected ? t->text_pri : t->text_sec);
    }
    const char *stag = cand_source_tag(cand->source);
    kbit_spacer_flex(ui, kbit_measure_badge_w(ui, stag));
    uint32_t sfg = (cand->source == CAND_SRC_YTDLP) ? t->text_sec : t->amber;
    uint32_t sbg = (cand->source == CAND_SRC_YTDLP) ? t->pill_bg : t->amber_bg;
    uint32_t sbdr = (cand->source == CAND_SRC_YTDLP) ? t->pill_bdr : t->amber_bdr;
    (void)kbit_badge(ui, "cand_src_0", stag, sfg, sbg, sbdr, false);
    kbit_row_end(ui);

    const char *title = cand->title[0] ? cand->title : cand->url;
    kbit_rect_t tr = kbit_alloc_rect(ui, 0, 22 * sc);
    if (tr.w > 0 && tr.h > 0) {
        bool hov = reg_hit(ui, "cand_row_0", title, tr, ui->stack[ui->stack_depth - 1].bounds,
                           hit, HIT_CAND_ROW, 0);
        if (hov) kbit_draw_rect(&ui->canvas, tr, t->row_hover);
        kbit_draw_text_clipped(&ui->canvas, tr.x, tr.y + (tr.h - KBIT_FONT_H * sc) / 2,
                               tr.w, title, t->text_pri);
    }

    kbit_divider(ui);

    if (cand->duration[0]) {
        (void)kbit_kv_row(ui, "kv_dur", "Duration", cand->duration, t->text_pri, false);
    }
    if (cand->format_summary[0] && strcasecmp(cand->format_summary, "NA") != 0) {
        char res[80];
        if (cand->max_height >= 2160) snprintf(res, sizeof(res), "%s (4K)", cand->format_summary);
        else snprintf(res, sizeof(res), "%s", cand->format_summary);
        (void)kbit_kv_row(ui, "kv_res", "Quality", res, t->text_pri, false);
    }
    {
        char stream[96] = {0};
        size_t pos = 0;
        if (cand->fps > 0) {
            pos += (size_t)snprintf(stream + pos, sizeof(stream) - pos, "%dfps", cand->fps);
        }
        if (cand->codec[0] && pos < sizeof(stream) - 4) {
            pos += (size_t)snprintf(stream + pos, sizeof(stream) - pos, "%s%s",
                                    pos ? " \xC2\xB7 " : "", cand->codec);
        }
        if (cand->ext[0] && pos < sizeof(stream) - 4) {
            char uext[KDOWN_MAX_EXT];
            size_t k = 0;
            for (; cand->ext[k] && k + 1 < sizeof(uext); k++) {
                char ch = cand->ext[k];
                uext[k] = (ch >= 'a' && ch <= 'z') ? (char)(ch - ('a' - 'A')) : ch;
            }
            uext[k] = '\0';
            (void)snprintf(stream + pos, sizeof(stream) - pos, "%s%s",
                           pos ? " \xC2\xB7 " : "", uext);
        }
        if (stream[0]) (void)kbit_kv_row(ui, "kv_stream", "Stream", stream, t->text_sec, false);
    }
    if (cand->size_str[0]) {
        (void)kbit_kv_row(ui, "kv_size", "Est. size", cand->size_str, t->text_sec, false);
    }
    {
        char sub_val[96];
        uint32_t sub_col = t->text_dim;
        if (!cand->sub_known) {
            snprintf(sub_val, sizeof(sub_val), "Unknown");
        } else if (cand->has_manual_subs) {
            snprintf(sub_val, sizeof(sub_val), "%zu language%s",
                     cand->manual_total, cand->manual_total == 1 ? "" : "s");
            sub_col = t->green;
        } else if (cand->has_auto_subs) {
            snprintf(sub_val, sizeof(sub_val), "Auto (%zu)", cand->auto_total);
            sub_col = t->text_sec;
        } else {
            snprintf(sub_val, sizeof(sub_val), "None");
        }
        (void)kbit_kv_row(ui, "kv_subs", "Subtitles", sub_val, sub_col, false);
    }

    if (cand->url[0]) {
        kbit_layout_t *pl = &ui->stack[ui->stack_depth - 1];
        if ((pl->bounds.y + pl->bounds.h - pl->pad) - pl->cur_y >= 24 * sc) {
            kbit_spacer_flex(ui, 18 * sc);
            kbit_rect_t ur = kbit_alloc_rect(ui, 0, KBIT_FONT_H * sc);
            if (ur.w > 0 && ur.h > 0) {
                draw_sel_label_in(ui, "cand_url_0", ur, pl->bounds, cand->url, t->text_dim);
            }
        }
    }

    kbit_panel_end(ui);
}

static void picker_render_inspector(kbit_ui_t *ui, const picker_opts_t *po,
                                    kdown_state_t *st, char *edit_buf,
                                    size_t edit_cap, kdown_hit_t *hit) {
    const kbit_theme_t *t = &ui->theme;
    int sc = ui->canvas.scale;
    bool has_ff = (!st->has_ffmpeg_checked) ? true : st->has_ffmpeg;
    bool is_audio = (po->active_q == QUAL_AUDIO || po->pinfo.audio_only);
    size_t focus_idx = (st->cand_sel < st->cand_count) ? st->cand_sel : 0;
    const kdown_candidate_t *focus = (st->cand_count > 0) ? &st->cands[focus_idx] : NULL;
    const int lbl_w = 64;

    kbit_panel_begin(ui, "picker_right", 0, 0, 12, 6, t->panel_bg, t->hairline);

    {
        char live_badge[48];
        if (is_audio) {
            if (po->peff.audio_fmt != AUD_FMT_ORIG) {
                snprintf(live_badge, sizeof(live_badge), "Audio \xC2\xB7 %s",
                         kdown_audio_fmt_label(po->peff.audio_fmt));
            } else {
                snprintf(live_badge, sizeof(live_badge), "Audio");
            }
        } else if (po->peff.video_fmt != VID_FMT_AUTO) {
            snprintf(live_badge, sizeof(live_badge), "%s \xC2\xB7 %s",
                     kdown_quality_label(po->active_q),
                     kdown_video_fmt_label(po->peff.video_fmt));
        } else {
            snprintf(live_badge, sizeof(live_badge), "%s", kdown_quality_label(po->active_q));
        }
        kbit_row_begin(ui, "insp_hdr", 20, 6);
        draw_row_label(ui, "OPTIONS", 72, 20, t->text_dim);
        int bw = kbit_measure_badge_w(ui, live_badge);
        kbit_layout_t *rl = &ui->stack[ui->stack_depth - 1];
        if (rl->cur_x + bw <= rl->bounds.x + rl->bounds.w) {
            kbit_spacer_flex(ui, bw);
            (void)kbit_badge(ui, "picker_summary_badge", live_badge,
                             t->text_pri, t->pill_bg, t->pill_bdr, false);
        }
        kbit_row_end(ui);
    }

    {
        kbit_row_begin(ui, "insp_name_hdr", 24, 6);
        draw_row_label(ui, (st->cand_count > 1) ? "Filename (focused)" : "Filename",
                       160, 24, t->text_sec);
        if (st->edit_target == EDIT_PICKER_NAME) {
            const char *h = "Enter save  Esc cancel";
            kbit_spacer_flex(ui, kbit_font_text_width(h, sc));
            draw_row_label(ui, h, 180, 24, t->amber);
        } else {
            kbit_spacer_flex(ui, kbit_measure_button_w(ui, "Rename (n)"));
            if (kbit_button(ui, "btn_picker_name", "Rename (n)", KBIT_BTN_GHOST)) {
                record_hit(hit, HIT_PICKER_NAME_BTN, 0);
            }
        }
        kbit_row_end(ui);

        if (st->edit_target == EDIT_PICKER_NAME) {
            run_text_input(ui, "edit_picker_name", edit_buf, edit_cap, 0,
                           NULL, st->edit_suffix, true, false, hit, HIT_EDIT_SUBMIT);
        } else {
            char stem[KDOWN_MAX_TITLE];
            char suf[KDOWN_MAX_EXT + 2];
            picker_cand_stem_and_suffix(focus, po, stem, sizeof(stem), suf, sizeof(suf));
            run_text_input(ui, "edit_picker_name", stem, sizeof(stem), 0,
                           NULL, suf, false, true, hit, HIT_EDIT_SUBMIT);
            const kbit_node_t *ni = kbit_ui_find_node(ui, "edit_picker_name");
            if (ni && ui->mouse_pressed && kbit_rect_contains(ni->rect, ui->mouse_x, ui->mouse_y)) {
                record_hit(hit, HIT_PICKER_NAME_BTN, 0);
            }
        }
    }

    {
        kbit_row_begin(ui, "insp_mode_row", 26, 4);
        draw_row_label(ui, "Mode", lbl_w, 26, t->text_dim);
        static const char *const mode_labels[2] = { "Video", "Audio only" };
        int midx = is_audio ? 1 : 0;
        if (kbit_pills(ui, "mode_pills", mode_labels, 2, &midx)) {
            record_hit(hit, HIT_MODE_PILL, midx);
        }
        kbit_row_end(ui);
    }

    {
        kbit_row_begin(ui, "insp_qual_row", 26, 4);
        draw_row_label(ui, is_audio ? "Stream" : "Quality", lbl_w, 26, t->text_dim);
        if (is_audio) {
            (void)kbit_badge(ui, "audio_stream_badge", "Best available audio",
                             t->text_sec, t->pill_bg, t->pill_bdr, false);
        } else {
            for (int i = 0; i < QUAL_COUNT; i++) {
                if (i == QUAL_AUDIO) continue;
                if (!ytdlp_quality_available((kdown_quality_t)i, po->pinfo.max_height, po->pinfo.audio_only)) {
                    continue;
                }
                char pid[24];
                snprintf(pid, sizeof(pid), "qual_pill_%d", i);
                if (tip_button(ui, pid, kdown_quality_label((kdown_quality_t)i),
                               po->active_q == (kdown_quality_t)i, false, NULL)) {
                    record_hit(hit, HIT_QUALITY_PILL, i);
                }
            }
        }
        kbit_row_end(ui);
    }

    {
        kbit_row_begin(ui, "insp_fmt_row", 26, 4);
        draw_row_label(ui, "Format", lbl_w, 26, t->text_dim);
        if (is_audio) {
            for (int i = 0; i < AUD_FMT_COUNT; i++) {
                bool dis = (i != AUD_FMT_ORIG && !has_ff);
                char aid[24];
                snprintf(aid, sizeof(aid), "afmt_pill_%d", i);
                if (tip_button(ui, aid, kdown_audio_fmt_label((kdown_audio_fmt_t)i),
                               po->peff.audio_fmt == (kdown_audio_fmt_t)i, dis,
                               dis ? "Install ffmpeg to transcode audio" : NULL)) {
                    record_hit(hit, HIT_AUDIO_FMT_PILL, i);
                }
            }
        } else {
            for (int i = 0; i < VID_FMT_COUNT; i++) {
                bool dis = (i != VID_FMT_AUTO && !has_ff);
                char vid[24];
                snprintf(vid, sizeof(vid), "vfmt_pill_%d", i);
                if (tip_button(ui, vid, kdown_video_fmt_label((kdown_video_fmt_t)i),
                               po->peff.video_fmt == (kdown_video_fmt_t)i, dis,
                               dis ? "Install ffmpeg to change container" : NULL)) {
                    record_hit(hit, HIT_VIDEO_FMT_PILL, i);
                }
            }
        }
        if (!has_ff) {
            (void)kbit_badge(ui, "badge_no_ffmpeg", "no ffmpeg",
                             t->amber, t->amber_bg, t->amber_bdr, false);
        }
        kbit_row_end(ui);
    }

    {
        kbit_row_begin(ui, "insp_sub_row", 26, 4);
        draw_row_label(ui, "Subs", lbl_w, 26, t->text_dim);
        if (is_audio) {
            draw_row_label(ui, "Not used in audio mode", 240, 26, t->text_dim);
        } else if (po->pinfo.can_subs) {
            for (int i = 0; i < SUB_COUNT; i++) {
                bool dis = (i == SUB_EMBED && !po->pinfo.can_embed_subs);
                char sid[24];
                snprintf(sid, sizeof(sid), "sub_pill_%d", i);
                if (tip_button(ui, sid, kdown_sub_mode_label((kdown_sub_mode_t)i),
                               po->peff.sub_mode == (kdown_sub_mode_t)i, dis,
                               dis ? "Embedding subtitles requires ffmpeg" : NULL)) {
                    record_hit(hit, HIT_SUB_MODE_PILL, i);
                }
            }
            if (po->pinfo.sub_lang_count > 0) {
                bool is_all = (st->dl_opts.sub_lang[0] &&
                               strcasecmp(st->dl_opts.sub_lang, "all") == 0);
                const char *base_lang = is_all ? "All" :
                    (po->peff.sub_lang_label[0] ? po->peff.sub_lang_label : po->pinfo.sub_langs[0]);
                char lang_lbl[KDOWN_MAX_SUB_LANG_LEN + 12];
                if (po->pinfo.sub_lang_count > 1) {
                    snprintf(lang_lbl, sizeof(lang_lbl), "%s%s v",
                             base_lang, (!is_all && po->peff.sub_lang_is_auto) ? "*" : "");
                } else if (!is_all && po->peff.sub_lang_is_auto) {
                    snprintf(lang_lbl, sizeof(lang_lbl), "%s auto", base_lang);
                } else {
                    snprintf(lang_lbl, sizeof(lang_lbl), "%s", base_lang);
                }
                bool clickable = (po->pinfo.sub_lang_count > 1);
                if (tip_button(ui, "btn_sub_lang", lang_lbl, false, !clickable,
                               clickable ? "Cycle subtitle language (g)" : NULL)) {
                    record_hit(hit, HIT_SUB_LANG_BTN, 0);
                }
            }
            if (po->pinfo.selected_count > 1 &&
                po->pinfo.subs_cand_count > 0 &&
                po->pinfo.subs_cand_count < po->pinfo.selected_count) {
                char sfrac[48];
                snprintf(sfrac, sizeof(sfrac), "%zu/%zu",
                         po->pinfo.subs_cand_count, po->pinfo.selected_count);
                (void)kbit_badge(ui, "badge_sub_part", sfrac,
                                 t->text_dim, t->pill_bg, t->pill_bdr, false);
            }
        } else {
            draw_row_label(ui, po->pinfo.sub_disabled_reason
                           ? po->pinfo.sub_disabled_reason : "None available",
                           240, 26, t->text_dim);
        }
        kbit_row_end(ui);
    }

    {
        kbit_row_begin(ui, "insp_extras_row", 26, 10);
        draw_row_label(ui, "Extras", lbl_w, 26, t->text_dim);
        if (po->pinfo.can_meta) {
            bool mv = po->peff.embed_metadata;
            bool pm = mv;
            if (kbit_toggle(ui, "btn_meta_toggle", "Metadata", &mv) && mv != pm) {
                record_hit(hit, HIT_META_TOGGLE, 0);
            }
        } else {
            const char *mr = po->pinfo.meta_disabled_reason ? po->pinfo.meta_disabled_reason : "unavailable";
            (void)tip_button(ui, "btn_meta_toggle", "Metadata", false, true, mr);
        }
        if (po->pinfo.can_thumb) {
            bool tv = po->peff.embed_thumbnail;
            bool pt = tv;
            if (kbit_toggle(ui, "btn_thumb_toggle", "Thumbnail", &tv) && tv != pt) {
                record_hit(hit, HIT_THUMB_TOGGLE, 0);
            }
        } else {
            char tlbl[48];
            const char *tr = po->pinfo.thumb_disabled_reason ? po->pinfo.thumb_disabled_reason : "unavailable";
            snprintf(tlbl, sizeof(tlbl), "Thumb (%s)", tr);
            (void)tip_button(ui, "btn_thumb_toggle", tlbl, false, true, tr);
        }
        kbit_row_end(ui);
    }

    kbit_divider(ui);

    if (st->edit_target == EDIT_PICKER_DIR) {
        kbit_row_begin(ui, "insp_dir_row", 26, 6);
        draw_row_label(ui, "Folder", lbl_w, 26, t->amber);
        run_text_input(ui, "edit_picker_dir", edit_buf, edit_cap, 0,
                       NULL, NULL, false, false, hit, HIT_EDIT_SUBMIT);
        kbit_row_end(ui);
    } else {
        char short_dir[KDOWN_MAX_PATH];
        shorten_home_path(picker_resolved_dir(st), short_dir, sizeof(short_dir));
        kbit_row_begin(ui, "insp_dir_row", 26, 6);
        draw_row_label(ui, "Save to", lbl_w, 26, t->text_dim);
        int btn_w = kbit_measure_button_w(ui, "Folder (d)");
        kbit_layout_t *rl = &ui->stack[ui->stack_depth - 1];
        int path_w = (rl->bounds.x + rl->bounds.w) - rl->cur_x - btn_w - 8 * sc;
        if (path_w > 0) {
            kbit_rect_t pr = kbit_alloc_rect(ui, path_w, 26 * sc);
            draw_sel_label_in(ui, "picker_dir_lbl", pr, rl->bounds,
                              short_dir[0] ? short_dir : "~", t->text_pri);
        }
        kbit_spacer_flex(ui, btn_w);
        if (kbit_button(ui, "btn_picker_dir", "Folder (d)", KBIT_BTN_NORMAL)) {
            record_hit(hit, HIT_PICKER_DIR_BTN, 0);
        }
        kbit_row_end(ui);
    }

    {
        char preview[KDOWN_MAX_PATH + KDOWN_MAX_TITLE + KDOWN_MAX_EXT + 16];
        picker_format_preview_path(st, po, preview, sizeof(preview));
        kbit_layout_t *pl = &ui->stack[ui->stack_depth - 1];
        if ((pl->bounds.y + pl->bounds.h - pl->pad) - pl->cur_y >= KBIT_FONT_H * sc) {
            kbit_rect_t pr = kbit_alloc_rect(ui, 0, KBIT_FONT_H * sc);
            draw_sel_label_in(ui, "picker_preview_lbl", pr, pl->bounds, preview, t->text_dim);
        }
    }

    kbit_panel_end(ui);
}

static void render_picker_media(kbit_ui_t *ui, const picker_opts_t *po,
                                kdown_state_t *st, char *edit_buf, size_t edit_cap,
                                int *cand_scroll_px, kdown_hit_t *hit) {
    const kbit_theme_t *t = &ui->theme;
    int sc = ui->canvas.scale;

    size_t vis_map[KDOWN_MAX_CANDIDATES];
    size_t vis_cnt = 0;
    size_t n = st->cand_count > KDOWN_MAX_CANDIDATES ? KDOWN_MAX_CANDIDATES : st->cand_count;
    for (size_t i = 0; i < n; i++) {
        if (ui_cand_matches_filter(&st->cands[i], st->cand_filter)) {
            vis_map[vis_cnt++] = i;
        }
    }
    size_t sel_cnt = kdown_state_selected_cand_count(st);

    kbit_body_begin(ui, "body", BOT_BAR_H, 0, 0);
    kbit_layout_t *bl = &ui->stack[ui->stack_depth - 1];
    if (bl->bounds.h < (PICKER_HDR_H + PICKER_ACT_H) * sc) {
        kbit_body_end(ui);
        return;
    }

    kbit_row_begin(ui, "picker_hdr_row", PICKER_HDR_H, 8);
    draw_bar_strip(ui, true, false);
    kbit_layout_t *hl = &ui->stack[ui->stack_depth - 1];
    hl->cur_x += PAD_X * sc;
    kbit_label(ui, "picker_hdr_title",
               (st->cand_count > 1) ? "Videos" : (po->pinfo.audio_only ? "Audio" : "Video"),
               t->text_pri);

    char cnt_lbl[48];
    if (st->cand_count > 1) {
        if (st->cand_filter[0]) {
            snprintf(cnt_lbl, sizeof(cnt_lbl), "%zu shown \xC2\xB7 %zu/%zu sel",
                     vis_cnt, sel_cnt, st->cand_count);
        } else {
            snprintf(cnt_lbl, sizeof(cnt_lbl), "%zu/%zu selected", sel_cnt, st->cand_count);
        }
    } else {
        snprintf(cnt_lbl, sizeof(cnt_lbl), "%s", po->pinfo.audio_only ? "1 audio" : "1 video");
    }
    (void)kbit_badge(ui, "picker_count_badge", cnt_lbl,
                     sel_cnt > 0 ? t->green : t->amber,
                     sel_cnt > 0 ? t->green_bg : t->amber_bg,
                     sel_cnt > 0 ? t->green_bdr : t->amber_bdr, false);

    if (st->cand_count > 1 && hl->bounds.w >= 620 * sc) {
        int all_w = kbit_measure_button_w(ui, "All");
        int none_w = kbit_measure_button_w(ui, "None");
        int tail_w = all_w + none_w + 16 * sc + PAD_X * sc;
        int filter_w_log = (hl->bounds.w / sc >= 760) ? 156 : 112;
        int filter_px = filter_w_log * sc + 8 * sc;
        int rem = (hl->bounds.x + hl->bounds.w) - hl->cur_x - tail_w;
        if (rem > filter_px) {
            kbit_spacer_flex(ui, filter_px + tail_w);
            kbit_text_input_opts_t fopts;
            memset(&fopts, 0, sizeof(fopts));
            fopts.placeholder = "Filter (/)";
            fopts.auto_focus = (st->edit_target == EDIT_PICKER_FILTER);
            const char *prev_f = kbit_ui_focused_id(ui);
            bool was_f = (prev_f && strcmp(prev_f, "cand_filter") == 0);
            if (kbit_text_input_ex(ui, "cand_filter", st->cand_filter,
                                   sizeof(st->cand_filter), filter_w_log, &fopts)) {
                ui->wants_redraw = true;
            }
            const kbit_node_t *fn = kbit_ui_find_node(ui, "cand_filter");
            if (fn && ui->mouse_pressed && kbit_rect_contains(fn->rect, ui->mouse_x, ui->mouse_y)) {
                record_hit(hit, HIT_EDIT_ACTIVE, 1);
            } else if (was_f && strcmp(kbit_ui_focused_id(ui), "cand_filter") != 0 &&
                       st->edit_target == EDIT_PICKER_FILTER) {
                record_hit(hit, HIT_EDIT_CANCEL, 1);
            }
        } else {
            kbit_spacer_flex(ui, tail_w);
        }
        if (kbit_button(ui, "btn_select_all", "All",
                        sel_cnt < st->cand_count ? KBIT_BTN_NORMAL : KBIT_BTN_DISABLED)) {
            record_hit(hit, HIT_SELECT_ALL_BTN, 0);
        }
        if (kbit_button(ui, "btn_select_none", "None",
                        sel_cnt > 0 ? KBIT_BTN_NORMAL : KBIT_BTN_DISABLED)) {
            record_hit(hit, HIT_SELECT_NONE_BTN, 0);
        }
    }
    kbit_row_end(ui);

    int mid_h = bl->bounds.h - (PICKER_HDR_H + PICKER_ACT_H) * sc;
    kbit_panel_begin(ui, "picker_body", 0, mid_h, 0, 0, t->bg, t->bg);
    if (mid_h >= 180 * sc && bl->bounds.w >= 340 * sc) {
        if (bl->bounds.w >= 680 * sc && mid_h >= 240 * sc) {
            if (st->picker_split_ratio < 0.32f || st->picker_split_ratio > 0.62f) {
                st->picker_split_ratio = (st->cand_count == 1) ? 0.38f : 0.41f;
            }
            kbit_split_begin_drag(ui, "picker_split", false, &st->picker_split_ratio,
                                  0.32f, 0.60f, 6);
            if (st->cand_count == 1) {
                picker_render_single_card(ui, st, hit);
            } else {
                kbit_panel_begin(ui, "picker_left", 0, 0, 0, 0, t->bg, t->hairline);
                picker_render_cand_list(ui, st, vis_map, vis_cnt, cand_scroll_px, hit);
                kbit_panel_end(ui);
            }
            kbit_split_next(ui);
            picker_render_inspector(ui, po, st, edit_buf, edit_cap, hit);
            kbit_split_end(ui);
        } else {
            int list_h = mid_h / 3;
            if (list_h < 64 * sc) list_h = 64 * sc;
            kbit_panel_begin(ui, "picker_left", 0, list_h, 0, 0, t->bg, t->hairline);
            picker_render_cand_list(ui, st, vis_map, vis_cnt, cand_scroll_px, hit);
            kbit_panel_end(ui);
            picker_render_inspector(ui, po, st, edit_buf, edit_cap, hit);
        }
    }
    kbit_panel_end(ui);

    char dl_lbl[32];
    if (sel_cnt > 1) snprintf(dl_lbl, sizeof(dl_lbl), "Download (%zu)", sel_cnt);
    else snprintf(dl_lbl, sizeof(dl_lbl), "Download");

    char summary[160];
    kdown_dl_opts_summary_eff(po->active_q, &po->peff, summary, sizeof(summary));
    bool is_audio_footer = (po->active_q == QUAL_AUDIO || po->pinfo.audio_only);
    uint64_t total_b = is_audio_footer ? 0 : picker_selected_size_bytes(st);
    char size_buf[32];
    format_bytes_human(total_b, size_buf, sizeof(size_buf));
    char info[240];
    if (size_buf[0]) {
        snprintf(info, sizeof(info), "%zu sel \xC2\xB7 %s \xC2\xB7 ~%s",
                 sel_cnt, summary, size_buf);
    } else {
        snprintf(info, sizeof(info), "%zu sel \xC2\xB7 %s", sel_cnt, summary);
    }
    render_picker_footer(ui, info, dl_lbl, sel_cnt > 0, hit);
    kbit_body_end(ui);
}

static bool settings_row_is_editing(const kdown_state_t *st, size_t row, size_t ext_cnt) {
    if (st->edit_target == EDIT_SET_PROXY_URL && row == SET_ROW_PRIV_PROXY_URL) return true;
    if (st->edit_target == EDIT_SET_DOH_URL && row == SET_ROW_PRIV_DOH_URL) return true;
    if (st->edit_target == EDIT_SET_CAT_DIR &&
        row >= (size_t)SET_ROW_CAT_BASE && row < (size_t)SET_ROW_EXT_BASE &&
        st->edit_index == (int)(row - (size_t)SET_ROW_CAT_BASE)) return true;
    if (st->edit_target == EDIT_SET_EXT_DIR &&
        row >= (size_t)SET_ROW_EXT_BASE && row < (size_t)SET_ROW_EXT_BASE + ext_cnt &&
        st->edit_index == (int)(row - (size_t)SET_ROW_EXT_BASE)) return true;
    if ((st->edit_target == EDIT_SET_NEW_EXT || st->edit_target == EDIT_SET_NEW_EXT_DIR) &&
        row == (size_t)SET_ROW_EXT_BASE + ext_cnt) return true;
    return false;
}

static void render_settings(kbit_ui_t *ui, kdown_state_t *st, char *edit_buf,
                            size_t edit_cap, int *set_scroll_px, kdown_hit_t *hit) {
    kbit_canvas_t *c = &ui->canvas;
    const kbit_theme_t *t = &ui->theme;
    int sc = c->scale;

    kbit_body_begin(ui, "body", BOT_BAR_H, 0, 0);
    kbit_layout_t *bl = &ui->stack[ui->stack_depth - 1];
    if (bl->bounds.h < SETTINGS_TOP_H * sc) {
        kbit_body_end(ui);
        return;
    }

    kbit_row_begin(ui, "set_hdr_row", SETTINGS_TOP_H, 8);
    draw_bar_strip(ui, true, false);
    kbit_layout_t *hl = &ui->stack[ui->stack_depth - 1];
    hl->cur_x += PAD_X * sc;
    const char *rnote = (st->edit_target != EDIT_NONE &&
                         st->edit_target != EDIT_PICKER_NAME &&
                         st->edit_target != EDIT_PICKER_DIR)
                        ? "Enter save  Esc cancel" : "Esc back";
    int rnote_w = kbit_font_text_width(rnote, sc) + PAD_X * sc;
    int lmax = (hl->bounds.x + hl->bounds.w) - hl->cur_x - rnote_w - hl->gap;
    if (lmax > 0) {
        kbit_rect_t tr = kbit_alloc_rect(ui, lmax, SETTINGS_TOP_H * sc);
        kbit_draw_text_clipped(c, tr.x, tr.y + (tr.h - KBIT_FONT_H * sc) / 2,
                               tr.w, "Settings & Folder Rules", t->text_pri);
        kbit_spacer_flex(ui, rnote_w);
        kbit_rect_t nr = kbit_alloc_rect(ui, kbit_font_text_width(rnote, sc), SETTINGS_TOP_H * sc);
        kbit_draw_text(c, nr.x, nr.y + (nr.h - KBIT_FONT_H * sc) / 2, rnote,
                       (st->edit_target != EDIT_NONE) ? t->amber : t->text_dim);
    }
    kbit_row_end(ui);

    size_t ext_cnt = safe_ext_rule_count(st);
    int total_vrows = (int)SET_ROW_EXT_BASE + (int)ext_cnt + 1 + 3;
    int rh = SET_ROW_H * sc;
    if (*set_scroll_px == 0 && st->settings_scroll > 0) {
        *set_scroll_px = settings_vidx_for_row(st->settings_scroll, false) * rh;
    }

    bool editing_new = (st->edit_target == EDIT_SET_NEW_EXT || st->edit_target == EDIT_SET_NEW_EXT_DIR);
    int new_vidx = settings_vidx_for_row((size_t)SET_ROW_EXT_BASE + ext_cnt, true);
    int avail_h = bl->bounds.h - SETTINGS_TOP_H * sc;
    bool new_vis_guess = false;
    if (editing_new && avail_h >= rh) {
        int ny = new_vidx * rh - *set_scroll_px;
        new_vis_guess = (ny >= 0 && ny + rh <= avail_h);
    }
    int list_h = (editing_new && !new_vis_guess && avail_h >= 2 * rh) ? (avail_h - rh) : 0;

    kbit_scroll_state_t lst;
    memset(&lst, 0, sizeof(lst));
    lst.scroll_px = *set_scroll_px;
    lst.selected_idx = settings_vidx_for_row(st->settings_sel, true);
    kbit_scroll_list_begin(ui, "settings_list", &lst, total_vrows, SET_ROW_H, list_h);

    kbit_layout_t *cur_lay = &ui->stack[ui->stack_depth - 1];
    int saved_parent = cur_lay->node_idx;
    cur_lay->node_idx = lst.list_node_idx;

    int pad_x = PAD_X * sc;
    int sb_reserve = ((int64_t)total_vrows * rh > lst.list_rect.h) ? 8 * sc : 0;
    int lx = lst.list_rect.x;
    int row_w = lst.list_rect.w - sb_reserve;
    int content_r = lx + row_w - pad_x;
    int del_w = kbit_font_text_width("[x]", sc) + 8 * sc;
    int del_h = 20 * sc;
    int label_col = 180 * sc;
    if (label_col > (content_r - (lx + pad_x)) / 2) label_col = (content_r - (lx + pad_x)) / 2;
    int val_x = lx + pad_x + label_col;
    bool drew_new_ext = false;
    size_t first_vis_row = 0;
    bool got_first_vis = false;

    for (int vidx = lst.visible_first; vidx < lst.visible_last; vidx++) {
        int ry = lst.list_rect.y + vidx * rh - lst.scroll_px;
        if (ry + rh <= lst.list_rect.y || ry >= lst.list_rect.y + lst.list_rect.h) continue;

        bool is_hdr = false;
        const char *hdr_title = NULL;
        size_t row = 0;
        if (!settings_vidx_decode(vidx, ext_cnt, &is_hdr, &hdr_title, &row)) continue;

        if (is_hdr) {
            if (ry > lst.list_rect.y) {
                kbit_draw_hline(c, lx, ry, row_w, t->hairline, sc);
            }
            int hty = ry + (rh - KBIT_FONT_H * sc) / 2 + sc;
            kbit_draw_text_clipped(c, lx + pad_x, hty, content_r - (lx + pad_x),
                                   hdr_title, t->text_dim);
            kbit_draw_hline(c, lx + pad_x, ry + rh - sc, content_r - (lx + pad_x), t->hairline, sc);
            continue;
        }

        if (!got_first_vis) {
            first_vis_row = row;
            got_first_vis = true;
        }

        bool has_del = false;
        kbit_rect_t del_rect = { 0, 0, 0, 0 };
        if (row >= (size_t)SET_ROW_EXT_BASE && row < (size_t)SET_ROW_EXT_BASE + ext_cnt) {
            int dx = content_r - del_w;
            if (dx > lx + pad_x + 40 * sc) {
                has_del = true;
                del_rect = (kbit_rect_t){ dx, ry + (rh - del_h) / 2, del_w, del_h };
            }
        }

        bool editing = settings_row_is_editing(st, row, ext_cnt);
        bool selected = (row == st->settings_sel);
        bool value_selectable = !editing && (
            (row == SET_ROW_PRIV_PROXY_URL && st->settings.privacy.proxy_url[0]) ||
            (row == SET_ROW_PRIV_DOH_URL && st->settings.privacy.doh_url[0]) ||
            (row >= (size_t)SET_ROW_CAT_BASE && row < (size_t)SET_ROW_EXT_BASE + ext_cnt));

        int full_hit_w = has_del ? (del_rect.x - 4 * sc - lx) : row_w;
        int row_hit_w = value_selectable ? (val_x - 4 * sc - lx) : full_hit_w;
        if (row_hit_w < 0) row_hit_w = 0;

        bool hov = false;
        if (!editing) {
            char rid[32];
            snprintf(rid, sizeof(rid), "set_row_%zu", row);
            hov = reg_hit(ui, rid, rid, (kbit_rect_t){ lx, ry, row_hit_w, rh },
                          lst.list_rect, hit, HIT_SETTINGS_ROW, (int)row);
        }

        bool del_hov = false;
        if (has_del) {
            int ext_idx = (int)(row - (size_t)SET_ROW_EXT_BASE);
            char did[32];
            snprintf(did, sizeof(did), "set_del_%d", ext_idx);
            del_hov = reg_hit(ui, did, "[x]", del_rect, lst.list_rect,
                              hit, HIT_SETTINGS_DEL_BTN, ext_idx);
        }

        kbit_rect_t rr = { lx, ry, row_w, rh };
        if (selected) {
            kbit_draw_rect(c, rr, t->row_sel);
            kbit_draw_vline(c, lx, ry, rh, t->accent, 2 * sc);
        } else {
            if (hov) kbit_draw_rect(c, rr, t->row_hover);
            kbit_draw_hline(c, lx + pad_x, ry + rh - sc, content_r - (lx + pad_x), t->row_sep, sc);
        }

        int ty = ry + (rh - KBIT_FONT_H * sc) / 2;
        int val_r = has_del ? (del_rect.x - 10 * sc) : content_r;
        int val_w = val_r - val_x;

        if (row == (size_t)SET_ROW_EXT_BASE + ext_cnt) {
            drew_new_ext = true;
            if (editing) {
                char prompt[KDOWN_MAX_STR + 16];
                if (st->edit_target == EDIT_SET_NEW_EXT) {
                    snprintf(prompt, sizeof(prompt), "%s",
                             st->edit_prompt[0] ? st->edit_prompt : "Ext (e.g. .iso): ");
                } else if (st->new_ext_pending[0]) {
                    snprintf(prompt, sizeof(prompt), ".%s -> ", st->new_ext_pending);
                } else {
                    snprintf(prompt, sizeof(prompt), "%s",
                             st->edit_prompt[0] ? st->edit_prompt : "Folder: ");
                }
                kbit_rect_t box = { lx + pad_x, ry + 3 * sc, content_r - (lx + pad_x), rh - 6 * sc };
                if (box.y >= lst.list_rect.y && box.y + box.h <= lst.list_rect.y + lst.list_rect.h) {
                    run_text_input_in(ui, "edit_set_new_ext", box, edit_buf, edit_cap, prompt, hit);
                }
            } else {
                const char *add_lbl = "[+ Add extension rule]";
                kbit_draw_text_clipped(c, lx + pad_x, ty, content_r - (lx + pad_x), add_lbl,
                                       (selected || hov) ? t->text_pri : t->text_sec);
                int kw = kbit_font_text_width("a", sc);
                if (content_r - kw > lx + pad_x + kbit_font_text_width(add_lbl, sc) + 12 * sc) {
                    kbit_draw_text(c, content_r - kw, ty, "a", t->text_dim);
                }
            }
            continue;
        }

        char lbl_buf[64];
        const char *lbl = "";
        if (row == SET_ROW_PRIV_MODE) lbl = "Mode";
        else if (row == SET_ROW_PRIV_STRICT) lbl = "Strict fail-closed";
        else if (row == SET_ROW_PRIV_HTTPS) lbl = "HTTPS-only";
        else if (row == SET_ROW_PRIV_PROXY_URL) lbl = "Proxy URL";
        else if (row == SET_ROW_PRIV_DOH_URL) lbl = "DoH URL";
        else if (row >= (size_t)SET_ROW_CAT_BASE && row < (size_t)SET_ROW_EXT_BASE) {
            lbl = kdown_cat_label((kdown_cat_t)(row - (size_t)SET_ROW_CAT_BASE));
        } else if (row >= (size_t)SET_ROW_EXT_BASE && row < (size_t)SET_ROW_EXT_BASE + ext_cnt) {
            const kdown_ext_rule_t *rule = &st->settings.ext_rules[row - (size_t)SET_ROW_EXT_BASE];
            if (rule->ext[0] == '.') snprintf(lbl_buf, sizeof(lbl_buf), "%s", rule->ext);
            else snprintf(lbl_buf, sizeof(lbl_buf), ".%s", rule->ext);
            lbl = lbl_buf;
        }

        kbit_draw_text_clipped(c, lx + pad_x, ty, label_col - 10 * sc, lbl,
                               selected ? t->text_pri : t->text_sec);

        if (editing && val_w > 24 * sc) {
            kbit_rect_t box = { val_x, ry + 3 * sc, val_w, rh - 6 * sc };
            if (box.y >= lst.list_rect.y && box.y + box.h <= lst.list_rect.y + lst.list_rect.h) {
                char eid[32];
                snprintf(eid, sizeof(eid), "edit_set_row_%zu", row);
                run_text_input_in(ui, eid, box, edit_buf, edit_cap, NULL, hit);
            }
        } else if (val_w > 0) {
            char val_buf[KDOWN_MAX_URL + 64];
            uint32_t val_col = t->text_pri;

            if (row == SET_ROW_PRIV_MODE) {
                privacy_badge_t pb = compute_privacy_badge(t, st);
                const char *mlbl = kdown_privacy_label(st->settings.privacy.mode);
                if (st->settings.privacy.mode == PRIV_TOR ||
                    st->settings.privacy.mode == PRIV_PROXY) {
                    snprintf(val_buf, sizeof(val_buf), "%s  (%s)", mlbl,
                             st->privacy_proxy_ok ? "active" : "offline");
                } else {
                    snprintf(val_buf, sizeof(val_buf), "%s", mlbl);
                }
                val_col = pb.fg;
            } else if (row == SET_ROW_PRIV_STRICT) {
                bool on = st->settings.privacy.strict_privacy;
                snprintf(val_buf, sizeof(val_buf), "%s",
                         on ? "ON   (block downloads if proxy down)"
                            : "OFF  (allow fallback if proxy down)");
                val_col = on ? t->green : t->amber;
            } else if (row == SET_ROW_PRIV_HTTPS) {
                bool on = st->settings.privacy.https_only;
                snprintf(val_buf, sizeof(val_buf), "%s",
                         on ? "ON   (reject plaintext http://)"
                            : "OFF  (allow http://)");
                val_col = on ? t->green : t->amber;
            } else if (row == SET_ROW_PRIV_PROXY_URL) {
                if (st->settings.privacy.proxy_url[0]) {
                    snprintf(val_buf, sizeof(val_buf), "%s", st->settings.privacy.proxy_url);
                } else {
                    snprintf(val_buf, sizeof(val_buf), "(not set - e.g. socks5h://127.0.0.1:1080)");
                    val_col = t->text_dim;
                }
            } else if (row == SET_ROW_PRIV_DOH_URL) {
                if (st->settings.privacy.doh_url[0]) {
                    snprintf(val_buf, sizeof(val_buf), "%s", st->settings.privacy.doh_url);
                } else {
                    snprintf(val_buf, sizeof(val_buf), "(not set)");
                    val_col = t->text_dim;
                }
            } else if (row >= (size_t)SET_ROW_CAT_BASE && row < (size_t)SET_ROW_EXT_BASE) {
                kdown_cat_t cat = (kdown_cat_t)(row - (size_t)SET_ROW_CAT_BASE);
                const char *dir = st->settings.cat_dirs[cat][0]
                                  ? st->settings.cat_dirs[cat] : st->download_dir;
                char short_dir[KDOWN_MAX_PATH];
                shorten_home_path(dir, short_dir, sizeof(short_dir));
                snprintf(val_buf, sizeof(val_buf), "-> %s", short_dir[0] ? short_dir : "~");
                val_col = selected ? t->text_pri : t->text_sec;
            } else if (row >= (size_t)SET_ROW_EXT_BASE && row < (size_t)SET_ROW_EXT_BASE + ext_cnt) {
                const kdown_ext_rule_t *rule = &st->settings.ext_rules[row - (size_t)SET_ROW_EXT_BASE];
                char short_dir[KDOWN_MAX_PATH];
                shorten_home_path(rule->dir, short_dir, sizeof(short_dir));
                snprintf(val_buf, sizeof(val_buf), "-> %s", short_dir[0] ? short_dir : "~");
                val_col = selected ? t->text_pri : t->text_sec;
            } else {
                val_buf[0] = '\0';
            }

            if (value_selectable && val_buf[0]) {
                char vid[32];
                snprintf(vid, sizeof(vid), "set_val_%zu", row);
                draw_sel_label_in(ui, vid, (kbit_rect_t){ val_x, ry, val_w, rh },
                                  lst.list_rect, val_buf, val_col);
            } else {
                kbit_draw_text_clipped(c, val_x, ty, val_w, val_buf, val_col);
            }
        }

        if (has_del) {
            kbit_draw_rect(c, del_rect, del_hov ? t->red_bg : t->pill_bg);
            kbit_draw_rect_outline(c, del_rect, del_hov ? t->red_bdr : t->pill_bdr, sc);
            int dx = del_rect.x + (del_rect.w - kbit_font_text_width("[x]", sc)) / 2;
            int dy = del_rect.y + (del_rect.h - KBIT_FONT_H * sc) / 2;
            kbit_draw_text(c, dx, dy, "[x]", del_hov ? t->red : t->text_dim);
        }
    }

    cur_lay->node_idx = saved_parent;
    kbit_scroll_list_end(ui, &lst);

    if (!drew_new_ext && editing_new && list_h > 0) {
        kbit_row_begin(ui, "set_new_ext_bar", SET_ROW_H, 6);
        draw_bar_strip(ui, false, true);
        kbit_layout_t *nl = &ui->stack[ui->stack_depth - 1];
        nl->cur_x += pad_x;
        char prompt[KDOWN_MAX_STR + 16];
        if (st->edit_target == EDIT_SET_NEW_EXT) {
            snprintf(prompt, sizeof(prompt), "%s",
                     st->edit_prompt[0] ? st->edit_prompt : "Ext (e.g. .iso): ");
        } else {
            snprintf(prompt, sizeof(prompt), ".%s -> ",
                     st->new_ext_pending[0] ? st->new_ext_pending : "ext");
        }
        kbit_rect_t box = { nl->cur_x, nl->bounds.y + 3 * sc,
                            (nl->bounds.x + nl->bounds.w) - nl->cur_x - pad_x,
                            nl->bounds.h - 6 * sc };
        run_text_input_in(ui, "edit_set_new_ext", box, edit_buf, edit_cap, prompt, hit);
        kbit_row_end(ui);
    }

    kbit_body_end(ui);
    *set_scroll_px = lst.scroll_px;
    st->settings_scroll = (lst.scroll_px == 0) ? 0 : first_vis_row;
}

static void ui_draw_impl(kbit_ui_t *ui, kdown_state_t *st, char *edit_buf,
                         size_t edit_cap, int *dl_scroll_px,
                         int *cand_scroll_px, int *set_scroll_px,
                         kdown_hit_t *out_clicked) {
    if (out_clicked) {
        out_clicked->kind = HIT_NONE;
        out_clicked->index = -1;
    }
    if (!ui || !st || ui->canvas.w <= 0 || ui->canvas.h <= 0) return;

    picker_opts_t po;
    compute_picker_opts(st, &po);

    render_top_bar(ui, st, out_clicked);

    switch (st->mode) {
        case MODE_DOWNLOADS:
            render_downloads(ui, st, dl_scroll_px, out_clicked);
            break;
        case MODE_PROBING:
            render_probing(ui, st, out_clicked);
            break;
        case MODE_PICKER:
            if (st->picker_kind == DL_KIND_FILE) {
                render_picker_file(ui, st, edit_buf, edit_cap, out_clicked);
            } else {
                render_picker_media(ui, &po, st, edit_buf, edit_cap, cand_scroll_px, out_clicked);
            }
            break;
        case MODE_SETTINGS:
            render_settings(ui, st, edit_buf, edit_cap, set_scroll_px, out_clicked);
            break;
    }

    render_bot_bar(ui, st, &po);
}

void ui_draw(kbit_ui_t *ui, kdown_state_t *st, kdown_hit_t *out_clicked) {
    if (!ui || !st) return;
    ui_draw_impl(ui, st, st->edit_buf, sizeof(st->edit_buf),
                 &st->dl_scroll_px, &st->cand_scroll_px,
                 &st->settings_scroll_px, out_clicked);
}

void ui_render(uint32_t *px, int w, int h, int stride_px, int scale,
               const kdown_state_t *st) {
    if (!px || w <= 0 || h <= 0 || stride_px < w || !st) return;
    kdown_state_t copy = *st;
    kbit_ui_t ui;
    kbit_ui_init(&ui);
    kbit_canvas_t c = kbit_canvas_make(px, w, h, stride_px, scale);
    kbit_ui_begin(&ui, c, 0);
    ui_draw(&ui, &copy, NULL);
    kbit_ui_end(&ui);
}

kdown_hit_t ui_hit_test(int w, int h, int scale, const kdown_state_t *st,
                        int x, int y) {
    kdown_hit_t hit = { .kind = HIT_NONE, .index = -1 };
    if (w <= 0 || h <= 0 || !st || x < 0 || y < 0 || x >= w || y >= h) return hit;

    kdown_state_t copy = *st;
    kbit_ui_t ui;
    kbit_ui_init(&ui);
    kbit_ui_mouse_button(&ui, x, y, KBIT_BTN_LEFT, true);
    kbit_canvas_t c = kbit_canvas_make(NULL, w, h, w, scale);
    kbit_ui_begin(&ui, c, 0);
    ui_draw(&ui, &copy, &hit);
    kbit_ui_end(&ui);
    return hit;
}
