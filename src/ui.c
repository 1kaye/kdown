#include "ui.h"
#include "font.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

/* Ultra-minimalist pure-black kimv aesthetic palette (0x00RRGGBB) */
#define COL_BG          0x000000u
#define COL_BAR_BG      0x0A0A0Au
#define COL_SUB_BG      0x050505u
#define COL_HAIRLINE    0x1F1F1Fu
#define COL_ROW_SEP     0x121212u
#define COL_ROW_SEL     0x161616u
#define COL_ACCENT_BAR  0xFFFFFFu
#define COL_HOVER_BG    0x181818u
#define COL_PILL_BG     0x111111u
#define COL_PILL_HOVER  0x1C1C1Cu
#define COL_PILL_BDR    0x282828u
#define COL_PILL_ACT_BG 0xE6E6E6u
#define COL_PILL_ACT_FG 0x000000u
#define COL_BTN_DIS_BG  0x161616u
#define COL_BTN_DIS_FG  0x555555u
#define COL_TEXT_PRI    0xE6E6E6u
#define COL_TEXT_SEC    0x787878u
#define COL_TEXT_DIM    0x565656u
#define COL_TRACK_BG    0x1C1C1Cu
#define COL_PROG_RUN    0xDCDCDCu
#define COL_PROG_QUEUE  0x4A4A4Au
#define COL_PROG_DONE   0x6EC87Au
#define COL_PROG_ERR    0xE06C6Cu
#define COL_PROG_CANCEL 0x525252u
#define COL_SCROLL_TRK  0x0E0E0Eu
#define COL_SCROLL_THM  0x2E2E2Eu
#define COL_INPUT_BG    0x141414u
#define COL_INPUT_BDR   0x4A4A4Au

/* Base logical layout metrics (multiplied by clamped integer scale) */
#define TOP_BAR_H       32
#define BOT_BAR_H       24
#define PAD_X           14
#define DL_ROW_H        58
#define PICKER_HDR_H    44
#define PICKER_ACT_H    40
#define CAND_ROW_H      44

typedef struct {
    int x;
    int y;
    int w;
    int h;
} rect_t;

typedef struct {
    uint32_t *px;
    int w;
    int h;
    int stride;
    int sc;
} canvas_t;

typedef struct {
    int sc;
    int pad_x;
    int top_h;
    int bot_y;
    int bot_h;
    int canvas_y;
    int canvas_h;

    rect_t dir_rect;

    /* MODE_DOWNLOADS */
    int dl_list_y;
    int dl_list_h;
    int dl_row_h;

    /* MODE_PROBING */
    rect_t probe_cancel_btn;

    /* MODE_PICKER */
    int pick_hdr_y;
    int pick_hdr_h;
    rect_t qual_pills[QUAL_COUNT];
    int cand_list_y;
    int cand_list_h;
    int cand_row_h;
    int pick_act_y;
    int pick_act_h;
    rect_t dl_btn;
    rect_t cancel_btn;
} ui_layout_t;

static bool rect_contains(rect_t r, int x, int y) {
    return r.w > 0 && r.h > 0 &&
           x >= r.x && x < r.x + r.w &&
           y >= r.y && y < r.y + r.h;
}

static void fill_rect(const canvas_t *c, int x, int y, int w, int h, uint32_t rgb) {
    if (!c->px || w <= 0 || h <= 0) return;
    int x0 = x < 0 ? 0 : x;
    int y0 = y < 0 ? 0 : y;
    int x1 = x + w;
    int y1 = y + h;
    if (x1 > c->w) x1 = c->w;
    if (y1 > c->h) y1 = c->h;
    if (x0 >= x1 || y0 >= y1) return;

    uint32_t col = 0xFF000000u | (rgb & 0x00FFFFFFu);
    for (int py = y0; py < y1; py++) {
        uint32_t *row = c->px + (size_t)py * (size_t)c->stride;
        for (int px = x0; px < x1; px++) {
            row[px] = col;
        }
    }
}

static void stroke_rect(const canvas_t *c, rect_t r, int t, uint32_t rgb) {
    if (r.w <= 0 || r.h <= 0 || t <= 0) return;
    fill_rect(c, r.x, r.y, r.w, t, rgb);
    fill_rect(c, r.x, r.y + r.h - t, r.w, t, rgb);
    fill_rect(c, r.x, r.y, t, r.h, rgb);
    fill_rect(c, r.x + r.w - t, r.y, t, r.h, rgb);
}

