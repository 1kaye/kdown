#include "ui.h"
#include "ytdlp.h"

#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Base logical layout metrics (multiplied by clamped integer scale) */
#define TOP_BAR_H       32
#define BOT_BAR_H       24
#define PAD_X           14
#define DL_ROW_H        58
#define PICKER_HDR_H    36
#define PICKER_FILE_HDR_H 40
#define PICKER_ACT_H    40
#define CAND_ROW_H      KDOWN_CAND_ROW_H
#define FILE_ROW_H      36
#define SETTINGS_TOP_H  34
#define SET_HDR_H       24
#define SET_ROW_H       30
#define SET_MAX_ROWS    (SET_ROW_EXT_BASE + KDOWN_MAX_EXT_RULES + 1)

#define COL_PROG_CANCEL 0x525252u

typedef struct {
    char label[24];
    uint32_t fg;
    uint32_t bg;
    uint32_t bdr;
} privacy_badge_t;

typedef struct {
    int sc;
    int top_y;
    int pad_x;
    int top_h;
    int bot_y;
    int bot_h;
    int canvas_y;
    int canvas_h;

    kbit_rect_t privacy_rect;
    kbit_rect_t settings_btn;

    /* MODE_DOWNLOADS */
    int dl_list_y;
    int dl_list_h;
    int dl_row_h;

    /* MODE_PROBING */
    kbit_rect_t probe_cancel_btn;

    /* MODE_PICKER */
    int pick_hdr_y;
    int pick_hdr_h;
    int cand_list_y;
    int cand_list_h;
    int cand_row_h;
    kbit_rect_t picker_name_btn;
    kbit_rect_t file_name_box;
    kbit_rect_t picker_dir_btn;
    kbit_rect_t file_dir_box;
    int pick_act_y;
    int pick_act_h;
    kbit_rect_t dl_btn;
    kbit_rect_t cancel_btn;
    kdown_picker_info_t pinfo;
    kdown_effective_opts_t peff;
    kdown_quality_t active_q;

    /* MODE_SETTINGS */
    int set_top_y;
    int set_top_h;
    int set_list_y;
    int set_list_h;
    int set_hdr_h;
    int set_row_h;
} ui_layout_t;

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

