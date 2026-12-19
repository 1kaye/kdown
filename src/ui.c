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
#define PICKER_HDR_H    30
#define PICKER_FILE_HDR_H 40
#define PICKER_OUT_ROW_H 28
#define PICKER_OUT_PAD_Y 7
#define PICKER_ACT_H    40
#define CAND_ROW_H      46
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
    int pick_out_y;
    int pick_out_h;
    int pick_q_row_y;
    int pick_fmt_row_y;
    bool pick_fmt_wrapped;
    int pick_fmt_sep_x;
    int pick_fmt_lbl_x;
    int pick_opts_row_y;
    int pick_dir_row_y;
    int pick_lbl_w;
    kbit_rect_t qual_pills[QUAL_COUNT];
    kbit_rect_t vfmt_pills[VID_FMT_COUNT];
    kbit_rect_t afmt_pills[AUD_FMT_COUNT];
    kbit_rect_t sub_pills[SUB_COUNT];
    kbit_rect_t sub_lang_btn;
    kbit_rect_t meta_toggle_btn;
    kbit_rect_t thumb_toggle_btn;
    kbit_rect_t select_all_btn;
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
    char sub_lang_pill_lbl[KDOWN_MAX_SUB_LANG_LEN + 12];
    char meta_btn_lbl[32];
    char thumb_btn_lbl[32];
    int sub_note_x;
    char sub_note[48];
    int fmt_note_x;
    char fmt_note[32];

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

        /* Top candidate list header buttons: [All (a)] [Rename (n)] */
        {
            int bh = 22 * sc;
            if (bh > L->pick_hdr_h - 4 * sc) bh = L->pick_hdr_h - 4 * sc;
            int by = L->pick_hdr_y + (L->pick_hdr_h - bh) / 2;
            int right = w - L->pad_x;
            if (bh > 0 && st && st->cand_count > 0) {
                int nw = kbit_font_text_width("Rename (n)", sc) + 14 * sc;
                if (right - nw >= L->pad_x + 90 * sc) {
                    L->picker_name_btn = (kbit_rect_t){ right - nw, by, nw, bh };
                    right = L->picker_name_btn.x - 6 * sc;
                }
                if (st->cand_count > 1 && L->picker_name_btn.w > 0) {
                    bool all_sel = (kdown_state_selected_cand_count(st) == st->cand_count);
                    const char *albl = all_sel ? "None (a)" : "All (a)";
                    int aw = kbit_font_text_width(albl, sc) + 14 * sc;
                    if (right - aw >= L->pad_x + 90 * sc) {
                        L->select_all_btn = (kbit_rect_t){ right - aw, by, aw, bh };
                    }
                }
            }
        }

        /* Measure Output Settings panel rows */
        int lbl_w = 64 * sc;
        L->pick_lbl_w = lbl_w;
        int val_x = L->pad_x + lbl_w;
        int content_r = w - L->pad_x;
        int avail_w = content_r - val_x;
        int gap = 5 * sc;
        int pad = 7 * sc;
        int ph = 22 * sc;

        int qual_total_w = 0;
        int qual_vis_n = 0;
        int qws[QUAL_COUNT] = {0};
        bool qvis[QUAL_COUNT] = {false};
        for (int i = 0; i < QUAL_COUNT; i++) {
            if (!ytdlp_quality_available((kdown_quality_t)i, L->pinfo.max_height, L->pinfo.audio_only)) {
                continue;
            }
            qws[i] = kbit_font_text_width(kdown_quality_label((kdown_quality_t)i), sc) + 2 * pad;
            qvis[i] = true;
            qual_total_w += qws[i] + (qual_vis_n > 0 ? gap : 0);
            qual_vis_n++;
        }

        int fmt_total_w = 0;
        int vws[VID_FMT_COUNT] = {0};
        int aws[AUD_FMT_COUNT] = {0};
        if (L->active_q == QUAL_AUDIO) {
            for (int i = 0; i < AUD_FMT_COUNT; i++) {
                aws[i] = kbit_font_text_width(kdown_audio_fmt_label((kdown_audio_fmt_t)i), sc) + 2 * pad;
                fmt_total_w += aws[i] + (i > 0 ? gap : 0);
            }
        } else {
            for (int i = 0; i < VID_FMT_COUNT; i++) {
                vws[i] = kbit_font_text_width(kdown_video_fmt_label((kdown_video_fmt_t)i), sc) + 2 * pad;
                fmt_total_w += vws[i] + (i > 0 ? gap : 0);
            }
        }

        /* Place Quality and Format side-by-side when there is comfortable room */
        int sep_gap = 20 * sc;
        bool side_by_side = (avail_w >= qual_total_w + sep_gap + fmt_total_w);
        if (L->active_q == QUAL_AUDIO && !has_ff && side_by_side) {
            int nw = kbit_font_text_width("no ffmpeg", sc) + 12 * sc;
            if (avail_w < qual_total_w + sep_gap + fmt_total_w + nw) {
                side_by_side = false;
            }
        }
        L->pick_fmt_wrapped = !side_by_side;

        int row_h = PICKER_OUT_ROW_H * sc;
        int pad_y = PICKER_OUT_PAD_Y * sc;
        int n_out_rows = side_by_side ? 3 : 4;
        int want_out_h = 2 * pad_y + n_out_rows * row_h;
        int rem_for_out = L->pick_act_y - L->cand_list_y;
        /* Keep at least one candidate row visible whenever height allows */
        if (rem_for_out >= want_out_h + L->cand_row_h) {
            L->pick_out_h = want_out_h;
        } else if (rem_for_out >= want_out_h + 24 * sc) {
            L->pick_out_h = want_out_h;
        } else {
            L->pick_out_h = 0;
        }

        L->pick_out_y = L->pick_act_y - L->pick_out_h;
        L->cand_list_h = L->pick_out_y - L->cand_list_y;
        if (L->cand_list_h < 0) L->cand_list_h = 0;

        if (L->pick_out_h > 0 && avail_w > 0) {
            L->pick_q_row_y = L->pick_out_y + pad_y;
            if (side_by_side) {
                L->pick_fmt_row_y = L->pick_q_row_y;
                L->pick_opts_row_y = L->pick_q_row_y + row_h;
            } else {
                L->pick_fmt_row_y = L->pick_q_row_y + row_h;
                L->pick_opts_row_y = L->pick_fmt_row_y + row_h;
            }
            L->pick_dir_row_y = L->pick_opts_row_y + row_h;

            /* Quality pills */
            int qpy = L->pick_q_row_y + (row_h - ph) / 2;
            int qx = val_x;
            for (int i = 0; i < QUAL_COUNT; i++) {
                if (!qvis[i]) continue;
                if (qx + qws[i] <= content_r) {
                    L->qual_pills[i] = (kbit_rect_t){ qx, qpy, qws[i], ph };
                }
                qx += qws[i] + gap;
            }

            /* Format pills (inline after '|' or wrapped onto own row) */
            int fpy = L->pick_fmt_row_y + (row_h - ph) / 2;
            int fx = val_x;
            if (side_by_side) {
                L->pick_fmt_sep_x = qx - gap + sep_gap / 2;
                fx = qx - gap + sep_gap;
            }
            L->pick_fmt_lbl_x = fx;
            if (L->active_q == QUAL_AUDIO) {
                for (int i = 0; i < AUD_FMT_COUNT; i++) {
                    if (fx + aws[i] <= content_r) {
                        L->afmt_pills[i] = (kbit_rect_t){ fx, fpy, aws[i], ph };
                    }
                    fx += aws[i] + gap;
                }
                if (!has_ff) {
                    snprintf(L->fmt_note, sizeof(L->fmt_note), "no ffmpeg");
                    int nw = kbit_font_text_width(L->fmt_note, sc);
                    if (fx + 4 * sc + nw <= content_r) {
                        L->fmt_note_x = fx + 4 * sc;
                    } else {
                        L->fmt_note[0] = '\0';
                    }
                }
            } else {
                for (int i = 0; i < VID_FMT_COUNT; i++) {
                    if (fx + vws[i] <= content_r) {
                        L->vfmt_pills[i] = (kbit_rect_t){ fx, fpy, vws[i], ph };
                    }
                    fx += vws[i] + gap;
                }
            }

            /* Options row (context-sensitive: NO dead subtitle controls!) */
            int opy = L->pick_opts_row_y + (row_h - ph) / 2;
            int ox = val_x;
            if (L->pinfo.can_subs) {
                for (int i = 0; i < SUB_COUNT; i++) {
                    const char *sl = kdown_sub_mode_label((kdown_sub_mode_t)i);
                    int sw = kbit_font_text_width(sl, sc) + 2 * pad;
                    if (ox + sw <= content_r) {
                        L->sub_pills[i] = (kbit_rect_t){ ox, opy, sw, ph };
                    }
                    ox += sw + gap;
                }
                /* Detected language pill/cycler (only when real languages were probed) */
                if (L->pinfo.sub_lang_count > 0) {
                    bool is_all = (opts_ptr->sub_lang[0] &&
                                   strcasecmp(opts_ptr->sub_lang, "all") == 0);
                    const char *base_lang = is_all ? "All" :
                        (L->peff.sub_lang_label[0] ? L->peff.sub_lang_label : L->pinfo.sub_langs[0]);
                    bool is_auto = (!is_all && L->peff.sub_lang_is_auto);
                    if (L->pinfo.sub_lang_count > 1) {
                        if (is_auto) {
                            snprintf(L->sub_lang_pill_lbl, sizeof(L->sub_lang_pill_lbl),
                                     "%s* v", base_lang);
                        } else {
                            snprintf(L->sub_lang_pill_lbl, sizeof(L->sub_lang_pill_lbl),
                                     "%s v", base_lang);
                        }
                    } else if (is_auto) {
                        snprintf(L->sub_lang_pill_lbl, sizeof(L->sub_lang_pill_lbl),
                                 "%s auto", base_lang);
                    } else {
                        snprintf(L->sub_lang_pill_lbl, sizeof(L->sub_lang_pill_lbl),
                                 "%s", base_lang);
                    }
                    int lw = kbit_font_text_width(L->sub_lang_pill_lbl, sc) + 2 * pad;
                    if (ox + lw <= content_r) {
                        L->sub_lang_btn = (kbit_rect_t){ ox, opy, lw, ph };
                    }
                    ox += lw + gap;
                }
                if (L->pinfo.selected_count > 1 &&
                    L->pinfo.subs_cand_count > 0 &&
                    L->pinfo.subs_cand_count < L->pinfo.selected_count) {
                    snprintf(L->sub_note, sizeof(L->sub_note), "(%zu/%zu)",
                             L->pinfo.subs_cand_count, L->pinfo.selected_count);
                    int snw = kbit_font_text_width(L->sub_note, sc);
                    if (ox + snw <= content_r) {
                        L->sub_note_x = ox;
                        ox += snw + gap;
                    } else {
                        L->sub_note[0] = '\0';
                    }
                }
                ox += 10 * sc;
            }

            /* Metadata toggle */
            if (!L->pinfo.can_meta && L->pinfo.meta_disabled_reason) {
                snprintf(L->meta_btn_lbl, sizeof(L->meta_btn_lbl), "[ ] Meta");
            } else {
                snprintf(L->meta_btn_lbl, sizeof(L->meta_btn_lbl), "%s",
                         L->peff.embed_metadata ? "[x] Meta" : "[ ] Meta");
            }
            int mw = kbit_font_text_width(L->meta_btn_lbl, sc) + 2 * pad;
            if (ox + mw <= content_r) {
                L->meta_toggle_btn = (kbit_rect_t){ ox, opy, mw, ph };
            }
            ox += mw + gap;

            /* Thumbnail toggle */
            if (!L->pinfo.can_thumb && L->pinfo.thumb_disabled_reason) {
                snprintf(L->thumb_btn_lbl, sizeof(L->thumb_btn_lbl),
                         "[ ] Thumb (%s)", L->pinfo.thumb_disabled_reason);
            } else {
                snprintf(L->thumb_btn_lbl, sizeof(L->thumb_btn_lbl), "%s",
                         L->peff.embed_thumbnail ? "[x] Thumb" : "[ ] Thumb");
            }
            int tw = kbit_font_text_width(L->thumb_btn_lbl, sc) + 2 * pad;
            if (ox + tw > content_r && !L->pinfo.can_thumb) {
                snprintf(L->thumb_btn_lbl, sizeof(L->thumb_btn_lbl), "[ ] Thumb");
                tw = kbit_font_text_width(L->thumb_btn_lbl, sc) + 2 * pad;
            }
            if (ox + tw <= content_r) {
                L->thumb_toggle_btn = (kbit_rect_t){ ox, opy, tw, ph };
                ox += tw + gap;
            }

            /* Clear subtle note when subtitles are genuinely absent */
            if (L->active_q != QUAL_AUDIO && !L->pinfo.can_subs &&
                L->pinfo.sub_disabled_reason) {
                snprintf(L->sub_note, sizeof(L->sub_note), "\xC2\xB7 %s",
                         L->pinfo.sub_disabled_reason);
                int nw = kbit_font_text_width(L->sub_note, sc);
                if (ox + 6 * sc + nw <= content_r) {
                    L->sub_note_x = ox + 6 * sc;
                } else {
                    L->sub_note[0] = '\0';
                }
            } else if (!L->pinfo.can_meta && L->pinfo.meta_disabled_reason && !L->sub_note[0]) {
                snprintf(L->sub_note, sizeof(L->sub_note), "\xC2\xB7 %s",
                         L->pinfo.meta_disabled_reason);
                int nw = kbit_font_text_width(L->sub_note, sc);
                if (ox + 6 * sc + nw <= content_r) {
                    L->sub_note_x = ox + 6 * sc;
                } else {
                    L->sub_note[0] = '\0';
                }
            }

            /* Save to row: live output preview + [Folder (d)] button */
            int dpy = L->pick_dir_row_y + (row_h - ph) / 2;
            int bw = kbit_font_text_width("Folder (d)", sc) + 14 * sc;
            if (bw < avail_w) {
                L->picker_dir_btn = (kbit_rect_t){ content_r - bw, dpy, bw, ph };
            }
        }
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
        hint = "Type to replace   Ctrl+A/C/X/V   Enter save   Esc cancel";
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
                if (ytdlp_quality_available((kdown_quality_t)i, L->pinfo.max_height, L->pinfo.audio_only)) {
                    avail_q++;
                }
            }
            if (avail_q < 1) avail_q = 1;
            if (L->pinfo.can_subs && L->pinfo.sub_lang_count > 1) {
                snprintf(hint_buf, sizeof(hint_buf),
                         "Space sel  1-%d qual  f fmt  c subs  g lang  m meta  t thumb  n name  d dir  Enter dl",
                         avail_q);
            } else if (L->pinfo.can_subs) {
                snprintf(hint_buf, sizeof(hint_buf),
                         "Space sel  1-%d qual  f fmt  c subs  m meta  t thumb  n rename  d dir  Enter dl",
                         avail_q);
            } else {
                snprintf(hint_buf, sizeof(hint_buf),
                         "Space sel  1-%d qual  f fmt  m meta  t thumb  n rename  d dir  Enter dl",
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
    if (st->cand_count > 0 && st->cands[0].dest_dir[0]) return st->cands[0].dest_dir;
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

    kdown_dl_opts_t prev_opts;
    kdown_dl_opts_default(&prev_opts);
    prev_opts.video_fmt = L->peff.video_fmt;
    prev_opts.audio_fmt = L->peff.audio_fmt;

    if (single) {
        const char *base = single->filename[0] ? single->filename : single->title;
        char suf[KDOWN_MAX_EXT + 2];
        ytdlp_candidate_rename_suffix_ex(single, L->active_q, &prev_opts, suf, sizeof(suf));
        bool has_suf = false;
        if (suf[0] && base && base[0]) {
            size_t bl = strlen(base), sl = strlen(suf);
            if (bl > sl && strcasecmp(base + bl - sl, suf) == 0) has_suf = true;
        }
        size_t dl = strlen(short_dir);
        const char *sep = (dl > 0 && short_dir[dl - 1] == '/') ? "" : "/";
        snprintf(out, cap, "-> %s%s%s%s",
                 short_dir, sep, (base && base[0]) ? base : "video",
                 (!has_suf && suf[0]) ? suf : "");
    } else if (sel_cnt > 1) {
        const char *ext = (L->active_q == QUAL_AUDIO)
            ? kdown_audio_fmt_ext(prev_opts.audio_fmt)
            : kdown_video_fmt_ext(prev_opts.video_fmt);
        if (ext && ext[0]) {
            snprintf(out, cap, "-> %s  (%zu files \xC2\xB7 .%s)", short_dir, sel_cnt, ext);
        } else {
            snprintf(out, cap, "-> %s  (%zu files)", short_dir, sel_cnt);
        }
    } else {
        snprintf(out, cap, "-> %s", short_dir);
    }
}

static void render_picker(kbit_ui_t *ui, const ui_layout_t *L,
                          kdown_state_t *st, char *edit_buf, size_t edit_cap,
                          int *cand_scroll_px, kdown_hit_t *hit) {
    if (st->picker_kind == DL_KIND_FILE) {
        render_picker_file(ui, L, st, edit_buf, edit_cap, hit);
        return;
    }

    kbit_canvas_t *c = &ui->canvas;
    const kbit_theme_t *t = &ui->theme;
    int sc = c->scale;
    bool has_ff = (!st->has_ffmpeg_checked) ? true : st->has_ffmpeg;

    /* 1. Compact Candidate List Header */
    kbit_draw_rect(c, (kbit_rect_t){ 0, L->pick_hdr_y, c->w, L->pick_hdr_h }, t->sub_bg);
    kbit_draw_hline(c, 0, L->pick_hdr_y + L->pick_hdr_h - sc, c->w, t->hairline, sc);

    int hty = L->pick_hdr_y + (L->pick_hdr_h - KBIT_FONT_H * sc) / 2;
    char hdr_lbl[64];
    if (st->cand_count > 1) {
        snprintf(hdr_lbl, sizeof(hdr_lbl), "Videos (%zu)", st->cand_count);
    } else if (L->pinfo.audio_only) {
        snprintf(hdr_lbl, sizeof(hdr_lbl), "Audio");
    } else {
        snprintf(hdr_lbl, sizeof(hdr_lbl), "Video");
    }
    int btns_left = c->w - L->pad_x;
    if (L->picker_name_btn.w > 0 && L->picker_name_btn.x < btns_left) {
        btns_left = L->picker_name_btn.x;
    }
    if (L->select_all_btn.w > 0 && L->select_all_btn.x < btns_left) {
        btns_left = L->select_all_btn.x;
    }
    int hdr_max = btns_left - L->pad_x - 10 * sc;
    if (hdr_max > 0) {
        kbit_draw_text_clipped(c, L->pad_x, hty, hdr_max, hdr_lbl, t->text_pri);
    }
    if (L->select_all_btn.w > 0 && st->cand_count > 1) {
        bool all_sel = (kdown_state_selected_cand_count(st) == st->cand_count);
        const char *albl = all_sel ? "None (a)" : "All (a)";
        bool ahov = reg_region(ui, "btn_select_all", albl, L->select_all_btn,
                               false, hit, HIT_SELECT_ALL_BTN, 0);
        draw_pill_btn(c, t, L->select_all_btn, albl, false, ahov, false);
    }
    if (L->picker_name_btn.w > 0 && st->cand_count > 0) {
        bool nhov = reg_region(ui, "btn_picker_name", "Rename (n)", L->picker_name_btn,
                               false, hit, HIT_PICKER_NAME_BTN, 0);
        draw_pill_btn(c, t, L->picker_name_btn, "Rename (n)", false, nhov, false);
    }

    /* 2. Scannable Candidate List */
    if (st->cand_count == 0) {
        int mid_y = L->cand_list_y + (L->cand_list_h - KBIT_FONT_H * sc) / 2;
        draw_text_centered(c, mid_y, c->w - 2 * L->pad_x, "No videos found", t->text_sec);
        *cand_scroll_px = 0;
        st->cand_scroll = 0;
    } else if (L->cand_list_h > 0 && c->w > 0) {
        kbit_rect_t list_box = { 0, L->cand_list_y, c->w, L->cand_list_h };
        kbit_rect_t prev_clip;
        push_fixed_layout(ui, list_box, &prev_clip);

        kbit_scroll_state_t lst;
        memset(&lst, 0, sizeof(lst));
        lst.scroll_px = *cand_scroll_px;
        lst.selected_idx = (int)st->cand_sel;
        kbit_scroll_list_begin(ui, "cand_list", &lst, (int)st->cand_count,
                               CAND_ROW_H, L->cand_list_h);

        kbit_layout_t *cur_lay = &ui->stack[ui->stack_depth - 1];
        int saved_parent = cur_lay->node_idx;
        cur_lay->node_idx = lst.list_node_idx;

        int vis = L->cand_row_h > 0 ? (L->cand_list_h / L->cand_row_h) : 0;
        if (vis < 1) vis = 1;
        int sb_reserve = (st->cand_count > (size_t)vis ||
                          (int64_t)st->cand_count * L->cand_row_h > L->cand_list_h) ? 8 * sc : 0;
        int content_r = c->w - L->pad_x - sb_reserve;

        for (int idx = lst.visible_first; idx < lst.visible_last; idx++) {
            size_t i = (size_t)idx;
            int ry = lst.list_rect.y + idx * L->cand_row_h - lst.scroll_px;
            int rh = L->cand_row_h;
            if (ry + rh <= lst.list_rect.y || ry >= lst.list_rect.y + lst.list_rect.h) continue;

            const kdown_candidate_t *cand = &st->cands[i];
            bool focused = (i == st->cand_sel);
            kbit_rect_t row_r = { 0, ry, c->w - sb_reserve, rh };
            int y1 = ry + 7 * sc;
            int y2 = ry + 26 * sc;
            kbit_rect_t row_hit_r = { 0, ry, c->w - sb_reserve, y2 - ry - sc };
            const char *title = cand->title[0] ? cand->title : cand->url;

            char cid[32];
            snprintf(cid, sizeof(cid), "cand_row_%zu", i);
            bool hov = reg_region_clipped(ui, cid, title, row_hit_r, lst.list_rect,
                                          false, hit, HIT_CAND_ROW, (int)i);

            if (focused) {
                kbit_draw_rect(c, row_r, t->row_sel);
                kbit_draw_vline(c, 0, ry, rh, t->accent, 2 * sc);
            } else {
                if (hov) kbit_draw_rect(c, row_r, t->row_hover);
                kbit_draw_hline(c, L->pad_x, ry + rh - sc, content_r - L->pad_x, t->row_sep, sc);
            }

            const char *chk = cand->selected ? "[x]" : "[ ]";
            kbit_draw_text(c, L->pad_x, y1, chk, cand->selected ? t->accent : t->text_dim);

            int text_x = L->pad_x + kbit_font_text_width("[x] ", sc);
            int dur_w = cand->duration[0] ? kbit_font_text_width(cand->duration, sc) : 0;
            int title_max = content_r - text_x;
            if (dur_w > 0 && dur_w + 12 * sc < title_max) {
                kbit_draw_text(c, content_r - dur_w, y1, cand->duration, t->text_sec);
                title_max -= (dur_w + 12 * sc);
            }
            kbit_draw_text_clipped(c, text_x, y1, title_max, title,
                                   cand->selected ? t->text_pri : t->text_sec);

            if (y2 + KBIT_FONT_H * sc <= ry + rh + 2 * sc) {
                /* Right-side compact status tag for subtitles/audio */
                char sub_tag[32];
                sub_tag[0] = '\0';
                if (cand->has_manual_subs) {
                    if (cand->manual_total > 1) {
                        snprintf(sub_tag, sizeof(sub_tag), "[SUB:%zu]", cand->manual_total);
                    } else {
                        snprintf(sub_tag, sizeof(sub_tag), "[SUB]");
                    }
                } else if (cand->has_auto_subs) {
                    snprintf(sub_tag, sizeof(sub_tag), "[CC auto]");
                } else if (ytdlp_candidate_is_audio_only(cand)) {
                    snprintf(sub_tag, sizeof(sub_tag), "[AUDIO]");
                }

                int detail_r = content_r;
                if (sub_tag[0]) {
                    int tag_w = kbit_font_text_width(sub_tag, sc);
                    if (tag_w + 14 * sc < detail_r - text_x) {
                        kbit_draw_text(c, detail_r - tag_w, y2, sub_tag,
                                       cand->has_manual_subs ? t->text_sec : t->text_dim);
                        detail_r -= (tag_w + 10 * sc);
                    }
                }

                char detail[256];
                ytdlp_format_candidate_detail(cand, detail, sizeof(detail));
                if (detail[0] && text_x < detail_r) {
                    char did[32];
                    snprintf(did, sizeof(did), "cand_detail_%zu", i);
                    kbit_rect_t dbox = { text_x, y2, detail_r - text_x, KBIT_FONT_H * sc };
                    place_selectable_label(ui, did, dbox, lst.list_rect, detail, t->text_dim);
                }
            }
        }

        cur_lay->node_idx = saved_parent;
        kbit_scroll_list_end(ui, &lst);
        pop_fixed_layout(ui, prev_clip);

        *cand_scroll_px = lst.scroll_px;
        st->cand_scroll = (L->cand_row_h > 0) ? (size_t)(lst.scroll_px / L->cand_row_h) : 0;
    }

    /* 3. Unified Output Settings Panel (Quality / Format / Options / Live Preview) */
    if (L->pick_out_h > 0) {
        int row_h = PICKER_OUT_ROW_H * sc;
        int content_r = c->w - L->pad_x;
        int val_x = L->pad_x + L->pick_lbl_w;

        kbit_draw_rect(c, (kbit_rect_t){ 0, L->pick_out_y, c->w, L->pick_out_h }, t->sub_bg);
        kbit_draw_hline(c, 0, L->pick_out_y, c->w, t->hairline, sc);

        /* Row 1: Output (Quality + inline Format when wide) */
        int qty = L->pick_q_row_y + (row_h - KBIT_FONT_H * sc) / 2;
        kbit_draw_text(c, L->pad_x, qty, L->pick_fmt_wrapped ? "Quality" : "Output", t->text_dim);
        for (int i = 0; i < QUAL_COUNT; i++) {
            kbit_rect_t r = L->qual_pills[i];
            if (r.w <= 0 || r.h <= 0) continue;
            const char *lbl = kdown_quality_label((kdown_quality_t)i);
            char pid[24];
            snprintf(pid, sizeof(pid), "qual_pill_%d", i);
            bool hov = reg_region(ui, pid, lbl, r, false, hit, HIT_QUALITY_PILL, i);
            draw_pill_btn(c, t, r, lbl, L->active_q == (kdown_quality_t)i, hov, false);
        }

        /* Format pills (inline separator or wrapped row) */
        if (L->pick_fmt_wrapped) {
            int fty = L->pick_fmt_row_y + (row_h - KBIT_FONT_H * sc) / 2;
            kbit_draw_text(c, L->pad_x, fty, "Format", t->text_dim);
        } else if (L->pick_fmt_sep_x > L->pad_x) {
            kbit_draw_vline(c, L->pick_fmt_sep_x, L->pick_q_row_y + 5 * sc,
                            row_h - 10 * sc, t->hairline, sc);
        }

        if (L->active_q == QUAL_AUDIO) {
            for (int i = 0; i < AUD_FMT_COUNT; i++) {
                kbit_rect_t r = L->afmt_pills[i];
                if (r.w <= 0 || r.h <= 0) continue;
                bool dis = (i != AUD_FMT_ORIG && !has_ff);
                const char *lbl = kdown_audio_fmt_label((kdown_audio_fmt_t)i);
                char aid[24];
                snprintf(aid, sizeof(aid), "afmt_pill_%d", i);
                bool hov = dis ? false : reg_region(ui, aid, lbl, r, false, hit, HIT_AUDIO_FMT_PILL, i);
                draw_pill_btn(c, t, r, lbl, L->peff.audio_fmt == (kdown_audio_fmt_t)i, hov, dis);
            }
            if (L->fmt_note[0] && L->fmt_note_x > 0) {
                int fty = L->pick_fmt_row_y + (row_h - KBIT_FONT_H * sc) / 2;
                kbit_draw_text(c, L->fmt_note_x, fty, L->fmt_note, t->amber);
            }
        } else {
            for (int i = 0; i < VID_FMT_COUNT; i++) {
                kbit_rect_t r = L->vfmt_pills[i];
                if (r.w <= 0 || r.h <= 0) continue;
                bool dis = (i != VID_FMT_AUTO && !has_ff);
                const char *lbl = kdown_video_fmt_label((kdown_video_fmt_t)i);
                char vid[24];
                snprintf(vid, sizeof(vid), "vfmt_pill_%d", i);
                bool hov = dis ? false : reg_region(ui, vid, lbl, r, false, hit, HIT_VIDEO_FMT_PILL, i);
                draw_pill_btn(c, t, r, lbl, L->peff.video_fmt == (kdown_video_fmt_t)i, hov, dis);
            }
        }

        /* Row 2: Context-sensitive Options (NO dead subtitle controls!) */
        int oty = L->pick_opts_row_y + (row_h - KBIT_FONT_H * sc) / 2;
        kbit_draw_text(c, L->pad_x, oty, "Options", t->text_dim);

        if (L->pinfo.can_subs) {
            for (int i = 0; i < SUB_COUNT; i++) {
                kbit_rect_t r = L->sub_pills[i];
                if (r.w <= 0 || r.h <= 0) continue;
                bool dis = (i == SUB_EMBED && !L->pinfo.can_embed_subs);
                const char *lbl = kdown_sub_mode_label((kdown_sub_mode_t)i);
                char sid[24];
                snprintf(sid, sizeof(sid), "sub_pill_%d", i);
                bool hov = dis ? false : reg_region(ui, sid, lbl, r, false, hit, HIT_SUB_MODE_PILL, i);
                draw_pill_btn(c, t, r, lbl, L->peff.sub_mode == (kdown_sub_mode_t)i, hov, dis);
            }
            if (L->sub_lang_btn.w > 0 && L->sub_lang_pill_lbl[0]) {
                bool clickable = (L->pinfo.sub_lang_count > 1);
                bool hov = clickable ? reg_region(ui, "btn_sub_lang", L->sub_lang_pill_lbl,
                                                  L->sub_lang_btn, false, hit, HIT_SUB_LANG_BTN, 0)
                                     : false;
                draw_pill_btn(c, t, L->sub_lang_btn, L->sub_lang_pill_lbl,
                              false, hov, !clickable);
            }
        }

        if (L->meta_toggle_btn.w > 0) {
            bool dis = !L->pinfo.can_meta;
            bool hov = dis ? false : reg_region(ui, "btn_meta_toggle", L->meta_btn_lbl,
                                                L->meta_toggle_btn, false, hit, HIT_META_TOGGLE, 0);
            draw_pill_btn(c, t, L->meta_toggle_btn, L->meta_btn_lbl,
                          L->peff.embed_metadata, hov, dis);
        }
        if (L->thumb_toggle_btn.w > 0) {
            bool dis = !L->pinfo.can_thumb;
            bool hov = dis ? false : reg_region(ui, "btn_thumb_toggle", L->thumb_btn_lbl,
                                                L->thumb_toggle_btn, false, hit, HIT_THUMB_TOGGLE, 0);
            draw_pill_btn(c, t, L->thumb_toggle_btn, L->thumb_btn_lbl,
                          L->peff.embed_thumbnail, hov, dis);
        }
        if (L->sub_note[0] && L->sub_note_x > 0) {
            kbit_draw_text(c, L->sub_note_x, oty, L->sub_note,
                           (!L->pinfo.can_meta) ? t->amber : t->text_dim);
        }

        /* Row 3: Save to / Live Output Preview (or inline Rename/Folder input) */
        int dty = L->pick_dir_row_y + (row_h - KBIT_FONT_H * sc) / 2;
        if (st->edit_target == EDIT_PICKER_NAME) {
            kbit_draw_text(c, L->pad_x, dty, "Rename", t->text_dim);
            kbit_rect_t box = { val_x, L->pick_dir_row_y + 2 * sc,
                                content_r - val_x, row_h - 4 * sc };
            place_text_input(ui, "edit_picker_name", box, edit_buf, edit_cap,
                             NULL, st->edit_suffix, true, hit);
        } else if (st->edit_target == EDIT_PICKER_DIR) {
            kbit_draw_text(c, L->pad_x, dty, "Folder", t->text_dim);
            kbit_rect_t box = { val_x, L->pick_dir_row_y + 2 * sc,
                                content_r - val_x, row_h - 4 * sc };
            place_text_input(ui, "edit_picker_dir", box, edit_buf, edit_cap,
                             NULL, NULL, false, hit);
        } else {
            kbit_draw_text(c, L->pad_x, dty, "Save to", t->text_dim);
            char preview[KDOWN_MAX_PATH + KDOWN_MAX_TITLE + 32];
            picker_format_preview_path(st, L, preview, sizeof(preview));
            int right_x = (L->picker_dir_btn.w > 0) ? L->picker_dir_btn.x : content_r;
            int pmax = right_x - val_x - 10 * sc;
            if (pmax > 0) {
                place_selectable_label(ui, "picker_preview_lbl",
                                       (kbit_rect_t){ val_x, L->pick_dir_row_y, pmax, row_h },
                                       (kbit_rect_t){ 0, L->pick_dir_row_y, c->w, row_h },
                                       preview, t->text_sec);
            }
            if (L->picker_dir_btn.w > 0) {
                bool hov = reg_region(ui, "btn_picker_dir", "Folder (d)", L->picker_dir_btn, false,
                                      hit, HIT_PICKER_DIR_BTN, 0);
                draw_pill_btn(c, t, L->picker_dir_btn, "Folder (d)", false, hov, false);
            }
        }
    }

    /* 4. Effective Summary & Action Bar */
    size_t sel_cnt = kdown_state_selected_cand_count(st);
    char summary[160];
    kdown_dl_opts_summary_eff(L->active_q, &L->peff, summary, sizeof(summary));
    char info[224];
    if (st->cand_count > 1) {
        snprintf(info, sizeof(info), "%zu/%zu sel \xC2\xB7 %s",
                 sel_cnt, st->cand_count, summary);
    } else {
        snprintf(info, sizeof(info), "%zu sel \xC2\xB7 %s",
                 sel_cnt, summary);
    }
    render_picker_footer(ui, L, st, info, sel_cnt > 0, hit);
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