static void draw_glyph(const canvas_t *c, int x, int y, uint32_t cp, uint32_t rgb) {
    int sc = c->sc;
    int gw = FONT_W * sc;
    int gh = FONT_H * sc;
    if (x >= c->w || y >= c->h || x + gw <= 0 || y + gh <= 0) return;

    const uint8_t *glyph = font_glyph(cp);
    uint32_t col = 0xFF000000u | (rgb & 0x00FFFFFFu);

    for (int row = 0; row < FONT_H; row++) {
        uint8_t bits = glyph[row];
        if (!bits) continue;
        int py0 = y + row * sc;
        int py1 = py0 + sc;
        if (py1 <= 0 || py0 >= c->h) continue;
        if (py0 < 0) py0 = 0;
        if (py1 > c->h) py1 = c->h;

        for (int col_i = 0; col_i < FONT_W; col_i++) {
            if (!(bits & (uint8_t)(0x80u >> col_i))) continue;
            int px0 = x + col_i * sc;
            int px1 = px0 + sc;
            if (px1 <= 0 || px0 >= c->w) continue;
            if (px0 < 0) px0 = 0;
            if (px1 > c->w) px1 = c->w;

            for (int py = py0; py < py1; py++) {
                uint32_t *dst = c->px + (size_t)py * (size_t)c->stride;
                for (int px = px0; px < px1; px++) {
                    dst[px] = col;
                }
            }
        }
    }
}

static int draw_text(const canvas_t *c, int x, int y, const char *s, uint32_t rgb) {
    if (!s) return x;
    int adv = FONT_W * c->sc;
    int cx = x;
    const char *p = s;
    uint32_t cp;
    while ((cp = font_utf8_next(&p)) != 0) {
        if (cx < c->w && cx + adv > 0) {
            draw_glyph(c, cx, y, cp, rgb);
        }
        cx += adv;
    }
    return cx;
}

static int draw_text_clipped(const canvas_t *c, int x, int y, int max_w,
                             const char *s, uint32_t rgb) {
    if (!s || max_w <= 0) return x;
    int adv = FONT_W * c->sc;
    int max_chars = max_w / adv;
    if (max_chars <= 0) return x;

    int total = font_char_count(s);
    if (total <= max_chars) {
        return draw_text(c, x, y, s, rgb);
    }

    int cx = x;
    if (max_chars <= 3) {
        for (int i = 0; i < max_chars; i++) {
            draw_glyph(c, cx, y, '.', rgb);
            cx += adv;
        }
        return cx;
    }

    const char *p = s;
    int keep = max_chars - 3;
    for (int i = 0; i < keep; i++) {
        uint32_t cp = font_utf8_next(&p);
        if (!cp) break;
        draw_glyph(c, cx, y, cp, rgb);
        cx += adv;
    }
    for (int i = 0; i < 3; i++) {
        draw_glyph(c, cx, y, '.', rgb);
        cx += adv;
    }
    return cx;
}

static void draw_text_centered(const canvas_t *c, int y, int max_w,
                               const char *s, uint32_t rgb) {
    if (!s || max_w <= 0) return;
    int tw = font_text_width(s, c->sc);
    if (tw > max_w) tw = max_w;
    int x = (c->w - tw) / 2;
    draw_text_clipped(c, x, y, max_w, s, rgb);
}

static void draw_scrollbar(const canvas_t *c, int y, int h,
                           size_t total, size_t visible, size_t scroll) {
    if (total <= visible || visible == 0 || h <= 0) return;
    int sc = c->sc;
    int sb_w = 3 * sc;
    int sb_x = c->w - sb_w - 2 * sc;
    if (sb_x < 0) return;

    fill_rect(c, sb_x, y + 2 * sc, sb_w, h - 4 * sc, COL_SCROLL_TRK);

    int track_h = h - 4 * sc;
    if (track_h < 8 * sc) return;

    int thumb_h = (int)(((int64_t)track_h * (int64_t)visible) / (int64_t)total);
    if (thumb_h < 18 * sc) thumb_h = 18 * sc;
    if (thumb_h > track_h) thumb_h = track_h;

    size_t max_scroll = total - visible;
    size_t clamped = scroll > max_scroll ? max_scroll : scroll;
    int thumb_y = y + 2 * sc;
    if (max_scroll > 0 && track_h > thumb_h) {
        thumb_y += (int)(((int64_t)(track_h - thumb_h) * (int64_t)clamped) /
                         (int64_t)max_scroll);
    }
    fill_rect(c, sb_x, thumb_y, sb_w, thumb_h, COL_SCROLL_THM);
}