static int clamp_int(int v, int lo, int hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

static bool reg_region(kbit_ui_t *ui, const char *id, const char *label,
                       kbit_rect_t r, bool text_cursor,
                       kdown_hit_t *out_hit, kdown_hit_kind_t kind, int index) {
    kbit_rect_t bounds = { 0, 0, ui->canvas.w, ui->canvas.h };
    kbit_rect_t vis = kbit_rect_intersect(r, bounds);
    if (vis.w <= 0 || vis.h <= 0) return false;

    bool clicked = false, hovered = false;
    (void)kbit_register_custom(ui, id, label ? label : "", vis, true, &clicked, &hovered);
    if (hovered && text_cursor) {
        ui->cursor = KBIT_CURSOR_TEXT;
    }
    if (clicked) {
        record_hit(out_hit, kind, index);
    }
    return hovered;
}

static bool reg_region_clipped(kbit_ui_t *ui, const char *id, const char *label,
                               kbit_rect_t r, kbit_rect_t clip_bounds,
                               bool text_cursor, kdown_hit_t *out_hit,
                               kdown_hit_kind_t kind, int index) {
    kbit_rect_t vis = kbit_rect_intersect(r, clip_bounds);
    return reg_region(ui, id, label, vis, text_cursor, out_hit, kind, index);
}

static void push_fixed_layout(kbit_ui_t *ui, kbit_rect_t box, kbit_rect_t *out_prev_clip) {
    int parent = (ui->stack_depth > 0) ? ui->stack[ui->stack_depth - 1].node_idx : -1;
    *out_prev_clip = kbit_canvas_clip(&ui->canvas, box);
    if (ui->stack_depth < KBIT_UI_MAX_STACK) {
        kbit_layout_t *lay = &ui->stack[ui->stack_depth++];
        memset(lay, 0, sizeof(*lay));
        lay->bounds = box;
        lay->clip = ui->canvas.clip;
        lay->prev_clip = *out_prev_clip;
        lay->cur_x = box.x;
        lay->cur_y = box.y;
        lay->dir = 0;
        lay->node_idx = parent;
    }
}

static void pop_fixed_layout(kbit_ui_t *ui, kbit_rect_t prev_clip) {
    if (ui->stack_depth > 1) {
        ui->stack_depth--;
    }
    kbit_canvas_unclip(&ui->canvas, prev_clip);
}

static void place_selectable_label(kbit_ui_t *ui, const char *id,
                                   kbit_rect_t box, kbit_rect_t clip_bounds,
                                   const char *text, uint32_t color) {
    if (!ui || !text || !text[0] || box.w <= 0 || box.h <= 0) return;
    int sc = ui->canvas.scale;
    int lh = KBIT_FONT_H * sc;
    int ly = box.y + (box.h - lh) / 2;
    kbit_rect_t target = { box.x, ly, box.w, lh };
    kbit_rect_t vis = kbit_rect_intersect(target, clip_bounds);
    if (vis.w <= 0 || vis.h <= 0) return;
    /* Keep node geometry inside clip_bounds so scrolled rows stay lint-clean */
    kbit_rect_t vp = { 0, 0, ui->canvas.w, ui->canvas.h };
    vis = kbit_rect_intersect(vis, vp);
    if (vis.w <= 0 || vis.h <= 0) return;
    if (vis.h < lh) {
        /* Partially clipped line: draw clipped non-interactively to avoid OOB node */
        kbit_rect_t prev = kbit_canvas_clip(&ui->canvas, clip_bounds);
        kbit_draw_text_clipped(&ui->canvas, target.x, target.y, target.w, text, color);
        kbit_canvas_unclip(&ui->canvas, prev);
        return;
    }
    kbit_rect_t prev;
    push_fixed_layout(ui, vis, &prev);
    (void)kbit_label_selectable(ui, id, text, color);
    pop_fixed_layout(ui, prev);
}

static void place_text_input(kbit_ui_t *ui, const char *id, kbit_rect_t box,
                             char *buf, size_t cap, const char *prefix,
                             const char *suffix, bool select_all,
                             kdown_hit_t *out_hit) {
    if (!ui || !id || !buf || cap < 2) return;
    int sc = ui->canvas.scale;
    int input_h = KBIT_FONT_H * sc + 8 * sc;
    if (box.w <= 8 * sc || box.h <= 0) return;

    kbit_rect_t vp = { 0, 0, ui->canvas.w, ui->canvas.h };
    kbit_rect_t vis = kbit_rect_intersect(box, vp);
    if (vis.w <= 8 * sc || vis.h <= 0) return;

    /* Center vertically when container is slightly taller than input_h */
    kbit_rect_t target = vis;
    if (target.h > input_h) {
        target.y += (target.h - input_h) / 2;
        target.h = input_h;
    } else if (target.h < input_h) {
        /* Too small vertically (e.g. tiny fuzz viewport): skip widget allocation */
        return;
    }

    const char *prev_focus = kbit_ui_focused_id(ui);
    bool was_focused = (prev_focus && strcmp(prev_focus, id) == 0);
    bool submitted = false;
    kbit_text_input_opts_t opts;
    memset(&opts, 0, sizeof(opts));
    opts.prefix = prefix;
    opts.locked_suffix = (suffix && suffix[0]) ? suffix : NULL;
    opts.select_all_on_focus = select_all;
    opts.auto_focus = true;
    opts.out_submitted = &submitted;

    kbit_rect_t prev;
    push_fixed_layout(ui, target, &prev);
    (void)kbit_text_input_ex(ui, id, buf, cap, 0, &opts);
    pop_fixed_layout(ui, prev);

    if (submitted) {
        record_hit(out_hit, HIT_EDIT_SUBMIT, 0);
    } else if (was_focused && strcmp(kbit_ui_focused_id(ui), id) != 0) {
        record_hit(out_hit, HIT_EDIT_CANCEL, 0);
    } else if (ui->mouse_pressed && kbit_rect_contains(target, ui->mouse_x, ui->mouse_y)) {
        record_hit(out_hit, HIT_EDIT_ACTIVE, 0);
    }
}

static void draw_text_centered(kbit_canvas_t *c, int y, int max_w,
                               const char *s, uint32_t rgb) {
    if (!s || max_w <= 0) return;
    int tw = kbit_font_text_width(s, c->scale);
    if (tw > max_w) tw = max_w;
    int x = (c->w - tw) / 2;
    kbit_draw_text_clipped(c, x, y, max_w, s, rgb);
}

static void place_text_centered_selectable(kbit_ui_t *ui, const char *id,
                                           int y, int max_w, const char *s,
                                           uint32_t rgb) {
    if (!ui || !s || !s[0] || max_w <= 0) return;
    int sc = ui->canvas.scale;
    int tw = kbit_font_text_width(s, sc);
    if (tw > max_w) tw = max_w;
    if (tw <= 0) tw = max_w;
    int x = (ui->canvas.w - tw) / 2;
    if (x < 0) x = 0;
    kbit_rect_t box = { x, y, tw, KBIT_FONT_H * sc };
    kbit_rect_t vp = { 0, 0, ui->canvas.w, ui->canvas.h };
    place_selectable_label(ui, id, box, vp, s, rgb);
}

static int settings_section_for_row(size_t row) {
    if (row < (size_t)SET_ROW_CAT_BASE) return 0;
    if (row < (size_t)SET_ROW_EXT_BASE) return 1;
    return 2;
}

static const char *settings_section_title(int sec) {
    if (sec == 0) return "PRIVACY";
    if (sec == 1) return "DEFAULT FOLDERS (CATEGORIES)";
    return "CUSTOM EXTENSION RULES";
}

static size_t safe_ext_rule_count(const kdown_state_t *st) {
    if (!st) return 0;
    size_t n = st->settings.ext_rule_count;
    return n > KDOWN_MAX_EXT_RULES ? KDOWN_MAX_EXT_RULES : n;
}

static void compute_layout(ui_layout_t *L, const kbit_theme_t *t, int w, int h,
                           int top_y, int scale, const kdown_state_t *st) {
    memset(L, 0, sizeof(*L));
    int sc = kbit_font_clamp_scale(scale);
    L->sc = sc;
    L->top_y = top_y;
    L->pad_x = PAD_X * sc;
    int avail_h = h - top_y;
    if (avail_h < 0) avail_h = 0;

    L->top_h = TOP_BAR_H * sc;
    L->bot_h = BOT_BAR_H * sc;
    if (L->top_h + L->bot_h > avail_h) {
        L->top_h = avail_h / 2;
        L->bot_h = avail_h - L->top_h;
    }
    L->bot_y = h - L->bot_h;
    L->canvas_y = top_y + L->top_h;
    L->canvas_h = L->bot_y - L->canvas_y;
    if (L->canvas_h < 0) L->canvas_h = 0;

    /* Top bar: Left = kdown + privacy badge, Right = [Rules/Settings] */
    int brand_w = kbit_font_text_width("kdown", sc);
    int left_end = L->pad_x + brand_w;

    privacy_badge_t pb = compute_privacy_badge(t, st);
    int badge_w = kbit_font_text_width(pb.label, sc) + 12 * sc;
    int badge_h = 22 * sc;
    if (badge_h > L->top_h - 4 * sc) badge_h = L->top_h - 4 * sc;
    if (badge_h < 1) badge_h = L->top_h;
    int badge_x = left_end + 10 * sc;
    if (badge_x + badge_w <= w - L->pad_x && badge_h > 0) {
        L->privacy_rect = (kbit_rect_t){
            badge_x, top_y + (L->top_h - badge_h) / 2, badge_w, badge_h
        };
        left_end = badge_x + badge_w;
    }

    int right_min_x = left_end + 12 * sc;
    int avail_right = w - L->pad_x - right_min_x;
    int item_h = L->top_h - 6 * sc;
    if (item_h < 1) item_h = L->top_h;
    int item_y = top_y + (L->top_h - item_h) / 2;

    if (avail_right > 0 && item_h > 0) {
        const char *set_lbl = "Rules/Settings";
        int set_w = kbit_font_text_width(set_lbl, sc) + 14 * sc;
        if (avail_right >= set_w) {
            L->settings_btn = (kbit_rect_t){ w - L->pad_x - set_w, item_y, set_w, item_h };
        }
    }

    /* MODE_DOWNLOADS */
    L->dl_list_y = L->canvas_y;
    L->dl_list_h = L->canvas_h;
    L->dl_row_h = DL_ROW_H * sc;

    /* MODE_PROBING */
    {
        int btn_w = kbit_font_text_width("Cancel", sc) + 24 * sc;
        int btn_h = 26 * sc;
        int cy = L->canvas_y + L->canvas_h / 2 + 42 * sc;
        if (btn_w <= w && cy >= L->canvas_y && cy + btn_h <= L->bot_y) {
            L->probe_cancel_btn = (kbit_rect_t){ (w - btn_w) / 2, cy, btn_w, btn_h };
        }
    }

    /* MODE_PICKER */
    bool is_file_picker = st && st->picker_kind == DL_KIND_FILE;
    L->pick_hdr_y = L->canvas_y;
    L->pick_hdr_h = (is_file_picker ? PICKER_FILE_HDR_H : PICKER_HDR_H) * sc;
    L->pick_act_h = PICKER_ACT_H * sc;
    if (L->pick_hdr_h + L->pick_act_h > L->canvas_h) {
        L->pick_hdr_h = L->canvas_h / 2;
        L->pick_act_h = L->canvas_h - L->pick_hdr_h;
    }
    L->pick_act_y = L->bot_y - L->pick_act_h;
    L->cand_row_h = CAND_ROW_H * sc;

    if (!is_file_picker) {
        bool has_ff = (!st || !st->has_ffmpeg_checked) ? true : st->has_ffmpeg;
        kdown_quality_t req_q = st ? st->quality : QUAL_BEST;
        kdown_video_fmt_t req_vfmt = st ? st->dl_opts.video_fmt : VID_FMT_AUTO;
        kdown_dl_opts_t def_opts;
        kdown_dl_opts_default(&def_opts);
        const kdown_dl_opts_t *opts_ptr = st ? &st->dl_opts : &def_opts;

        ytdlp_compute_picker_info(st, req_q, req_vfmt, has_ff, &L->pinfo);
        L->active_q = ytdlp_clamp_quality(req_q, L->pinfo.max_height, L->pinfo.audio_only);
        if (L->active_q != req_q) {
            ytdlp_compute_picker_info(st, L->active_q, req_vfmt, has_ff, &L->pinfo);
        }
        ytdlp_resolve_effective_opts(L->active_q, opts_ptr, &L->pinfo, has_ff, &L->peff);

        L->cand_list_y = L->pick_hdr_y + L->pick_hdr_h;
        L->cand_list_h = L->pick_act_y - L->cand_list_y;
        if (L->cand_list_h < 0) L->cand_list_h = 0;
    } else {
        L->cand_list_y = L->pick_hdr_y + L->pick_hdr_h;
        int row_h = FILE_ROW_H * sc;
        int label_col = 92 * sc;
        int val_x = L->pad_x + label_col;
        int bh = 24 * sc;

        /* Row 0: File name + Rename button */
        int ny = L->cand_list_y + 12 * sc;
        int nby = ny + (row_h - bh) / 2;
        if (ny + row_h <= L->pick_act_y && val_x < w - L->pad_x) {
            int btn_w = kbit_font_text_width("Rename (n)", sc) + 16 * sc;
            if (val_x + btn_w <= w - L->pad_x) {
                L->picker_name_btn = (kbit_rect_t){ w - L->pad_x - btn_w, nby, btn_w, bh };
            }
            L->file_name_box = (kbit_rect_t){ val_x, nby, w - L->pad_x - val_x, bh };
        }

        /* Row 3: Folder + Change button */
        int fy = L->cand_list_y + 12 * sc + 3 * row_h;
        int by = fy + (row_h - bh) / 2;
        if (fy + row_h <= L->pick_act_y && val_x < w - L->pad_x) {
            int btn_w = kbit_font_text_width("Change (d)", sc) + 16 * sc;
            if (val_x + btn_w <= w - L->pad_x) {
                L->picker_dir_btn = (kbit_rect_t){ w - L->pad_x - btn_w, by, btn_w, bh };
            }
            L->file_dir_box = (kbit_rect_t){ val_x, by, w - L->pad_x - val_x, bh };
        }
        L->cand_list_h = L->pick_act_y - L->cand_list_y;
        if (L->cand_list_h < 0) L->cand_list_h = 0;
    }

    /* Picker footer action buttons */
    {
        int btn_h = 26 * sc;
        if (btn_h > L->pick_act_h - 4 * sc) btn_h = L->pick_act_h - 4 * sc;
        int btn_y = L->pick_act_y + (L->pick_act_h - btn_h) / 2;
        int dl_w = kbit_font_text_width("Download", sc) + 24 * sc;
        int can_w = kbit_font_text_width("Cancel", sc) + 20 * sc;
        if (btn_h > 0 && w - L->pad_x - dl_w >= L->pad_x) {
            L->dl_btn = (kbit_rect_t){ w - L->pad_x - dl_w, btn_y, dl_w, btn_h };
            if (L->dl_btn.x - 8 * sc - can_w >= L->pad_x) {
                L->cancel_btn = (kbit_rect_t){ L->dl_btn.x - 8 * sc - can_w, btn_y, can_w, btn_h };
            }
        }
    }

    /* MODE_SETTINGS */
    L->set_top_y = L->canvas_y;
    L->set_top_h = SETTINGS_TOP_H * sc;
    if (L->set_top_h > L->canvas_h) L->set_top_h = L->canvas_h;
    L->set_list_y = L->set_top_y + L->set_top_h;
    L->set_list_h = L->bot_y - L->set_list_y;
    if (L->set_list_h < 0) L->set_list_h = 0;
    L->set_hdr_h = SET_HDR_H * sc;
    L->set_row_h = SET_ROW_H * sc;
}

int ui_visible_rows(int h, int scale, kdown_mode_t mode) {
    kbit_theme_t t = kbit_theme_default();
    ui_layout_t L;
    compute_layout(&L, &t, 800, h, 0, scale, NULL);
    if (mode == MODE_PICKER) {
        return (L.cand_row_h > 0 && L.cand_list_h > 0) ? (L.cand_list_h / L.cand_row_h) : 0;
    }
    if (mode == MODE_DOWNLOADS) {
        return (L.dl_row_h > 0 && L.dl_list_h > 0) ? (L.dl_list_h / L.dl_row_h) : 0;
    }
    if (mode == MODE_SETTINGS) {
        if (L.set_row_h <= 0 || L.set_list_h <= 0) return 0;
        int avail = L.set_list_h - 3 * L.set_hdr_h;
        if (avail < L.set_row_h) {
            return (L.set_list_h >= L.set_hdr_h + L.set_row_h) ? 1 : 0;
        }
        return avail / L.set_row_h;
    }
    return 0;
}

static void draw_pill_btn(kbit_canvas_t *c, const kbit_theme_t *t, kbit_rect_t r,
                          const char *label, bool active, bool hovered, bool disabled) {
    if (r.w <= 0 || r.h <= 0) return;
    int sc = c->scale;
    uint32_t bg, fg;
    if (disabled) {
        bg = t->btn_dis_bg;
        fg = t->btn_dis_fg;
    } else if (active) {
        bg = hovered ? t->accent : t->pill_act_bg;
        fg = t->pill_act_fg;
    } else {
        bg = hovered ? t->pill_hover : t->pill_bg;
        fg = hovered ? t->text_pri : t->text_sec;
    }
    kbit_draw_rect(c, r, bg);
    if (!active || disabled) {
        kbit_draw_rect_outline(c, r, t->pill_bdr, sc);
    }
    int tx = r.x + (r.w - kbit_font_text_width(label, sc)) / 2;
    int ty = r.y + (r.h - KBIT_FONT_H * sc) / 2;
    kbit_draw_text_clipped(c, tx < r.x ? r.x : tx, ty, r.w, label, fg);
}

static void render_top_bar(kbit_ui_t *ui, const ui_layout_t *L,
                           const kdown_state_t *st, kdown_hit_t *hit) {
    kbit_canvas_t *c = &ui->canvas;
    const kbit_theme_t *t = &ui->theme;
    int sc = c->scale;

    kbit_draw_rect(c, (kbit_rect_t){ 0, L->top_y, c->w, L->top_h }, t->bar_bg);
    kbit_draw_hline(c, 0, L->top_y + L->top_h - sc, c->w, t->hairline, sc);

    int ty = L->top_y + (L->top_h - KBIT_FONT_H * sc) / 2;
    kbit_draw_text(c, L->pad_x, ty, "kdown", t->text_pri);

    /* Clickable semantic privacy badge */
    if (L->privacy_rect.w > 0 && L->privacy_rect.h > 0) {
        privacy_badge_t pb = compute_privacy_badge(t, st);
        bool hov = reg_region(ui, "privacy_badge", pb.label, L->privacy_rect, false,
                              hit, HIT_PRIVACY_BADGE, 0);
        kbit_rect_t r = L->privacy_rect;
        kbit_draw_rect(c, r, hov ? t->hover_bg : pb.bg);
        kbit_draw_rect_outline(c, r, hov ? pb.fg : pb.bdr, sc);
        int tx = r.x + (r.w - kbit_font_text_width(pb.label, sc)) / 2;
        int bty = r.y + (r.h - KBIT_FONT_H * sc) / 2;
        kbit_draw_text(c, tx, bty, pb.label, pb.fg);
    }

    /* [Rules/Settings] button */
    if (L->settings_btn.w > 0 && L->settings_btn.h > 0) {
        bool hov = reg_region(ui, "btn_settings", "Rules/Settings", L->settings_btn, false,
                              hit, HIT_SETTINGS_BTN, 0);
        draw_pill_btn(c, t, L->settings_btn, "Rules/Settings",
                      st->mode == MODE_SETTINGS, hov, false);
    }
}

static void render_bot_bar(kbit_ui_t *ui, const ui_layout_t *L, const kdown_state_t *st) {
    kbit_canvas_t *c = &ui->canvas;
    const kbit_theme_t *t = &ui->theme;
    int sc = c->scale;

    kbit_draw_rect(c, (kbit_rect_t){ 0, L->bot_y, c->w, L->bot_h }, t->bar_bg);
    kbit_draw_hline(c, 0, L->bot_y, c->w, t->hairline, sc);

    int ty = L->bot_y + (L->bot_h - KBIT_FONT_H * sc) / 2;
    int max_w = c->w - 2 * L->pad_x;

    if (st->status_msg[0]) {
        kbit_draw_text_clipped(c, L->pad_x, ty, max_w, st->status_msg, t->text_pri);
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
                if (ytdlp_quality_available((kdown_quality_t)i, L->pinfo.max_height, L->pinfo.audio_only)) {
                    avail_q++;
                }
            }
            if (avail_q < 1) avail_q = 1;
            if (st->cand_count > 1) {
                if (L->active_q == QUAL_AUDIO || L->pinfo.audio_only) {
                    snprintf(hint_buf, sizeof(hint_buf),
                             "/ filter  Space check  a all  v mode  f fmt  n name  d dir  Enter dl");
                } else {
                    snprintf(hint_buf, sizeof(hint_buf),
                             "/ filter  Space check  a all  1-%d qual  f fmt  n name  d dir  Enter dl",
                             avail_q);
                }
            } else if (L->active_q == QUAL_AUDIO || L->pinfo.audio_only) {
                snprintf(hint_buf, sizeof(hint_buf),
                         "v mode  f fmt  m meta  t thumb  n rename  d dir  Enter dl");
            } else if (L->pinfo.can_subs && L->pinfo.sub_lang_count > 1) {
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
    kbit_draw_text_clipped(c, L->pad_x, ty, max_w, hint, t->text_dim);
}

static void render_downloads(kbit_ui_t *ui, const ui_layout_t *L,
                             kdown_state_t *st, int *dl_scroll_px,
                             kdown_hit_t *hit) {
    kbit_canvas_t *c = &ui->canvas;
    const kbit_theme_t *t = &ui->theme;
    int sc = c->scale;

    if (st->dl_count == 0) {
        int mid_y = L->dl_list_y + L->dl_list_h / 2;
        int max_w = c->w - 2 * L->pad_x;
        draw_text_centered(c, mid_y - 38 * sc, max_w, "kdown", t->text_pri);
        draw_text_centered(c, mid_y - 10 * sc, max_w,
                           "Super+Alt+D in Firefox (video) \xC2\xB7 right-click link (file)",
                           t->text_sec);
        draw_text_centered(c, mid_y + 14 * sc, max_w,
                           "Ctrl+V (paste) \xC2\xB7 s (rules, folders & privacy)",
                           t->text_dim);
        *dl_scroll_px = 0;
        st->dl_scroll = 0;
        return;
    }

    if (L->dl_list_h <= 0 || c->w <= 0) return;

    kbit_rect_t list_box = { 0, L->dl_list_y, c->w, L->dl_list_h };
    kbit_rect_t prev_clip;
    push_fixed_layout(ui, list_box, &prev_clip);

    kbit_scroll_state_t lst;
    memset(&lst, 0, sizeof(lst));
    lst.scroll_px = *dl_scroll_px;
    lst.selected_idx = (int)st->dl_sel;
    kbit_scroll_list_begin(ui, "dl_list", &lst, (int)st->dl_count, DL_ROW_H, L->dl_list_h);

    /* Make list items children of dl_list so lint ignores intentional nesting */
    kbit_layout_t *cur_lay = &ui->stack[ui->stack_depth - 1];
    int saved_parent = cur_lay->node_idx;
    cur_lay->node_idx = lst.list_node_idx;

    int vis = L->dl_row_h > 0 ? (L->dl_list_h / L->dl_row_h) : 0;
    if (vis < 1) vis = 1;
    int sb_reserve = (st->dl_count > (size_t)vis ||
                      (int64_t)st->dl_count * L->dl_row_h > L->dl_list_h) ? 8 * sc : 0;
    int content_r = c->w - L->pad_x - sb_reserve;

    for (int idx = lst.visible_first; idx < lst.visible_last; idx++) {
        size_t i = (size_t)idx;
        int ry = lst.list_rect.y + idx * L->dl_row_h - lst.scroll_px;
        int rh = L->dl_row_h;
        if (ry + rh <= lst.list_rect.y || ry >= lst.list_rect.y + lst.list_rect.h) continue;

        const kdown_dl_t *dl = &st->dls[i];
        bool selected = (i == st->dl_sel);
        kbit_rect_t row_r = { 0, ry, c->w - sb_reserve, rh };
        int y2 = ry + 39 * sc;
        kbit_rect_t row_hit_r = { 0, ry, c->w - sb_reserve, (y2 - ry) > 0 ? (y2 - ry - sc) : rh };

        char id[32];
        snprintf(id, sizeof(id), "dl_row_%zu", i);
        const char *title = dl->title[0] ? dl->title :
                            (dl->filename[0] ? dl->filename :
                            (dl->url[0] ? dl->url : "Untitled"));

        bool hov = reg_region_clipped(ui, id, title, row_hit_r, lst.list_rect,
                                      false, hit, HIT_DL_ROW, (int)i);

        if (selected) {
            kbit_draw_rect(c, row_r, t->row_sel);
            kbit_draw_vline(c, 0, ry, rh, t->accent, 2 * sc);
        } else {
            if (hov) kbit_draw_rect(c, row_r, t->row_hover);
            kbit_draw_hline(c, L->pad_x, ry + rh - sc, content_r - L->pad_x, t->row_sep, sc);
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
        int status_w = kbit_font_text_width(status_buf, sc);
        int status_x = content_r - status_w;
        if (status_x < L->pad_x) status_x = L->pad_x;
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
        int title_max_w = left_limit - L->pad_x - badge_w - 8 * sc;
        if (title_max_w > 0) {
            int tx_end = kbit_draw_text_clipped(c, L->pad_x, y1, title_max_w, title, t->text_pri);
            kbit_draw_text(c, tx_end + 8 * sc, y1, badge, t->text_sec);
        } else if (left_limit > L->pad_x) {
            kbit_draw_text_clipped(c, L->pad_x, y1, left_limit - L->pad_x, title, t->text_pri);
        }

        /* Pixel-sharp 6px progress bar */
        int bar_y = ry + 29 * sc;
        int bar_h = 6 * sc;
        int bar_w = content_r - L->pad_x;
        if (bar_w > 0 && bar_y + bar_h <= ry + rh) {
            kbit_draw_progress(c, (kbit_rect_t){ L->pad_x, bar_y, bar_w, bar_h },
                               pct / 100.0f, t->track_bg, fill_col);
        }

        /* Line 2: selectable destination path / error + size */
        if (y2 + KBIT_FONT_H * sc <= ry + rh + 2 * sc) {
            int size_w = dl->size_str[0] ? kbit_font_text_width(dl->size_str, sc) : 0;
            int meta_max = content_r - L->pad_x;
            if (size_w > 0 && size_w + 12 * sc < meta_max) {
                kbit_draw_text(c, content_r - size_w, y2, dl->size_str, t->text_dim);
                meta_max -= (size_w + 12 * sc);
            }
            if (meta_max > 0) {
                char mid[32];
                snprintf(mid, sizeof(mid), "dl_meta_%zu", i);
                kbit_rect_t mbox = { L->pad_x, y2, meta_max, KBIT_FONT_H * sc };
                if (dl->status == DL_ERROR && dl->err_msg[0]) {
                    char err_line[KDOWN_MAX_TITLE + 16];
                    if (strncmp(dl->err_msg, "Error:", 6) == 0) {
                        snprintf(err_line, sizeof(err_line), "%s", dl->err_msg);
                    } else {
                        snprintf(err_line, sizeof(err_line), "Error: %s", dl->err_msg);
                    }
                    place_selectable_label(ui, mid, mbox, lst.list_rect, err_line, t->prog_err);
                } else if (dl->dest_dir[0]) {
                    char short_dest[KDOWN_MAX_PATH];
                    char meta_line[KDOWN_MAX_PATH + KDOWN_MAX_RULE_LABEL + 16];
                    shorten_home_path(dl->dest_dir, short_dest, sizeof(short_dest));
                    if (dl->rule_label[0]) {
                        snprintf(meta_line, sizeof(meta_line), "-> %s  [%s]", short_dest, dl->rule_label);
                    } else {
                        snprintf(meta_line, sizeof(meta_line), "-> %s", short_dest);
                    }
                    place_selectable_label(ui, mid, mbox, lst.list_rect, meta_line, t->text_dim);
                } else if (dl->filename[0]) {
                    place_selectable_label(ui, mid, mbox, lst.list_rect, dl->filename, t->text_dim);
                }
            }
        }
    }

    cur_lay->node_idx = saved_parent;
    kbit_scroll_list_end(ui, &lst);
    pop_fixed_layout(ui, prev_clip);

    *dl_scroll_px = lst.scroll_px;
    st->dl_scroll = (L->dl_row_h > 0) ? (size_t)(lst.scroll_px / L->dl_row_h) : 0;
}

static void render_probing(kbit_ui_t *ui, const ui_layout_t *L,
                           const kdown_state_t *st, kdown_hit_t *hit) {
    kbit_canvas_t *c = &ui->canvas;
    const kbit_theme_t *t = &ui->theme;
    int sc = c->scale;
    int mid_y = L->canvas_y + L->canvas_h / 2;
    int max_w = c->w - 4 * L->pad_x;
    if (max_w < 0) max_w = c->w;

    if (st->tor_starting && !st->probe_err[0]) {
        char hdr[64];
        snprintf(hdr, sizeof(hdr), "Starting Tor (%d%%)...", st->tor_bootstrap_pct);
        draw_text_centered(c, mid_y - 44 * sc, max_w, hdr, t->amber);
    } else {
        draw_text_centered(c, mid_y - 44 * sc, max_w, "Fetching videos...", t->text_pri);
    }
    if (st->probe_url[0]) {
        place_text_centered_selectable(ui, "probe_url", mid_y - 16 * sc,
                                       max_w, st->probe_url, t->text_sec);
    }
    if (st->probe_err[0]) {
        place_text_centered_selectable(ui, "probe_err", mid_y + 8 * sc,
                                       max_w, st->probe_err, t->prog_err);
    } else {
        draw_text_centered(c, mid_y + 8 * sc, max_w, "Esc to cancel", t->text_dim);
    }

    if (L->probe_cancel_btn.w > 0 && L->probe_cancel_btn.h > 0) {
        bool hov = reg_region(ui, "btn_cancel", "Cancel", L->probe_cancel_btn, false,
                              hit, HIT_CANCEL_BTN, 0);
        draw_pill_btn(c, t, L->probe_cancel_btn, "Cancel", false, hov, false);
    }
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

static void render_picker_footer(kbit_ui_t *ui, const ui_layout_t *L,
                                 const kdown_state_t *st, const char *left_info,
                                 bool dl_enabled, kdown_hit_t *hit) {
    (void)st;
    kbit_canvas_t *c = &ui->canvas;
    const kbit_theme_t *t = &ui->theme;
    int sc = c->scale;

    kbit_draw_rect(c, (kbit_rect_t){ 0, L->pick_act_y, c->w, L->pick_act_h }, t->sub_bg);
    kbit_draw_hline(c, 0, L->pick_act_y, c->w, t->hairline, sc);

    int aty = L->pick_act_y + (L->pick_act_h - KBIT_FONT_H * sc) / 2;
    int right_edge = L->cancel_btn.w > 0 ? L->cancel_btn.x :
                     (L->dl_btn.w > 0 ? L->dl_btn.x : c->w - L->pad_x);
    int info_max = right_edge - L->pad_x - 10 * sc;
    if (info_max > 0 && left_info && left_info[0]) {
        kbit_draw_text_clipped(c, L->pad_x, aty, info_max, left_info, t->text_sec);
    }

    if (L->cancel_btn.w > 0 && L->cancel_btn.h > 0) {
        bool hov = reg_region(ui, "btn_cancel", "Cancel", L->cancel_btn, false,
                              hit, HIT_CANCEL_BTN, 0);
        draw_pill_btn(c, t, L->cancel_btn, "Cancel", false, hov, false);
    }
    if (L->dl_btn.w > 0 && L->dl_btn.h > 0) {
        bool hov = reg_region(ui, "btn_download", "Download", L->dl_btn, false,
                              hit, HIT_DOWNLOAD_BTN, 0);
        draw_pill_btn(c, t, L->dl_btn, "Download", dl_enabled, hov, !dl_enabled);
    }
}

static void render_picker_file(kbit_ui_t *ui, const ui_layout_t *L,
                               const kdown_state_t *st, char *edit_buf,
                               size_t edit_cap, kdown_hit_t *hit) {
    kbit_canvas_t *c = &ui->canvas;
    const kbit_theme_t *t = &ui->theme;
    int sc = c->scale;
    kbit_rect_t vp = { 0, L->cand_list_y, c->w, L->cand_list_h };

    kbit_draw_rect(c, (kbit_rect_t){ 0, L->pick_hdr_y, c->w, L->pick_hdr_h }, t->sub_bg);
    kbit_draw_hline(c, 0, L->pick_hdr_y + L->pick_hdr_h - sc, c->w, t->hairline, sc);

    int hty = L->pick_hdr_y + (L->pick_hdr_h - KBIT_FONT_H * sc) / 2;
    const char *file_tag = "[FILE]";
    int tag_w = kbit_font_text_width(file_tag, sc);
    int hdr_max = c->w - 2 * L->pad_x - tag_w - 12 * sc;
    if (hdr_max > 0) {
        kbit_draw_text_clipped(c, L->pad_x, hty, hdr_max, "Confirm file download", t->text_pri);
        kbit_draw_text(c, c->w - L->pad_x - tag_w, hty, file_tag, t->text_sec);
    } else {
        kbit_draw_text_clipped(c, L->pad_x, hty, c->w - 2 * L->pad_x,
                               "Confirm file download", t->text_pri);
    }

    const kdown_candidate_t *cand = (st->cand_count > 0) ? &st->cands[0] : NULL;
    int row_h = FILE_ROW_H * sc;
    int y = L->cand_list_y + 12 * sc;
    int label_col = 92 * sc;
    int val_x = L->pad_x + label_col;
    int content_r = c->w - L->pad_x;
    int val_max = content_r - val_x;

    if (!cand) {
        int mid_y = L->cand_list_y + (L->cand_list_h - KBIT_FONT_H * sc) / 2;
        draw_text_centered(c, mid_y, c->w - 2 * L->pad_x, "No file selected", t->text_sec);
    } else if (val_max > 0) {
        const char *fname = cand->filename[0] ? cand->filename :
                            (cand->title[0] ? cand->title : cand->url);
        const char *rl = cand->rule_label[0] ? cand->rule_label : "Default";

        /* Row 0: Editable filename + Rename button */
        if (y + row_h <= L->pick_act_y) {
            int ty = y + (row_h - KBIT_FONT_H * sc) / 2;
            kbit_draw_text(c, L->pad_x, ty, "File", t->text_dim);
            if (st->edit_target == EDIT_PICKER_NAME) {
                place_text_input(ui, "edit_picker_name", L->file_name_box,
                                 edit_buf, edit_cap, NULL, st->edit_suffix, true, hit);
            } else {
                int name_max = val_max;
                if (L->picker_name_btn.w > 0) {
                    name_max = L->picker_name_btn.x - val_x - 10 * sc;
                    bool hov = reg_region(ui, "btn_picker_name", "Rename (n)",
                                          L->picker_name_btn, false, hit, HIT_PICKER_NAME_BTN, 0);
                    draw_pill_btn(c, t, L->picker_name_btn, "Rename (n)", false, hov, false);
                }
                if (name_max > 0) {
                    place_selectable_label(ui, "file_name",
                                           (kbit_rect_t){ val_x, y, name_max, row_h },
                                           vp, fname, t->text_pri);
                }
            }
            kbit_draw_hline(c, L->pad_x, y + row_h - sc, content_r - L->pad_x, t->row_sep, sc);
        }
        y += row_h;

        /* Rows 1..2: Selectable URL, Rule */
        const char *labels[2] = { "URL", "Rule" };
        const char *ids[2]    = { "file_url", "file_rule" };
        const char *vals[2]   = { cand->url, rl };
        for (int r = 0; r < 2; r++) {
            if (y + row_h <= L->pick_act_y) {
                int ty = y + (row_h - KBIT_FONT_H * sc) / 2;
                kbit_draw_text(c, L->pad_x, ty, labels[r], t->text_dim);
                place_selectable_label(ui, ids[r],
                                       (kbit_rect_t){ val_x, y, val_max, row_h },
                                       vp, vals[r], t->text_sec);
                kbit_draw_hline(c, L->pad_x, y + row_h - sc, content_r - L->pad_x, t->row_sep, sc);
            }
            y += row_h;
        }

        /* Row 3: Resolved destination folder + override button */
        if (y + row_h <= L->pick_act_y) {
            int ty = y + (row_h - KBIT_FONT_H * sc) / 2;
            kbit_draw_text(c, L->pad_x, ty, "Folder", t->text_dim);
            if (st->edit_target == EDIT_PICKER_DIR) {
                place_text_input(ui, "edit_picker_dir", L->file_dir_box,
                                 edit_buf, edit_cap, NULL, NULL, false, hit);
            } else {
                char short_dir[KDOWN_MAX_PATH];
                char dest_line[KDOWN_MAX_PATH + 8];
                shorten_home_path(picker_resolved_dir(st), short_dir, sizeof(short_dir));
                snprintf(dest_line, sizeof(dest_line), "-> %s", short_dir);
                int path_max = val_max;
                if (L->picker_dir_btn.w > 0) {
                    path_max = L->picker_dir_btn.x - val_x - 10 * sc;
                    bool hov = reg_region(ui, "btn_picker_dir", "Change (d)",
                                          L->picker_dir_btn, false, hit, HIT_PICKER_DIR_BTN, 0);
                    draw_pill_btn(c, t, L->picker_dir_btn, "Change (d)", false, hov, false);
                }
                if (path_max > 0) {
                    place_selectable_label(ui, "file_folder",
                                           (kbit_rect_t){ val_x, y, path_max, row_h },
                                           vp, dest_line, t->text_pri);
                }
            }
            kbit_draw_hline(c, L->pad_x, y + row_h - sc, content_r - L->pad_x, t->row_sep, sc);
        }
        y += row_h;

        /* Row 4: Privacy status */
        if (y + row_h <= L->pick_act_y) {
            int ty = y + (row_h - KBIT_FONT_H * sc) / 2;
            kbit_draw_text(c, L->pad_x, ty, "Privacy", t->text_dim);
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
            place_selectable_label(ui, "file_privacy",
                                   (kbit_rect_t){ val_x, y, val_max, row_h },
                                   vp, priv_line, pb.fg);
        }
    }

    char short_dir[KDOWN_MAX_PATH];
    char info[KDOWN_MAX_PATH + 16];
    shorten_home_path(picker_resolved_dir(st), short_dir, sizeof(short_dir));
    snprintf(info, sizeof(info), "-> %s", short_dir);
    render_picker_footer(ui, L, st, info, st->cand_count > 0, hit);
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

static int draw_micro_badge(kbit_canvas_t *c, int x, int y, int max_x,
                            const char *text, uint32_t fg, uint32_t bg, uint32_t bdr) {
    if (!text || !text[0] || x >= max_x) return x;
    int sc = c->scale;
    int pad = 4 * sc;
    int tw = kbit_font_text_width(text, sc);
    int bw = tw + 2 * pad;
    int bh = KBIT_FONT_H * sc + 2 * sc;
    if (x + bw > max_x) return x;
    kbit_rect_t r = { x, y, bw, bh };
    kbit_draw_rect(c, r, bg);
    kbit_draw_rect_outline(c, r, bdr, sc);
    kbit_draw_text(c, x + pad, y + sc, text, fg);
    return x + bw + 4 * sc;
}

static void picker_form_label(kbit_ui_t *ui, const char *text,
                              int w_log, int h_log, uint32_t color) {
    int sc = ui->canvas.scale;
    kbit_rect_t r = kbit_alloc_rect(ui, w_log * sc, h_log * sc);
    if (r.w <= 0 || r.h <= 0 || !text) return;
    int ty = r.y + (r.h - KBIT_FONT_H * sc) / 2;
    kbit_draw_text_clipped(&ui->canvas, r.x, ty, r.w, text, color);
}

static bool picker_inline_pill(kbit_ui_t *ui, const char *id, const char *label,
                               bool active, bool disabled, const char *tooltip) {
    kbit_btn_style_t st = disabled ? KBIT_BTN_DISABLED
                        : (active ? KBIT_BTN_ACTIVE : KBIT_BTN_NORMAL);
    bool clicked = kbit_button(ui, id, label, st);
    if (tooltip && tooltip[0]) {
        const kbit_node_t *n = kbit_ui_find_node(ui, id);
        if (n) kbit_tooltip(ui, n->rect, tooltip);
    }
    return disabled ? false : clicked;
}

static void picker_cand_stem_and_suffix(const kdown_candidate_t *cand,
                                        kdown_quality_t active_q,
                                        const kdown_effective_opts_t *peff,
                                        char *stem, size_t stem_cap,
                                        char *suf, size_t suf_cap) {
    if (stem && stem_cap > 0) stem[0] = '\0';
    if (suf && suf_cap > 0) suf[0] = '\0';
    if (!cand) return;

    const char *base = cand->filename[0] ? cand->filename : cand->title;
    kdown_dl_opts_t opts;
    kdown_dl_opts_default(&opts);
    if (peff) {
        opts.video_fmt = peff->video_fmt;
        opts.audio_fmt = peff->audio_fmt;
    }
    ytdlp_candidate_rename_suffix_ex(cand, active_q, &opts, suf, suf_cap);
    if (!base || !base[0]) return;

    size_t bl = strlen(base);
    size_t sl = suf ? strlen(suf) : 0;
    if (sl > 0 && bl > sl && strcasecmp(base + bl - sl, suf) == 0) {
        snprintf(stem, stem_cap, "%.*s", (int)(bl - sl), base);
    } else {
        snprintf(stem, stem_cap, "%s", base);
    }
}

static void picker_format_preview_path(const kdown_state_t *st,
                                       const ui_layout_t *L,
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
        picker_cand_stem_and_suffix(single, L->active_q, &L->peff,
                                    stem, sizeof(stem), suf, sizeof(suf));
        size_t dl = strlen(short_dir);
        const char *sep = (dl > 0 && short_dir[dl - 1] == '/') ? "" : "/";
        snprintf(out, cap, "-> %s%s%s%s",
                 short_dir, sep, stem[0] ? stem : "video", suf);
    } else if (sel_cnt > 1) {
        const char *ext = (L->active_q == QUAL_AUDIO)
            ? kdown_audio_fmt_ext(L->peff.audio_fmt)
            : kdown_video_fmt_ext(L->peff.video_fmt);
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
    if (!st) return 0;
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
        int mid_y = lay->bounds.y + (lay->bounds.h - KBIT_FONT_H * sc) / 2;
        int tw = kbit_font_text_width("No videos found", sc);
        kbit_draw_text_clipped(c, lay->bounds.x + (lay->bounds.w - tw) / 2,
                               mid_y, lay->bounds.w, "No videos found", t->text_sec);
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
    int vis_rows = row_h > 0 ? (lst.list_rect.h / row_h) : 0;
    if (vis_rows < 1) vis_rows = 1;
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

        kbit_rect_t row_r = { lx, ry, row_w, row_h };
        kbit_rect_t chk_r = { lx + pad_x - 3 * sc, ry + 5 * sc, chk_w + 6 * sc, 20 * sc };
        int body_x = chk_r.x + chk_r.w + 2 * sc;
        kbit_rect_t body_r = { body_x, ry, (lx + row_w) - body_x, row_h };

        char chkid[32], cid[32];
        snprintf(chkid, sizeof(chkid), "cand_chk_%zu", i);
        snprintf(cid, sizeof(cid), "cand_row_%zu", i);
        bool chk_hov = reg_region_clipped(ui, chkid, cand->selected ? "[x]" : "[ ]",
                                          chk_r, lst.list_rect, false, hit, HIT_CAND_CHECK, (int)i);
        bool row_hov = reg_region_clipped(ui, cid, title, body_r, lst.list_rect,
                                          false, hit, HIT_CAND_ROW, (int)i);

        if (focused) {
            kbit_draw_rect(c, row_r, t->row_sel);
            kbit_draw_vline(c, lx, ry, row_h, t->accent, 2 * sc);
        } else {
            if (row_hov || chk_hov) kbit_draw_rect(c, row_r, t->row_hover);
            kbit_draw_hline(c, lx + pad_x, ry + row_h - sc, row_w - 2 * pad_x, t->row_sep, sc);
        }

        int y1 = ry + 7 * sc;
        int y2 = ry + 26 * sc;
        int y3 = ry + 43 * sc;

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

        /* Compact 2nd line: resolution/codec/fps/size + 3rd-row micro-badges if tall */
        int detail_r = content_r;
        int bx = text_x;
        if (y3 + KBIT_FONT_H * sc <= ry + row_h + 2 * sc) {
            /* Put detail line on row 2 and micro-badges cleanly inline below/right */
            char detail[256];
            ytdlp_format_candidate_detail(cand, detail, sizeof(detail));
            if (detail[0] && text_x < detail_r) {
                kbit_draw_text_clipped(c, text_x, y2, detail_r - text_x, detail, t->text_dim);
            }
        } else {
            int badge_y = y2 - sc;
            if (cand->max_height >= 2160) {
                bx = draw_micro_badge(c, bx, badge_y, detail_r, "4K", t->accent, t->pill_bg, t->pill_bdr);
            } else if (cand->max_height >= 1440) {
                bx = draw_micro_badge(c, bx, badge_y, detail_r, "1440p", t->text_pri, t->pill_bg, t->pill_bdr);
            } else if (cand->max_height >= 1080) {
                bx = draw_micro_badge(c, bx, badge_y, detail_r, "1080p", t->text_sec, t->pill_bg, t->pill_bdr);
            } else if (cand->max_height >= 720) {
                bx = draw_micro_badge(c, bx, badge_y, detail_r, "720p", t->text_sec, t->pill_bg, t->pill_bdr);
            } else if (ytdlp_candidate_is_audio_only(cand)) {
                bx = draw_micro_badge(c, bx, badge_y, detail_r, "AUDIO", t->amber, t->amber_bg, t->amber_bdr);
            }
            if (cand->has_manual_subs) {
                char sb[32];
                if (cand->manual_total > 1) snprintf(sb, sizeof(sb), "SUB:%zu", cand->manual_total);
                else snprintf(sb, sizeof(sb), "SUB");
                bx = draw_micro_badge(c, bx, badge_y, detail_r, sb, t->green, t->green_bg, t->green_bdr);
            } else if (cand->has_auto_subs) {
                bx = draw_micro_badge(c, bx, badge_y, detail_r, "CC", t->text_sec, t->pill_bg, t->pill_bdr);
            }
            if (cand->size_str[0] && bx + kbit_font_text_width(cand->size_str, sc) + 8 * sc <= detail_r) {
                kbit_draw_text(c, bx + 2 * sc, y2, cand->size_str, t->text_dim);
                bx += kbit_font_text_width(cand->size_str, sc) + 10 * sc;
            }
            const char *stag = cand_source_tag(cand->source);
            int sw = kbit_font_text_width(stag, sc) + 8 * sc;
            if (bx + sw <= detail_r) {
                uint32_t sfg = (cand->source == CAND_SRC_YTDLP) ? t->text_sec : t->amber;
                uint32_t sbg = (cand->source == CAND_SRC_YTDLP) ? t->pill_bg : t->amber_bg;
                uint32_t sbdr = (cand->source == CAND_SRC_YTDLP) ? t->pill_bdr : t->amber_bdr;
                (void)draw_micro_badge(c, detail_r - sw, badge_y, detail_r, stag, sfg, sbg, sbdr);
            }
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
        bool hov = reg_region(ui, "cand_chk_0", clbl, cr, false, hit, HIT_CAND_CHECK, 0);
        if (hov) kbit_draw_rect(&ui->canvas, cr, t->row_hover);
        int cy = cr.y + (cr.h - KBIT_FONT_H * sc) / 2;
        const char *mark = cand->selected ? "[x]" : "[ ]";
        int cx = kbit_draw_text(&ui->canvas, cr.x + 2 * sc, cy, mark,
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
        bool hov = reg_region(ui, "cand_row_0", title, tr, false, hit, HIT_CAND_ROW, 0);
        if (hov) kbit_draw_rect(&ui->canvas, tr, t->row_hover);
        kbit_draw_text_clipped(&ui->canvas, tr.x, tr.y + (tr.h - KBIT_FONT_H * sc) / 2,
                               tr.w, title, t->text_pri);
    }

    kbit_divider(ui);

    /* Clean key-value metadata rows */
    if (cand->duration[0]) {
        (void)kbit_kv_row(ui, "kv_dur", "Duration", cand->duration, t->text_pri, false);
    }
    if (cand->format_summary[0] && strcasecmp(cand->format_summary, "NA") != 0) {
        char res[80];
        if (cand->max_height >= 2160) {
            snprintf(res, sizeof(res), "%s (4K)", cand->format_summary);
        } else {
            snprintf(res, sizeof(res), "%s", cand->format_summary);
        }
        (void)kbit_kv_row(ui, "kv_res", "Quality", res, t->text_pri, false);
    }
    {
        char stream[96];
        stream[0] = '\0';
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
        if (stream[0]) {
            (void)kbit_kv_row(ui, "kv_stream", "Stream", stream, t->text_sec, false);
        }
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
        int rem_h = (pl->bounds.y + pl->bounds.h - pl->pad) - pl->cur_y;
        if (rem_h >= 24 * sc) {
            kbit_spacer_flex(ui, 18 * sc);
            kbit_rect_t ur = kbit_alloc_rect(ui, 0, KBIT_FONT_H * sc);
            if (ur.w > 0 && ur.h > 0) {
                place_selectable_label(ui, "cand_url_0", ur, pl->bounds, cand->url, t->text_dim);
            }
        }
    }

    kbit_panel_end(ui);
}

static void picker_render_inspector(kbit_ui_t *ui, const ui_layout_t *L,
                                    kdown_state_t *st, char *edit_buf,
                                    size_t edit_cap, kdown_hit_t *hit) {
    const kbit_theme_t *t = &ui->theme;
    int sc = ui->canvas.scale;
    bool has_ff = (!st->has_ffmpeg_checked) ? true : st->has_ffmpeg;
    bool is_audio = (L->active_q == QUAL_AUDIO || L->pinfo.audio_only);
    size_t focus_idx = (st->cand_sel < st->cand_count) ? st->cand_sel : 0;
    const kdown_candidate_t *focus = (st->cand_count > 0) ? &st->cands[focus_idx] : NULL;

    kbit_panel_begin(ui, "picker_right", 0, 0, 12, 6, t->panel_bg, t->hairline);

    /* 0. Inspector header + live effective preset badge */
    {
        char live_badge[48];
        if (is_audio) {
            if (L->peff.audio_fmt != AUD_FMT_ORIG) {
                snprintf(live_badge, sizeof(live_badge), "Audio \xC2\xB7 %s",
                         kdown_audio_fmt_label(L->peff.audio_fmt));
            } else {
                snprintf(live_badge, sizeof(live_badge), "Audio");
            }
        } else {
            if (L->peff.video_fmt != VID_FMT_AUTO) {
                snprintf(live_badge, sizeof(live_badge), "%s \xC2\xB7 %s",
                         kdown_quality_label(L->active_q),
                         kdown_video_fmt_label(L->peff.video_fmt));
            } else {
                snprintf(live_badge, sizeof(live_badge), "%s",
                         kdown_quality_label(L->active_q));
            }
        }
        kbit_row_begin(ui, "insp_hdr", 20, 6);
        picker_form_label(ui, "OPTIONS", 72, 20, t->text_dim);
        int bw = kbit_measure_badge_w(ui, live_badge);
        kbit_layout_t *rl = &ui->stack[ui->stack_depth - 1];
        if (rl->cur_x + bw <= rl->bounds.x + rl->bounds.w) {
            kbit_spacer_flex(ui, bw);
            (void)kbit_badge(ui, "picker_summary_badge", live_badge,
                             t->text_pri, t->pill_bg, t->pill_bdr, false);
        }
        kbit_row_end(ui);
    }

    /* 1. Filename / Title (always visible interactive kbit_text_input_ex) */
    {
        kbit_row_begin(ui, "insp_name_hdr", 24, 6);
        const char *nlbl = (st->cand_count > 1) ? "Filename (focused)" : "Filename";
        picker_form_label(ui, nlbl, 160, 24, t->text_sec);
        if (st->edit_target == EDIT_PICKER_NAME) {
            const char *h = "Enter save  Esc cancel";
            kbit_spacer_flex(ui, kbit_font_text_width(h, sc));
            picker_form_label(ui, h, 180, 24, t->amber);
        } else {
            kbit_spacer_flex(ui, kbit_measure_button_w(ui, "Rename (n)"));
            if (kbit_button(ui, "btn_picker_name", "Rename (n)", KBIT_BTN_GHOST)) {
                record_hit(hit, HIT_PICKER_NAME_BTN, 0);
            }
        }
        kbit_row_end(ui);

        if (st->edit_target == EDIT_PICKER_NAME) {
            bool submitted = false;
            kbit_text_input_opts_t opts;
            memset(&opts, 0, sizeof(opts));
            opts.locked_suffix = st->edit_suffix[0] ? st->edit_suffix : NULL;
            opts.select_all_on_focus = true;
            opts.auto_focus = true;
            opts.out_submitted = &submitted;
            const char *prev_f = kbit_ui_focused_id(ui);
            bool was_f = (prev_f && strcmp(prev_f, "edit_picker_name") == 0);
            (void)kbit_text_input_ex(ui, "edit_picker_name", edit_buf, edit_cap, 0, &opts);
            if (submitted) record_hit(hit, HIT_EDIT_SUBMIT, 0);
            else if (was_f && strcmp(kbit_ui_focused_id(ui), "edit_picker_name") != 0) {
                record_hit(hit, HIT_EDIT_CANCEL, 0);
            }
        } else {
            char stem[KDOWN_MAX_TITLE];
            char suf[KDOWN_MAX_EXT + 2];
            picker_cand_stem_and_suffix(focus, L->active_q, &L->peff,
                                        stem, sizeof(stem), suf, sizeof(suf));
            kbit_text_input_opts_t opts;
            memset(&opts, 0, sizeof(opts));
            opts.placeholder = "Output filename";
            opts.locked_suffix = suf[0] ? suf : NULL;
            opts.read_only = true;
            (void)kbit_text_input_ex(ui, "edit_picker_name", stem, sizeof(stem), 0, &opts);
            const kbit_node_t *ni = kbit_ui_find_node(ui, "edit_picker_name");
            if (ni && ui->mouse_pressed && kbit_rect_contains(ni->rect, ui->mouse_x, ui->mouse_y)) {
                record_hit(hit, HIT_PICKER_NAME_BTN, 0);
            }
        }
    }

    const int lbl_w = 64;

    /* Mode */
    {
        kbit_row_begin(ui, "insp_mode_row", 26, 4);
        picker_form_label(ui, "Mode", lbl_w, 26, t->text_dim);
        static const char *const mode_labels[2] = { "Video", "Audio only" };
        int midx = is_audio ? 1 : 0;
        if (kbit_pills(ui, "mode_pills", mode_labels, 2, &midx)) {
            record_hit(hit, HIT_MODE_PILL, midx);
        }
        kbit_row_end(ui);
    }

    /* Quality */
    {
        kbit_row_begin(ui, "insp_qual_row", 26, 4);
        picker_form_label(ui, is_audio ? "Stream" : "Quality", lbl_w, 26, t->text_dim);
        if (is_audio) {
            (void)kbit_badge(ui, "audio_stream_badge", "Best available audio",
                             t->text_sec, t->pill_bg, t->pill_bdr, false);
        } else {
            for (int i = 0; i < QUAL_COUNT; i++) {
                if (i == QUAL_AUDIO) continue;
                if (!ytdlp_quality_available((kdown_quality_t)i, L->pinfo.max_height, L->pinfo.audio_only)) {
                    continue;
                }
                char pid[24];
                snprintf(pid, sizeof(pid), "qual_pill_%d", i);
                if (picker_inline_pill(ui, pid, kdown_quality_label((kdown_quality_t)i),
                                       L->active_q == (kdown_quality_t)i, false, NULL)) {
                    record_hit(hit, HIT_QUALITY_PILL, i);
                }
            }
        }
        kbit_row_end(ui);
    }

    /* 4. Format / Container */
    {
        kbit_row_begin(ui, "insp_fmt_row", 26, 4);
        picker_form_label(ui, "Format", lbl_w, 26, t->text_dim);
        if (is_audio) {
            for (int i = 0; i < AUD_FMT_COUNT; i++) {
                bool dis = (i != AUD_FMT_ORIG && !has_ff);
                char aid[24];
                snprintf(aid, sizeof(aid), "afmt_pill_%d", i);
                if (picker_inline_pill(ui, aid, kdown_audio_fmt_label((kdown_audio_fmt_t)i),
                                       L->peff.audio_fmt == (kdown_audio_fmt_t)i, dis,
                                       dis ? "Install ffmpeg to transcode audio" : NULL)) {
                    record_hit(hit, HIT_AUDIO_FMT_PILL, i);
                }
            }
        } else {
            for (int i = 0; i < VID_FMT_COUNT; i++) {
                bool dis = (i != VID_FMT_AUTO && !has_ff);
                char vid[24];
                snprintf(vid, sizeof(vid), "vfmt_pill_%d", i);
                if (picker_inline_pill(ui, vid, kdown_video_fmt_label((kdown_video_fmt_t)i),
                                       L->peff.video_fmt == (kdown_video_fmt_t)i, dis,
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

    /* Subtitles */
    {
        kbit_row_begin(ui, "insp_sub_row", 26, 4);
        picker_form_label(ui, "Subs", lbl_w, 26, t->text_dim);
        if (is_audio) {
            picker_form_label(ui, "Not used in audio mode", 240, 26, t->text_dim);
        } else if (L->pinfo.can_subs) {
            for (int i = 0; i < SUB_COUNT; i++) {
                bool dis = (i == SUB_EMBED && !L->pinfo.can_embed_subs);
                char sid[24];
                snprintf(sid, sizeof(sid), "sub_pill_%d", i);
                if (picker_inline_pill(ui, sid, kdown_sub_mode_label((kdown_sub_mode_t)i),
                                       L->peff.sub_mode == (kdown_sub_mode_t)i, dis,
                                       dis ? "Embedding subtitles requires ffmpeg" : NULL)) {
                    record_hit(hit, HIT_SUB_MODE_PILL, i);
                }
            }
            if (L->pinfo.sub_lang_count > 0) {
                bool is_all = (st->dl_opts.sub_lang[0] &&
                               strcasecmp(st->dl_opts.sub_lang, "all") == 0);
                const char *base_lang = is_all ? "All" :
                    (L->peff.sub_lang_label[0] ? L->peff.sub_lang_label : L->pinfo.sub_langs[0]);
                char lang_lbl[KDOWN_MAX_SUB_LANG_LEN + 12];
                if (L->pinfo.sub_lang_count > 1) {
                    snprintf(lang_lbl, sizeof(lang_lbl), "%s%s v",
                             base_lang, (!is_all && L->peff.sub_lang_is_auto) ? "*" : "");
                } else if (!is_all && L->peff.sub_lang_is_auto) {
                    snprintf(lang_lbl, sizeof(lang_lbl), "%s auto", base_lang);
                } else {
                    snprintf(lang_lbl, sizeof(lang_lbl), "%s", base_lang);
                }
                bool clickable = (L->pinfo.sub_lang_count > 1);
                if (picker_inline_pill(ui, "btn_sub_lang", lang_lbl, false, !clickable,
                                       clickable ? "Cycle subtitle language (g)" : NULL)) {
                    record_hit(hit, HIT_SUB_LANG_BTN, 0);
                }
            }
            if (L->pinfo.selected_count > 1 &&
                L->pinfo.subs_cand_count > 0 &&
                L->pinfo.subs_cand_count < L->pinfo.selected_count) {
                char sfrac[48];
                snprintf(sfrac, sizeof(sfrac), "%zu/%zu",
                         L->pinfo.subs_cand_count, L->pinfo.selected_count);
                (void)kbit_badge(ui, "badge_sub_part", sfrac,
                                 t->text_dim, t->pill_bg, t->pill_bdr, false);
            }
        } else {
            const char *reason = L->pinfo.sub_disabled_reason
                                 ? L->pinfo.sub_disabled_reason : "None available";
            picker_form_label(ui, reason, 240, 26, t->text_dim);
        }
        kbit_row_end(ui);
    }

    /* Extras */
    {
        kbit_row_begin(ui, "insp_extras_row", 26, 10);
        picker_form_label(ui, "Extras", lbl_w, 26, t->text_dim);
        if (L->pinfo.can_meta) {
            bool mv = L->peff.embed_metadata;
            bool pm = mv;
            if (kbit_toggle(ui, "btn_meta_toggle", "Metadata", &mv) && mv != pm) {
                record_hit(hit, HIT_META_TOGGLE, 0);
            }
        } else {
            const char *mr = L->pinfo.meta_disabled_reason ? L->pinfo.meta_disabled_reason : "unavailable";
            (void)picker_inline_pill(ui, "btn_meta_toggle", "Metadata", false, true, mr);
        }
        if (L->pinfo.can_thumb) {
            bool tv = L->peff.embed_thumbnail;
            bool pt = tv;
            if (kbit_toggle(ui, "btn_thumb_toggle", "Thumbnail", &tv) && tv != pt) {
                record_hit(hit, HIT_THUMB_TOGGLE, 0);
            }
        } else {
            char tlbl[48];
            const char *tr = L->pinfo.thumb_disabled_reason ? L->pinfo.thumb_disabled_reason : "unavailable";
            snprintf(tlbl, sizeof(tlbl), "Thumb (%s)", tr);
            (void)picker_inline_pill(ui, "btn_thumb_toggle", tlbl, false, true, tr);
        }
        kbit_row_end(ui);
    }

    kbit_divider(ui);

    /* 7. Save to + inline folder editor */
    {
        if (st->edit_target == EDIT_PICKER_DIR) {
            kbit_row_begin(ui, "insp_dir_row", 26, 6);
            picker_form_label(ui, "Folder", lbl_w, 26, t->amber);
            bool submitted = false;
            kbit_text_input_opts_t opts;
            memset(&opts, 0, sizeof(opts));
            opts.placeholder = "~/Videos";
            opts.auto_focus = true;
            opts.out_submitted = &submitted;
            const char *prev_f = kbit_ui_focused_id(ui);
            bool was_f = (prev_f && strcmp(prev_f, "edit_picker_dir") == 0);
            (void)kbit_text_input_ex(ui, "edit_picker_dir", edit_buf, edit_cap, 0, &opts);
            if (submitted) record_hit(hit, HIT_EDIT_SUBMIT, 0);
            else if (was_f && strcmp(kbit_ui_focused_id(ui), "edit_picker_dir") != 0) {
                record_hit(hit, HIT_EDIT_CANCEL, 0);
            }
            kbit_row_end(ui);
        } else {
            char short_dir[KDOWN_MAX_PATH];
            shorten_home_path(picker_resolved_dir(st), short_dir, sizeof(short_dir));
            kbit_row_begin(ui, "insp_dir_row", 26, 6);
            picker_form_label(ui, "Save to", lbl_w, 26, t->text_dim);
            int btn_w = kbit_measure_button_w(ui, "Folder (d)");
            kbit_layout_t *rl = &ui->stack[ui->stack_depth - 1];
            int path_w = (rl->bounds.x + rl->bounds.w) - rl->cur_x - btn_w - 8 * sc;
            if (path_w > 0) {
                kbit_rect_t pr = kbit_alloc_rect(ui, path_w, 26 * sc);
                place_selectable_label(ui, "picker_dir_lbl", pr, rl->bounds,
                                       short_dir[0] ? short_dir : "~", t->text_pri);
            }
            kbit_spacer_flex(ui, btn_w);
            if (kbit_button(ui, "btn_picker_dir", "Folder (d)", KBIT_BTN_NORMAL)) {
                record_hit(hit, HIT_PICKER_DIR_BTN, 0);
            }
            kbit_row_end(ui);
        }
    }

    /* 8. Live output path preview */
    {
        char preview[KDOWN_MAX_PATH + KDOWN_MAX_TITLE + KDOWN_MAX_EXT + 16];
        picker_format_preview_path(st, L, preview, sizeof(preview));
        kbit_layout_t *pl = &ui->stack[ui->stack_depth - 1];
        int rem_h = (pl->bounds.y + pl->bounds.h - pl->pad) - pl->cur_y;
        if (rem_h >= KBIT_FONT_H * sc) {
            kbit_rect_t pr = kbit_alloc_rect(ui, 0, KBIT_FONT_H * sc);
            place_selectable_label(ui, "picker_preview_lbl", pr, pl->bounds, preview, t->text_dim);
        }
    }

    kbit_panel_end(ui);
}

static void render_picker_media(kbit_ui_t *ui, const ui_layout_t *L,
                                kdown_state_t *st, char *edit_buf, size_t edit_cap,
                                int *cand_scroll_px, kdown_hit_t *hit) {
    kbit_canvas_t *c = &ui->canvas;
    const kbit_theme_t *t = &ui->theme;
    int sc = c->scale;

    size_t vis_map[KDOWN_MAX_CANDIDATES];
    size_t vis_cnt = 0;
    size_t n = st->cand_count > KDOWN_MAX_CANDIDATES ? KDOWN_MAX_CANDIDATES : st->cand_count;
    for (size_t i = 0; i < n; i++) {
        if (ui_cand_matches_filter(&st->cands[i], st->cand_filter)) {
            vis_map[vis_cnt++] = i;
        }
    }
    size_t sel_cnt = kdown_state_selected_cand_count(st);

    /* 1. Summary Header Bar */
    kbit_draw_rect(c, (kbit_rect_t){ 0, L->pick_hdr_y, c->w, L->pick_hdr_h }, t->sub_bg);
    kbit_draw_hline(c, 0, L->pick_hdr_y + L->pick_hdr_h - sc, c->w, t->hairline, sc);
    {
        kbit_rect_t hbox = { L->pad_x, L->pick_hdr_y, c->w - 2 * L->pad_x, L->pick_hdr_h };
        kbit_rect_t hprev;
        push_fixed_layout(ui, hbox, &hprev);
        kbit_row_begin(ui, "picker_hdr_row", PICKER_HDR_H, 8);

        const char *htitle = (st->cand_count > 1) ? "Videos" :
                             (L->pinfo.audio_only ? "Audio" : "Video");
        kbit_label(ui, "picker_hdr_title", htitle, t->text_pri);

        char cnt_lbl[48];
        if (st->cand_count > 1) {
            if (st->cand_filter[0]) {
                snprintf(cnt_lbl, sizeof(cnt_lbl), "%zu shown \xC2\xB7 %zu/%zu sel",
                         vis_cnt, sel_cnt, st->cand_count);
            } else {
                snprintf(cnt_lbl, sizeof(cnt_lbl), "%zu/%zu selected", sel_cnt, st->cand_count);
            }
        } else {
            snprintf(cnt_lbl, sizeof(cnt_lbl), "%s",
                     L->pinfo.audio_only ? "1 audio" : "1 video");
        }
        uint32_t bfg = sel_cnt > 0 ? t->green : t->amber;
        uint32_t bbg = sel_cnt > 0 ? t->green_bg : t->amber_bg;
        uint32_t bbdr = sel_cnt > 0 ? t->green_bdr : t->amber_bdr;
        (void)kbit_badge(ui, "picker_count_badge", cnt_lbl, bfg, bbg, bbdr, false);

        if (st->cand_count > 1 && c->w >= 620 * sc) {
            int all_w = kbit_measure_button_w(ui, "All");
            int none_w = kbit_measure_button_w(ui, "None");
            int tail_w = all_w + none_w + 16 * sc;
            int filter_w_log = (c->w / sc >= 760) ? 156 : 112;
            int filter_px = filter_w_log * sc + 8 * sc;
            kbit_layout_t *rl = &ui->stack[ui->stack_depth - 1];
            int rem = (rl->bounds.x + rl->bounds.w) - rl->cur_x - tail_w;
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
        pop_fixed_layout(ui, hprev);
    }

    /* 2. Responsive Body: 2-pane draggable split (wide) or stacked (narrow) */
    int body_y = L->cand_list_y;
    int body_h = L->cand_list_h;
    if (body_h >= 180 * sc && c->w >= 340 * sc) {
        kbit_rect_t body_box = { 0, body_y, c->w, body_h };
        kbit_rect_t bprev;
        push_fixed_layout(ui, body_box, &bprev);

        bool two_pane = (c->w >= 680 * sc && body_h >= 240 * sc);
        if (two_pane) {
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
            picker_render_inspector(ui, L, st, edit_buf, edit_cap, hit);
            kbit_split_end(ui);
        } else {
            int list_h = body_h / 3;
            if (list_h < 64 * sc) list_h = 64 * sc;
            kbit_panel_begin(ui, "picker_left", 0, list_h, 0, 0, t->bg, t->hairline);
            picker_render_cand_list(ui, st, vis_map, vis_cnt, cand_scroll_px, hit);
            kbit_panel_end(ui);
            picker_render_inspector(ui, L, st, edit_buf, edit_cap, hit);
        }

        pop_fixed_layout(ui, bprev);
    }

    /* 3. Footer Bar: summary + total size + [Cancel] + [Download N] */
    {
        kbit_draw_rect(c, (kbit_rect_t){ 0, L->pick_act_y, c->w, L->pick_act_h }, t->sub_bg);
        kbit_draw_hline(c, 0, L->pick_act_y, c->w, t->hairline, sc);

        kbit_rect_t fbox = { L->pad_x, L->pick_act_y, c->w - 2 * L->pad_x, L->pick_act_h };
        kbit_rect_t fprev;
        push_fixed_layout(ui, fbox, &fprev);
        kbit_row_begin(ui, "picker_act_row", PICKER_ACT_H, 8);

        char dl_lbl[32];
        if (sel_cnt > 1) snprintf(dl_lbl, sizeof(dl_lbl), "Download (%zu)", sel_cnt);
        else snprintf(dl_lbl, sizeof(dl_lbl), "Download");

        int can_w = kbit_measure_button_w(ui, "Cancel");
        int dl_w = kbit_measure_button_w(ui, dl_lbl);
        int btns_w = can_w + dl_w + 16 * sc;

        char summary[160];
        kdown_dl_opts_summary_eff(L->active_q, &L->peff, summary, sizeof(summary));
        bool is_audio_footer = (L->active_q == QUAL_AUDIO || L->pinfo.audio_only);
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

        kbit_layout_t *rl = &ui->stack[ui->stack_depth - 1];
        int info_w = (rl->bounds.x + rl->bounds.w) - rl->cur_x - btns_w;
        if (info_w > 0) {
            kbit_rect_t ir = kbit_alloc_rect(ui, info_w, PICKER_ACT_H * sc);
            kbit_draw_text_clipped(c, ir.x, ir.y + (ir.h - KBIT_FONT_H * sc) / 2,
                                   ir.w, info, t->text_sec);
        }
        kbit_spacer_flex(ui, btns_w);
        if (kbit_button(ui, "btn_cancel", "Cancel", KBIT_BTN_NORMAL)) {
            record_hit(hit, HIT_CANCEL_BTN, 0);
        }
        if (kbit_button(ui, "btn_download", dl_lbl,
                        sel_cnt > 0 ? KBIT_BTN_PRIMARY : KBIT_BTN_DISABLED)) {
            record_hit(hit, HIT_DOWNLOAD_BTN, 0);
        }
        kbit_row_end(ui);
        pop_fixed_layout(ui, fprev);
    }
}

static void render_picker(kbit_ui_t *ui, const ui_layout_t *L,
                          kdown_state_t *st, char *edit_buf, size_t edit_cap,
                          int *cand_scroll_px, kdown_hit_t *hit) {
    if (st->picker_kind == DL_KIND_FILE) {
        render_picker_file(ui, L, st, edit_buf, edit_cap, hit);
        return;
    }
    render_picker_media(ui, L, st, edit_buf, edit_cap, cand_scroll_px, hit);
}

/* ---- Interactive scrollbar helper for grouped settings view ---- */

static int settings_total_content_h(const ui_layout_t *L, size_t total_rows) {
    int h = 0;
    int prev_sec = -1;
    for (size_t i = 0; i < total_rows; i++) {
        int sec = settings_section_for_row(i);
        if (sec != prev_sec) {
            h += L->set_hdr_h;
            prev_sec = sec;
        }
        h += L->set_row_h;
    }
    return h;
}

static int settings_row_top_px(const ui_layout_t *L, size_t target_row, size_t total_rows) {
    int y = 0;
    int prev_sec = -1;
    for (size_t i = 0; i < total_rows; i++) {
        int sec = settings_section_for_row(i);
        if (sec != prev_sec) {
            if (i == target_row) return y; /* keep section header visible */
            y += L->set_hdr_h;
            prev_sec = sec;
        } else if (i == target_row) {
            return y;
        }
        y += L->set_row_h;
    }
    return y;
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

static void render_settings(kbit_ui_t *ui, const ui_layout_t *L,
                            kdown_state_t *st, char *edit_buf, size_t edit_cap,
                            int *set_scroll_px, kdown_hit_t *hit) {
    kbit_canvas_t *c = &ui->canvas;
    const kbit_theme_t *t = &ui->theme;
    int sc = c->scale;

    kbit_draw_rect(c, (kbit_rect_t){ 0, L->set_top_y, c->w, L->set_top_h }, t->sub_bg);
    kbit_draw_hline(c, 0, L->set_top_y + L->set_top_h - sc, c->w, t->hairline, sc);

    int sty = L->set_top_y + (L->set_top_h - KBIT_FONT_H * sc) / 2;
    const char *right_note = (st->edit_target != EDIT_NONE &&
                              st->edit_target != EDIT_PICKER_NAME &&
                              st->edit_target != EDIT_PICKER_DIR)
                             ? "Enter save  Esc cancel" : "Esc back";
    int rnote_w = kbit_font_text_width(right_note, sc);
    int left_max = c->w - 2 * L->pad_x - rnote_w - 12 * sc;
    if (left_max > 0) {
        kbit_draw_text_clipped(c, L->pad_x, sty, left_max, "Settings & Folder Rules", t->text_pri);
        kbit_draw_text(c, c->w - L->pad_x - rnote_w, sty, right_note,
                       (st->edit_target != EDIT_NONE) ? t->amber : t->text_dim);
    } else {
        kbit_draw_text_clipped(c, L->pad_x, sty, c->w - 2 * L->pad_x,
                               "Settings & Folder Rules", t->text_pri);
    }

    size_t ext_cnt = safe_ext_rule_count(st);
    size_t total = (size_t)SET_ROW_EXT_BASE + ext_cnt + 1;
    int total_h = settings_total_content_h(L, total);
    int view_h = L->set_list_h;
    int max_scroll = total_h > view_h ? (total_h - view_h) : 0;

    /* Respect direct st->settings_scroll mutations (e.g. from unit tests) */
    if (*set_scroll_px == 0 && st->settings_scroll > 0) {
        *set_scroll_px = settings_row_top_px(L, st->settings_scroll, total);
    }
    int scroll_px = clamp_int(*set_scroll_px, 0, max_scroll);

    kbit_rect_t list_rect = { 0, L->set_list_y, c->w, view_h };
    bool has_sb = (total_h > view_h && view_h > 0);
    int sb_reserve = has_sb ? 8 * sc : 0;
    int content_r = c->w - L->pad_x - sb_reserve;

    /* Interactive scrollbar thumb drag, track jump & fractional wheel scroll */
    const char *sb_id = "settings_list#sb";
    kbit_rect_t sb_draw = { c->w - 3 * sc - sc, L->set_list_y + 2 * sc,
                            3 * sc, view_h > 4 * sc ? view_h - 4 * sc : 0 };
    kbit_rect_t sb_hit = { c->w - 8 * sc, L->set_list_y, 8 * sc, view_h };
    bool sb_drag = (ui->scroll_drag_id[0] != '\0' && strcmp(ui->scroll_drag_id, sb_id) == 0);
    bool sb_hov = false;
    if (has_sb) {
        int min_thm = 16 * sc;
        if (min_thm > sb_draw.h) min_thm = sb_draw.h;
        int thm_h = (int)(((int64_t)sb_draw.h * view_h) / total_h);
        if (thm_h < min_thm) thm_h = min_thm;
        if (thm_h > sb_draw.h) thm_h = sb_draw.h;
        int avail = sb_draw.h - thm_h;
        int thm_y = sb_draw.y + (max_scroll > 0 ? (int)(((int64_t)avail * scroll_px) / max_scroll) : 0);

        if (sb_drag) {
            if (ui->mouse_down && !ui->mouse_released) {
                if (avail > 0) {
                    int rel = clamp_int((ui->mouse_y - ui->scroll_drag_offset) - sb_draw.y, 0, avail);
                    scroll_px = clamp_int((int)(((int64_t)rel * max_scroll + avail / 2) / avail),
                                          0, max_scroll);
                }
                ui->cursor = KBIT_CURSOR_GRABBING;
                ui->wants_redraw = true;
            } else {
                ui->scroll_drag_id[0] = '\0';
                sb_drag = false;
            }
        } else if (ui->mouse_in && kbit_rect_contains(sb_hit, ui->mouse_x, ui->mouse_y)) {
            sb_hov = true;
            if (ui->mouse_pressed) {
                if (ui->mouse_y >= thm_y && ui->mouse_y < thm_y + thm_h) {
                    snprintf(ui->scroll_drag_id, sizeof(ui->scroll_drag_id), "%s", sb_id);
                    ui->scroll_drag_offset = ui->mouse_y - thm_y;
                    ui->scroll_drag_start_off = scroll_px;
                    sb_drag = true;
                    ui->cursor = KBIT_CURSOR_GRABBING;
                    ui->wants_redraw = true;
                } else {
                    int page = (view_h > 16 * sc) ? (view_h * 7 / 8) : view_h;
                    scroll_px = clamp_int(ui->mouse_y < thm_y ? scroll_px - page : scroll_px + page,
                                          0, max_scroll);
                    ui->wants_redraw = true;
                }
            }
        }
        if (!sb_drag && ui->mouse_in && kbit_rect_contains(list_rect, ui->mouse_x, ui->mouse_y) &&
            ui->scroll_delta != 0.0 && max_scroll > 0) {
            int step = (int)(ui->scroll_delta * (double)L->set_row_h * 1.5);
            if (step == 0) step = ui->scroll_delta > 0.0 ? 1 : -1;
            scroll_px = clamp_int(scroll_px + step, 0, max_scroll);
            ui->wants_redraw = true;
        }
    }

    int list_end = L->set_list_y + view_h;
    int del_w = kbit_font_text_width("[x]", sc) + 8 * sc;
    int del_h = 20 * sc;
    int label_col = 180 * sc;
    if (label_col > (content_r - L->pad_x) / 2) label_col = (content_r - L->pad_x) / 2;
    int val_x = L->pad_x + label_col;
    bool drew_new_ext_row = false;
    size_t first_vis_row = 0;
    bool got_first_vis = false;

    kbit_rect_t prev_clip = kbit_canvas_clip(c, list_rect);
    int y = L->set_list_y - scroll_px;
    int prev_sec = -1;

    for (size_t row = 0; row < total; row++) {
        int sec = settings_section_for_row(row);
        if (sec != prev_sec) {
            if (y + L->set_hdr_h > L->set_list_y && y < list_end) {
                if (y > L->set_list_y) {
                    kbit_draw_hline(c, 0, y, c->w - sb_reserve, t->hairline, sc);
                }
                int hty = y + (L->set_hdr_h - KBIT_FONT_H * sc) / 2 + sc;
                kbit_draw_text_clipped(c, L->pad_x, hty, content_r - L->pad_x,
                                       settings_section_title(sec), t->text_dim);
                kbit_draw_hline(c, L->pad_x, y + L->set_hdr_h - sc,
                                content_r - L->pad_x, t->hairline, sc);
            }
            y += L->set_hdr_h;
            prev_sec = sec;
        }

        int ry = y;
        int rh = L->set_row_h;
        y += rh;

        if (ry + rh <= L->set_list_y || ry >= list_end) continue;
        if (!got_first_vis) {
            first_vis_row = row;
            got_first_vis = true;
        }

        bool has_del = false;
        kbit_rect_t del_rect = { 0, 0, 0, 0 };
        if (row >= (size_t)SET_ROW_EXT_BASE && row < (size_t)SET_ROW_EXT_BASE + ext_cnt) {
            int dx = content_r - del_w;
            if (dx > L->pad_x + 40 * sc) {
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

        int full_hit_w = has_del ? (del_rect.x - 4 * sc) : (c->w - sb_reserve);
        if (full_hit_w < 0) full_hit_w = 0;
        int row_hit_w = value_selectable ? (val_x - 4 * sc) : full_hit_w;
        if (row_hit_w < 0) row_hit_w = 0;

        bool hov = false;
        if (!editing && !sb_drag) {
            char rid[32];
            snprintf(rid, sizeof(rid), "set_row_%zu", row);
            hov = reg_region_clipped(ui, rid, rid, (kbit_rect_t){ 0, ry, row_hit_w, rh },
                                     list_rect, false, hit, HIT_SETTINGS_ROW, (int)row);
        }

        bool del_hov = false;
        if (has_del && !sb_drag) {
            int ext_idx = (int)(row - (size_t)SET_ROW_EXT_BASE);
            char did[32];
            snprintf(did, sizeof(did), "set_del_%d", ext_idx);
            del_hov = reg_region_clipped(ui, did, "[x]", del_rect, list_rect,
                                         false, hit, HIT_SETTINGS_DEL_BTN, ext_idx);
        }

        kbit_rect_t row_bg = { 0, ry, c->w - sb_reserve, rh };
        if (selected) {
            kbit_draw_rect(c, row_bg, t->row_sel);
            kbit_draw_vline(c, 0, ry, rh, t->accent, 2 * sc);
        } else if (hov) {
            kbit_draw_rect(c, row_bg, t->row_hover);
            kbit_draw_hline(c, L->pad_x, ry + rh - sc, content_r - L->pad_x, t->row_sep, sc);
        } else {
            kbit_draw_hline(c, L->pad_x, ry + rh - sc, content_r - L->pad_x, t->row_sep, sc);
        }

        int ty = ry + (rh - KBIT_FONT_H * sc) / 2;
        int val_r = has_del ? (del_rect.x - 10 * sc) : content_r;
        int val_w = val_r - val_x;

        if (row == (size_t)SET_ROW_EXT_BASE + ext_cnt) {
            drew_new_ext_row = true;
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
                kbit_rect_t box = { L->pad_x, ry + 3 * sc, content_r - L->pad_x, rh - 6 * sc };
                if (box.y >= L->set_list_y && box.y + box.h <= list_end) {
                    place_text_input(ui, "edit_set_new_ext", box, edit_buf, edit_cap,
                                     prompt, NULL, false, hit);
                }
            } else {
                const char *add_lbl = "[+ Add extension rule]";
                kbit_draw_text_clipped(c, L->pad_x, ty, content_r - L->pad_x, add_lbl,
                                       (selected || hov) ? t->text_pri : t->text_sec);
                const char *key_hint = "a";
                int kw = kbit_font_text_width(key_hint, sc);
                if (content_r - kw > L->pad_x + kbit_font_text_width(add_lbl, sc) + 12 * sc) {
                    kbit_draw_text(c, content_r - kw, ty, key_hint, t->text_dim);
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

        kbit_draw_text_clipped(c, L->pad_x, ty, label_col - 10 * sc, lbl,
                               selected ? t->text_pri : t->text_sec);

        if (editing && val_w > 24 * sc) {
            kbit_rect_t box = { val_x, ry + 3 * sc, val_w, rh - 6 * sc };
            if (box.y >= L->set_list_y && box.y + box.h <= list_end) {
                char eid[32];
                snprintf(eid, sizeof(eid), "edit_set_row_%zu", row);
                place_text_input(ui, eid, box, edit_buf, edit_cap, NULL, NULL, false, hit);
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
                place_selectable_label(ui, vid, (kbit_rect_t){ val_x, ry, val_w, rh },
                                       list_rect, val_buf, val_col);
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

    kbit_canvas_unclip(c, prev_clip);

    if (!drew_new_ext_row &&
        (st->edit_target == EDIT_SET_NEW_EXT || st->edit_target == EDIT_SET_NEW_EXT_DIR) &&
        L->set_list_h >= L->set_row_h) {
        int by = L->set_list_y + L->set_list_h - L->set_row_h;
        kbit_draw_rect(c, (kbit_rect_t){ 0, by, c->w, L->set_row_h }, t->row_sel);
        kbit_draw_hline(c, 0, by, c->w, t->hairline, sc);
        kbit_draw_vline(c, 0, by, L->set_row_h, t->accent, 2 * sc);
        char prompt[KDOWN_MAX_STR + 16];
        if (st->edit_target == EDIT_SET_NEW_EXT) {
            snprintf(prompt, sizeof(prompt), "%s",
                     st->edit_prompt[0] ? st->edit_prompt : "Ext (e.g. .iso): ");
        } else {
            snprintf(prompt, sizeof(prompt), ".%s -> ",
                     st->new_ext_pending[0] ? st->new_ext_pending : "ext");
        }
        kbit_rect_t box = { L->pad_x, by + 3 * sc, c->w - 2 * L->pad_x, L->set_row_h - 6 * sc };
        place_text_input(ui, "edit_set_new_ext", box, edit_buf, edit_cap,
                         prompt, NULL, false, hit);
    }

    if (has_sb) {
        uint32_t thm = sb_drag ? t->text_sec : (sb_hov ? t->text_dim : t->scroll_thm);
        kbit_draw_scrollbar(c, sb_draw, total_h, view_h, scroll_px, t->scroll_trk, thm);
    }

    *set_scroll_px = scroll_px;
    st->settings_scroll = (scroll_px == 0) ? 0 : first_vis_row;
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

    int top_y = (ui->stack_depth > 0) ? ui->stack[ui->stack_depth - 1].cur_y : 0;
    if (top_y < 0) top_y = 0;
    if (top_y >= ui->canvas.h) return;

    ui_layout_t L;
    compute_layout(&L, &ui->theme, ui->canvas.w, ui->canvas.h, top_y, ui->canvas.scale, st);

    render_top_bar(ui, &L, st, out_clicked);

    switch (st->mode) {
        case MODE_DOWNLOADS:
            render_downloads(ui, &L, st, dl_scroll_px, out_clicked);
            break;
        case MODE_PROBING:
            render_probing(ui, &L, st, out_clicked);
            break;
        case MODE_PICKER:
            render_picker(ui, &L, st, edit_buf, edit_cap, cand_scroll_px, out_clicked);
            break;
        case MODE_SETTINGS:
            render_settings(ui, &L, st, edit_buf, edit_cap, set_scroll_px, out_clicked);
            break;
    }

    render_bot_bar(ui, &L, st);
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