/* Compute exact shared layout for both ui_render and ui_hit_test. */
static void compute_layout(ui_layout_t *L, int w, int h, int scale,
                           const kdown_state_t *st) {
    memset(L, 0, sizeof(*L));
    int sc = font_clamp_scale(scale);
    L->sc = sc;
    L->pad_x = PAD_X * sc;
    L->top_h = TOP_BAR_H * sc;
    L->bot_h = BOT_BAR_H * sc;
    if (L->top_h + L->bot_h > h) {
        L->top_h = h / 2;
        L->bot_h = h - L->top_h;
    }
    L->bot_y = h - L->bot_h;
    L->canvas_y = L->top_h;
    L->canvas_h = L->bot_y - L->canvas_y;
    if (L->canvas_h < 0) L->canvas_h = 0;

    /* Top bar Dir: clickable region (right side of top bar) */
    int brand_w = font_text_width("kdown", sc);
    int dir_min_x = L->pad_x + brand_w + 18 * sc;
    int dir_max_w = w - L->pad_x - dir_min_x;
    if (dir_max_w > 0) {
        int want_w;
        if (st && st->dir_editing) {
            want_w = dir_max_w;
        } else {
            const char *d = (st && st->download_dir[0]) ? st->download_dir : "~";
            want_w = font_text_width("Dir: ", sc) + font_text_width(d, sc) + 14 * sc;
            if (want_w > dir_max_w) want_w = dir_max_w;
        }
        L->dir_rect.w = want_w;
        L->dir_rect.h = L->top_h - 6 * sc;
        if (L->dir_rect.h < 1) L->dir_rect.h = L->top_h;
        L->dir_rect.x = w - L->pad_x - L->dir_rect.w;
        L->dir_rect.y = (L->top_h - L->dir_rect.h) / 2;
    }

    /* MODE_DOWNLOADS list bounds */
    L->dl_list_y = L->canvas_y;
    L->dl_list_h = L->canvas_h;
    L->dl_row_h = DL_ROW_H * sc;

    /* MODE_PROBING cancel button */
    {
        int btn_w = font_text_width("Cancel", sc) + 24 * sc;
        int btn_h = 26 * sc;
        int cy = L->canvas_y + L->canvas_h / 2 + 42 * sc;
        L->probe_cancel_btn = (rect_t){
            .x = (w - btn_w) / 2,
            .y = cy,
            .w = btn_w,
            .h = btn_h
        };
    }

    /* MODE_PICKER geometry */
    L->pick_hdr_y = L->canvas_y;
    L->pick_hdr_h = PICKER_HDR_H * sc;
    L->pick_act_h = PICKER_ACT_H * sc;
    if (L->pick_hdr_h + L->pick_act_h > L->canvas_h) {
        L->pick_hdr_h = L->canvas_h / 2;
        L->pick_act_h = L->canvas_h - L->pick_hdr_h;
    }
    L->pick_act_y = L->bot_y - L->pick_act_h;
    L->cand_list_y = L->pick_hdr_y + L->pick_hdr_h;
    L->cand_list_h = L->pick_act_y - L->cand_list_y;
    if (L->cand_list_h < 0) L->cand_list_h = 0;
    L->cand_row_h = CAND_ROW_H * sc;

    /* Quality pills right-aligned in picker header */
    int pill_h = 24 * sc;
    int pill_y = L->pick_hdr_y + (L->pick_hdr_h - pill_h) / 2;
    int pill_gap = 6 * sc;
    int pill_pad = 8 * sc;
    int total_pills_w = 0;
    int pill_ws[QUAL_COUNT];
    for (int i = 0; i < QUAL_COUNT; i++) {
        const char *lbl = kdown_quality_label((kdown_quality_t)i);
        pill_ws[i] = font_text_width(lbl, sc) + 2 * pill_pad;
        total_pills_w += pill_ws[i];
        if (i + 1 < QUAL_COUNT) total_pills_w += pill_gap;
    }
    int px = w - L->pad_x - total_pills_w;
    if (px < L->pad_x) px = L->pad_x;
    for (int i = 0; i < QUAL_COUNT; i++) {
        L->qual_pills[i] = (rect_t){
            .x = px,
            .y = pill_y,
            .w = pill_ws[i],
            .h = pill_h
        };
        px += pill_ws[i] + pill_gap;
    }

    /* Picker action buttons right-aligned in bottom action strip */
    int btn_h = 26 * sc;
    int btn_y = L->pick_act_y + (L->pick_act_h - btn_h) / 2;
    int dl_w = font_text_width("Download", sc) + 24 * sc;
    int can_w = font_text_width("Cancel", sc) + 20 * sc;
    L->dl_btn = (rect_t){
        .x = w - L->pad_x - dl_w,
        .y = btn_y,
        .w = dl_w,
        .h = btn_h
    };
    L->cancel_btn = (rect_t){
        .x = L->dl_btn.x - 8 * sc - can_w,
        .y = btn_y,
        .w = can_w,
        .h = btn_h
    };
}

int ui_visible_rows(int h, int scale, kdown_mode_t mode) {
    ui_layout_t L;
    compute_layout(&L, 800, h, scale, NULL);
    if (mode == MODE_PICKER) {
        if (L.cand_row_h <= 0 || L.cand_list_h <= 0) return 0;
        return L.cand_list_h / L.cand_row_h;
    }
    if (mode == MODE_DOWNLOADS) {
        if (L.dl_row_h <= 0 || L.dl_list_h <= 0) return 0;
        return L.dl_list_h / L.dl_row_h;
    }
    return 0;
}

static void render_top_bar(const canvas_t *c, const ui_layout_t *L,
                           const kdown_state_t *st) {
    int sc = c->sc;
    fill_rect(c, 0, 0, c->w, L->top_h, COL_BAR_BG);
    fill_rect(c, 0, L->top_h - sc, c->w, sc, COL_HAIRLINE);

    int ty = (L->top_h - FONT_H * sc) / 2;
    draw_text(c, L->pad_x, ty, "kdown", COL_TEXT_PRI);

    if (L->dir_rect.w <= 0) return;

    if (st->dir_editing) {
        fill_rect(c, L->dir_rect.x, L->dir_rect.y,
                  L->dir_rect.w, L->dir_rect.h, COL_INPUT_BG);
        stroke_rect(c, L->dir_rect, sc, COL_INPUT_BDR);

        int ix = L->dir_rect.x + 6 * sc;
        int avail = L->dir_rect.w - 12 * sc;
        int lbl_w = font_text_width("Dir: ", sc);
        draw_text(c, ix, ty, "Dir: ", COL_TEXT_SEC);

        int path_x = ix + lbl_w;
        int path_w = avail - lbl_w;
        if (path_w > FONT_W * sc) {
            int max_chars = path_w / (FONT_W * sc);
            size_t len = strlen(st->dir_buf);
            size_t cur = st->dir_cursor <= len ? st->dir_cursor : len;

            /* Keep cursor visible if path is longer than box */
            size_t start = 0;
            if ((int)cur >= max_chars) {
                start = cur - (size_t)(max_chars - 1);
            }
            const char *slice = st->dir_buf + start;
            int drawn_chars = 0;
            int cx = path_x;
            const char *p = slice;
            uint32_t cp;
            while (drawn_chars < max_chars && (cp = font_utf8_next(&p)) != 0) {
                draw_glyph(c, cx, ty, cp, COL_TEXT_PRI);
                cx += FONT_W * sc;
                drawn_chars++;
            }

            /* Crisp 2px vertical cursor */
            int cur_col = (int)(cur - start);
            if (cur_col < 0) cur_col = 0;
            if (cur_col > max_chars) cur_col = max_chars;
            int cur_x = path_x + cur_col * FONT_W * sc;
            fill_rect(c, cur_x, ty + 1 * sc, 2 * sc, (FONT_H - 2) * sc, COL_ACCENT_BAR);
        }
    } else {
        if (st->hover_dir) {
            fill_rect(c, L->dir_rect.x, L->dir_rect.y,
                      L->dir_rect.w, L->dir_rect.h, COL_HOVER_BG);
        }
        int ix = L->dir_rect.x + 7 * sc;
        int avail = L->dir_rect.w - 14 * sc;
        int lbl_w = font_text_width("Dir: ", sc);
        draw_text(c, ix, ty, "Dir: ", COL_TEXT_DIM);
        const char *d = st->download_dir[0] ? st->download_dir : "~";
        draw_text_clipped(c, ix + lbl_w, ty, avail - lbl_w, d,
                          st->hover_dir ? COL_TEXT_PRI : COL_TEXT_SEC);
    }
}

static void render_bot_bar(const canvas_t *c, const ui_layout_t *L,
                           const kdown_state_t *st) {
    int sc = c->sc;
    fill_rect(c, 0, L->bot_y, c->w, L->bot_h, COL_BAR_BG);
    fill_rect(c, 0, L->bot_y, c->w, sc, COL_HAIRLINE);

    int ty = L->bot_y + (L->bot_h - FONT_H * sc) / 2;
    int max_w = c->w - 2 * L->pad_x;

    if (st->status_msg[0]) {
        draw_text_clipped(c, L->pad_x, ty, max_w, st->status_msg, COL_TEXT_PRI);
        return;
    }

    const char *hint = "";
    if (st->dir_editing) {
        hint = "Enter save path   Esc cancel";
    } else if (st->mode == MODE_DOWNLOADS) {
        hint = "Ctrl+V paste URL   d folder   x cancel/remove   j/k select   q quit";
    } else if (st->mode == MODE_PROBING) {
        hint = "Esc cancel";
    } else if (st->mode == MODE_PICKER) {
        hint = "Space toggle   1-5 quality   Enter download   j/k move   Esc cancel";
    }
    draw_text_clipped(c, L->pad_x, ty, max_w, hint, COL_TEXT_DIM);
}

static void render_downloads(const canvas_t *c, const ui_layout_t *L,
                             const kdown_state_t *st) {
    int sc = c->sc;

    if (st->dl_count == 0) {
        int mid_y = L->dl_list_y + L->dl_list_h / 2;
        int max_w = c->w - 2 * L->pad_x;
        draw_text_centered(c, mid_y - 34 * sc, max_w, "kdown", COL_TEXT_PRI);
        draw_text_centered(c, mid_y - 6 * sc, max_w,
                           "Press Super+Alt+D in Firefox or Ctrl+V to paste URL",
                           COL_TEXT_SEC);
        draw_text_centered(c, mid_y + 18 * sc, max_w,
                           "Press d to change download folder",
                           COL_TEXT_DIM);
        return;
    }

    int vis = L->dl_row_h > 0 ? (L->dl_list_h / L->dl_row_h) : 0;
    if (vis < 1) vis = 1;
    size_t start = st->dl_scroll;
    if (start >= st->dl_count) start = 0;

    int sb_reserve = (st->dl_count > (size_t)vis) ? 8 * sc : 0;
    int content_r = c->w - L->pad_x - sb_reserve;

    for (size_t i = start; i < st->dl_count; i++) {
        int ry = L->dl_list_y + (int)(i - start) * L->dl_row_h;
        if (ry >= L->bot_y) break;
        int rh = L->dl_row_h;
        if (ry + rh > L->bot_y) rh = L->bot_y - ry;

        const kdown_dl_t *dl = &st->dls[i];
        bool selected = (i == st->dl_sel);

        if (selected) {
            fill_rect(c, 0, ry, c->w - sb_reserve, rh, COL_ROW_SEL);
            fill_rect(c, 0, ry, 2 * sc, rh, COL_ACCENT_BAR);
        } else {
            fill_rect(c, L->pad_x, ry + rh - sc,
                      content_r - L->pad_x, sc, COL_ROW_SEP);
        }

        /* Status right text & colors */
        char status_buf[160];
        uint32_t status_col = COL_TEXT_SEC;
        uint32_t fill_col = COL_PROG_RUN;
        float pct = isfinite(dl->percent) ? dl->percent : 0.0f;
        if (pct < 0.0f) pct = 0.0f;
        if (pct > 100.0f) pct = 100.0f;

        if (dl->status == DL_DONE) {
            pct = 100.0f;
            snprintf(status_buf, sizeof(status_buf), "Done");
            status_col = COL_PROG_DONE;
            fill_col = COL_PROG_DONE;
        } else if (dl->status == DL_ERROR) {
            snprintf(status_buf, sizeof(status_buf), "Error");
            status_col = COL_PROG_ERR;
            fill_col = COL_PROG_ERR;
        } else if (dl->status == DL_CANCELLED) {
            snprintf(status_buf, sizeof(status_buf), "Cancelled");
            status_col = COL_TEXT_DIM;
            fill_col = COL_PROG_CANCEL;
        } else if (dl->status == DL_QUEUED) {
            snprintf(status_buf, sizeof(status_buf), "Queued");
            status_col = COL_TEXT_SEC;
            fill_col = COL_PROG_QUEUE;
        } else {
            /* DL_RUNNING */
            if (dl->speed_str[0] && dl->eta_str[0]) {
                snprintf(status_buf, sizeof(status_buf), "%.1f%%  %s  ETA %s",
                         (double)pct, dl->speed_str, dl->eta_str);
            } else if (dl->speed_str[0]) {
                snprintf(status_buf, sizeof(status_buf), "%.1f%%  %s",
                         (double)pct, dl->speed_str);
            } else {
                snprintf(status_buf, sizeof(status_buf), "%.1f%%", (double)pct);
            }
            status_col = COL_TEXT_PRI;
            fill_col = COL_PROG_RUN;
        }

        /* Line 1: Title + [Quality] on left, status on right */
        int y1 = ry + 8 * sc;
        int status_w = font_text_width(status_buf, sc);
        int status_x = content_r - status_w;
        if (status_x < L->pad_x) status_x = L->pad_x;
        draw_text_clipped(c, status_x, y1, content_r - status_x, status_buf, status_col);

        char qual_badge[32];
        snprintf(qual_badge, sizeof(qual_badge), "[%s]",
                 kdown_quality_label(dl->quality));
        int qual_w = font_text_width(qual_badge, sc);

        const char *title = dl->title[0] ? dl->title :
                            (dl->url[0] ? dl->url : "Untitled");
        int left_limit = status_x - 12 * sc;
        int title_max_w = left_limit - L->pad_x - qual_w - 8 * sc;
        if (title_max_w > 0) {
            int tx_end = draw_text_clipped(c, L->pad_x, y1, title_max_w, title,
                                           COL_TEXT_PRI);
            draw_text(c, tx_end + 8 * sc, y1, qual_badge, COL_TEXT_SEC);
        } else if (left_limit > L->pad_x) {
            draw_text_clipped(c, L->pad_x, y1, left_limit - L->pad_x, title,
                              COL_TEXT_PRI);
        }

        /* Progress bar: pixel-sharp 6px height */
        int bar_y = ry + 29 * sc;
        int bar_h = 6 * sc;
        int bar_w = content_r - L->pad_x;
        if (bar_w > 0 && bar_y + bar_h <= ry + rh) {
            fill_rect(c, L->pad_x, bar_y, bar_w, bar_h, COL_TRACK_BG);
            int fw = (int)((double)bar_w * ((double)pct / 100.0) + 0.5);
            if (fw < 0) fw = 0;
            if (fw > bar_w) fw = bar_w;
            if (fw > 0) {
                fill_rect(c, L->pad_x, bar_y, fw, bar_h, fill_col);
            }
        }

        /* Line 2: subtle destination / error + size */
        int y2 = ry + 39 * sc;
        if (y2 + FONT_H * sc <= ry + rh + 2 * sc) {
            int size_w = dl->size_str[0] ? font_text_width(dl->size_str, sc) : 0;
            int meta_max = content_r - L->pad_x;
            if (size_w > 0 && size_w + 12 * sc < meta_max) {
                draw_text(c, content_r - size_w, y2, dl->size_str, COL_TEXT_DIM);
                meta_max -= (size_w + 12 * sc);
            }
            if (dl->status == DL_ERROR && dl->err_msg[0]) {
                draw_text_clipped(c, L->pad_x, y2, meta_max, dl->err_msg, COL_PROG_ERR);
            } else {
                const char *meta = dl->filename[0] ? dl->filename : dl->dest_dir;
                if (meta && meta[0]) {
                    draw_text_clipped(c, L->pad_x, y2, meta_max, meta, COL_TEXT_DIM);
                }
            }
        }
    }

    draw_scrollbar(c, L->dl_list_y, L->dl_list_h, st->dl_count, (size_t)vis, start);
}

static void render_probing(const canvas_t *c, const ui_layout_t *L,
                           const kdown_state_t *st) {
    int sc = c->sc;
    int mid_y = L->canvas_y + L->canvas_h / 2;
    int max_w = c->w - 4 * L->pad_x;
    if (max_w < 0) max_w = c->w;

    draw_text_centered(c, mid_y - 44 * sc, max_w, "Fetching videos...", COL_TEXT_PRI);

    if (st->probe_url[0]) {
        draw_text_centered(c, mid_y - 16 * sc, max_w, st->probe_url, COL_TEXT_SEC);
    }
    if (st->probe_err[0]) {
        draw_text_centered(c, mid_y + 8 * sc, max_w, st->probe_err, COL_PROG_ERR);
    } else {
        draw_text_centered(c, mid_y + 8 * sc, max_w, "Esc to cancel", COL_TEXT_DIM);
    }

    /* Clean Cancel button */
    rect_t b = L->probe_cancel_btn;
    if (b.y + b.h < L->bot_y) {
        fill_rect(c, b.x, b.y, b.w, b.h, COL_PILL_BG);
        stroke_rect(c, b, sc, COL_PILL_BDR);
        int tx = b.x + (b.w - font_text_width("Cancel", sc)) / 2;
        int ty = b.y + (b.h - FONT_H * sc) / 2;
        draw_text(c, tx, ty, "Cancel", COL_TEXT_SEC);
    }
}

static void render_picker(const canvas_t *c, const ui_layout_t *L,
                          const kdown_state_t *st) {
    int sc = c->sc;

    /* Picker header strip: title + quality pills */
    fill_rect(c, 0, L->pick_hdr_y, c->w, L->pick_hdr_h, COL_SUB_BG);
    fill_rect(c, 0, L->pick_hdr_y + L->pick_hdr_h - sc, c->w, sc, COL_HAIRLINE);

    int hty = L->pick_hdr_y + (L->pick_hdr_h - FONT_H * sc) / 2;
    int hdr_left_max = L->qual_pills[0].x - L->pad_x - 12 * sc;
    if (hdr_left_max > 0) {
        draw_text_clipped(c, L->pad_x, hty, hdr_left_max,
                          "Select video(s) to download", COL_TEXT_PRI);
    }

    for (int i = 0; i < QUAL_COUNT; i++) {
        rect_t r = L->qual_pills[i];
        bool active = (st->quality == (kdown_quality_t)i);
        bool hovered = (st->hover_quality == i);

        uint32_t bg = active ? COL_PILL_ACT_BG :
                      (hovered ? COL_PILL_HOVER : COL_PILL_BG);
        uint32_t fg = active ? COL_PILL_ACT_FG :
                      (hovered ? COL_TEXT_PRI : COL_TEXT_SEC);

        fill_rect(c, r.x, r.y, r.w, r.h, bg);
        if (!active) stroke_rect(c, r, sc, COL_PILL_BDR);

        const char *lbl = kdown_quality_label((kdown_quality_t)i);
        int tx = r.x + (r.w - font_text_width(lbl, sc)) / 2;
        int ty = r.y + (r.h - FONT_H * sc) / 2;
        draw_text(c, tx, ty, lbl, fg);
    }

    /* Scrollable candidate rows */
    int vis = L->cand_row_h > 0 ? (L->cand_list_h / L->cand_row_h) : 0;
    if (vis < 1) vis = 1;

    if (st->cand_count == 0) {
        int mid_y = L->cand_list_y + (L->cand_list_h - FONT_H * sc) / 2;
        draw_text_centered(c, mid_y, c->w - 2 * L->pad_x,
                           "No videos found", COL_TEXT_SEC);
    } else {
        size_t start = st->cand_scroll;
        if (start >= st->cand_count) start = 0;
        int sb_reserve = (st->cand_count > (size_t)vis) ? 8 * sc : 0;
        int content_r = c->w - L->pad_x - sb_reserve;

        for (size_t i = start; i < st->cand_count; i++) {
            int ry = L->cand_list_y + (int)(i - start) * L->cand_row_h;
            if (ry >= L->pick_act_y) break;
            int rh = L->cand_row_h;
            if (ry + rh > L->pick_act_y) rh = L->pick_act_y - ry;

            const kdown_candidate_t *cand = &st->cands[i];
            bool focused = (i == st->cand_sel);

            if (focused) {
                fill_rect(c, 0, ry, c->w - sb_reserve, rh, COL_ROW_SEL);
                fill_rect(c, 0, ry, 2 * sc, rh, COL_ACCENT_BAR);
            } else {
                fill_rect(c, L->pad_x, ry + rh - sc,
                          content_r - L->pad_x, sc, COL_ROW_SEP);
            }

            int y1 = ry + 6 * sc;
            int y2 = ry + 24 * sc;

            /* Checkbox [x] / [ ] */
            const char *chk = cand->selected ? "[x]" : "[ ]";
            int chk_x = L->pad_x;
            draw_text(c, chk_x, y1, chk,
                      cand->selected ? COL_ACCENT_BAR : COL_TEXT_DIM);

            int text_x = chk_x + font_text_width("[x] ", sc);
            int dur_w = cand->duration[0] ? font_text_width(cand->duration, sc) : 0;
            int title_max = content_r - text_x;
            if (dur_w > 0 && dur_w + 12 * sc < title_max) {
                draw_text(c, content_r - dur_w, y1, cand->duration, COL_TEXT_SEC);
                title_max -= (dur_w + 12 * sc);
            }

            const char *title = cand->title[0] ? cand->title : cand->url;
            draw_text_clipped(c, text_x, y1, title_max, title,
                              cand->selected ? COL_TEXT_PRI : COL_TEXT_SEC);

            /* Line 2: subtle source / format / url */
            if (y2 + FONT_H * sc <= ry + rh + 2 * sc) {
                const char *src_tag = (cand->source == CAND_SRC_DOM) ? "dom" :
                                      (cand->source == CAND_SRC_PAGE ? "page" : "yt-dlp");
                int sx = draw_text(c, text_x, y2, src_tag, COL_TEXT_DIM);
                const char *detail = cand->format_summary[0] ? cand->format_summary : cand->url;
                if (detail && detail[0] && sx + 12 * sc < content_r) {
                    draw_text_clipped(c, sx + 12 * sc, y2,
                                      content_r - (sx + 12 * sc), detail, COL_TEXT_DIM);
                }
            }
        }

        draw_scrollbar(c, L->cand_list_y, L->cand_list_h,
                       st->cand_count, (size_t)vis, start);
    }

    /* Picker action footer strip */
    fill_rect(c, 0, L->pick_act_y, c->w, L->pick_act_h, COL_SUB_BG);
    fill_rect(c, 0, L->pick_act_y, c->w, sc, COL_HAIRLINE);

    size_t sel_cnt = kdown_state_selected_cand_count(st);
    char info[96];
    snprintf(info, sizeof(info), "%zu selected  (%zu found)  [%s]",
             sel_cnt, st->cand_count, kdown_quality_label(st->quality));
    int aty = L->pick_act_y + (L->pick_act_h - FONT_H * sc) / 2;
    int info_max = L->cancel_btn.x - L->pad_x - 10 * sc;
    if (info_max > 0) {
        draw_text_clipped(c, L->pad_x, aty, info_max, info, COL_TEXT_SEC);
    }

    /* Cancel button */
    {
        rect_t b = L->cancel_btn;
        fill_rect(c, b.x, b.y, b.w, b.h, COL_PILL_BG);
        stroke_rect(c, b, sc, COL_PILL_BDR);
        int tx = b.x + (b.w - font_text_width("Cancel", sc)) / 2;
        int ty = b.y + (b.h - FONT_H * sc) / 2;
        draw_text(c, tx, ty, "Cancel", COL_TEXT_SEC);
    }

    /* Download button */
    {
        rect_t b = L->dl_btn;
        bool enabled = (sel_cnt > 0);
        uint32_t bg = !enabled ? COL_BTN_DIS_BG :
                      (st->hover_dl_btn ? COL_ACCENT_BAR : COL_PILL_ACT_BG);
        uint32_t fg = enabled ? COL_PILL_ACT_FG : COL_BTN_DIS_FG;
        fill_rect(c, b.x, b.y, b.w, b.h, bg);
        if (!enabled) stroke_rect(c, b, sc, COL_PILL_BDR);
        int tx = b.x + (b.w - font_text_width("Download", sc)) / 2;
        int ty = b.y + (b.h - FONT_H * sc) / 2;
        draw_text(c, tx, ty, "Download", fg);
    }
}

void ui_render(uint32_t *px, int w, int h, int stride_px, int scale,
               const kdown_state_t *st) {
    if (!px || w <= 0 || h <= 0 || stride_px < w || !st) return;

    int sc = font_clamp_scale(scale);
    canvas_t c = { .px = px, .w = w, .h = h, .stride = stride_px, .sc = sc };
    ui_layout_t L;
    compute_layout(&L, w, h, sc, st);

    /* Pure black canvas background */
    fill_rect(&c, 0, 0, w, h, COL_BG);

    render_top_bar(&c, &L, st);

    switch (st->mode) {
    case MODE_DOWNLOADS:
        render_downloads(&c, &L, st);
        break;
    case MODE_PROBING:
        render_probing(&c, &L, st);
        break;
    case MODE_PICKER:
        render_picker(&c, &L, st);
        break;
    }

    render_bot_bar(&c, &L, st);
}

kdown_hit_t ui_hit_test(int w, int h, int scale, const kdown_state_t *st,
                        int x, int y) {
    kdown_hit_t none = { .kind = HIT_NONE, .index = -1 };
    if (w <= 0 || h <= 0 || !st || x < 0 || y < 0 || x >= w || y >= h) {
        return none;
    }

    ui_layout_t L;
    compute_layout(&L, w, h, scale, st);

    if (rect_contains(L.dir_rect, x, y)) {
        return (kdown_hit_t){ .kind = HIT_DIR_BAR, .index = 0 };
    }

    if (st->mode == MODE_DOWNLOADS) {
        if (y >= L.dl_list_y && y < L.dl_list_y + L.dl_list_h &&
            L.dl_row_h > 0 && st->dl_count > 0) {
            size_t start = st->dl_scroll < st->dl_count ? st->dl_scroll : 0;
            size_t row = start + (size_t)((y - L.dl_list_y) / L.dl_row_h);
            if (row < st->dl_count) {
                return (kdown_hit_t){ .kind = HIT_DL_ROW, .index = (int)row };
            }
        }
        return none;
    }

    if (st->mode == MODE_PROBING) {
        if (rect_contains(L.probe_cancel_btn, x, y)) {
            return (kdown_hit_t){ .kind = HIT_CANCEL_BTN, .index = 0 };
        }
        return none;
    }

    if (st->mode == MODE_PICKER) {
        for (int i = 0; i < QUAL_COUNT; i++) {
            if (rect_contains(L.qual_pills[i], x, y)) {
                return (kdown_hit_t){ .kind = HIT_QUALITY_PILL, .index = i };
            }
        }
        if (rect_contains(L.dl_btn, x, y)) {
            return (kdown_hit_t){ .kind = HIT_DOWNLOAD_BTN, .index = 0 };
        }
        if (rect_contains(L.cancel_btn, x, y)) {
            return (kdown_hit_t){ .kind = HIT_CANCEL_BTN, .index = 0 };
        }
        if (y >= L.cand_list_y && y < L.cand_list_y + L.cand_list_h &&
            L.cand_row_h > 0 && st->cand_count > 0) {
            size_t start = st->cand_scroll < st->cand_count ? st->cand_scroll : 0;
            size_t row = start + (size_t)((y - L.cand_list_y) / L.cand_row_h);
            if (row < st->cand_count) {
                return (kdown_hit_t){ .kind = HIT_CAND_ROW, .index = (int)row };
            }
        }
    }

    return none;
}
