#include "ui.h"
#include "font.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Ultra-minimalist pure-black kimv aesthetic palette (0x00RRGGBB) */
#define COL_BG          0x000000u
#define COL_BAR_BG      0x0A0A0Au
#define COL_SUB_BG      0x050505u
#define COL_HAIRLINE    0x1F1F1Fu
#define COL_ROW_SEP     0x121212u
#define COL_ROW_SEL     0x161616u
#define COL_ROW_HOVER   0x0F0F0Fu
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

/* Restrained semantic privacy / status accents */
#define COL_GREEN       0x6EC87Au
#define COL_GREEN_BG    0x0B1A0Du
#define COL_GREEN_BDR   0x234A28u
#define COL_AMBER       0xE0B054u
#define COL_AMBER_BG    0x1C1508u
#define COL_AMBER_BDR   0x4F3B16u
#define COL_RED         0xE06C6Cu
#define COL_RED_BG      0x1D0C0Cu
#define COL_RED_BDR     0x542222u

/* Base logical layout metrics (multiplied by clamped integer scale) */
#define TOP_BAR_H       32
#define BOT_BAR_H       24
#define PAD_X           14
#define DL_ROW_H        58
#define PICKER_HDR_H    44
#define PICKER_DIR_H    30
#define PICKER_ACT_H    40
#define CAND_ROW_H      44
#define FILE_ROW_H      36
#define SETTINGS_TOP_H  34
#define SET_HDR_H       24
#define SET_ROW_H       30
#define SET_MAX_ROWS    (SET_ROW_EXT_BASE + KDOWN_MAX_EXT_RULES + 1)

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
    char label[24];
    uint32_t fg;
    uint32_t bg;
    uint32_t bdr;
} privacy_badge_t;

typedef struct {
    int sc;
    int pad_x;
    int top_h;
    int bot_y;
    int bot_h;
    int canvas_y;
    int canvas_h;

    rect_t privacy_rect;
    rect_t settings_btn;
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
    int pick_dir_y;
    int pick_dir_h;
    rect_t picker_dir_btn;
    rect_t file_dir_edit_box;
    int cand_list_y;
    int cand_list_h;
    int cand_row_h;
    int pick_act_y;
    int pick_act_h;
    rect_t dl_btn;
    rect_t cancel_btn;

    /* MODE_SETTINGS */
    int set_top_y;
    int set_top_h;
    int set_list_y;
    int set_list_h;
    int set_hdr_h;
    int set_row_h;
} ui_layout_t;

static bool rect_contains(rect_t r, int x, int y) {
    return r.w > 0 && r.h > 0 &&
           x >= r.x && x < r.x + r.w &&
           y >= r.y && y < r.y + r.h;
}

static bool is_top_dir_editing(const kdown_state_t *st) {
    return st && (st->dir_editing || st->edit_target == EDIT_TOP_DIR);
}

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

static privacy_badge_t compute_privacy_badge(const kdown_state_t *st) {
    kdown_privacy_mode_t mode = st ? st->settings.privacy.mode : PRIV_TOR;
    bool ok = st ? st->privacy_proxy_ok : false;
    bool strict = st ? st->settings.privacy.strict_privacy : true;
    privacy_badge_t b;
    memset(&b, 0, sizeof(b));

    if (mode == PRIV_TOR) {
        if (ok) {
            snprintf(b.label, sizeof(b.label), "[TOR]");
            b.fg = COL_GREEN; b.bg = COL_GREEN_BG; b.bdr = COL_GREEN_BDR;
            return b;
        }
        if (st && st->tor_starting) {
            int pct = st->tor_bootstrap_pct;
            if (pct < 0) pct = 0;
            if (pct > 99) pct = 99;
            snprintf(b.label, sizeof(b.label), "[TOR %d%%]", pct);
            b.fg = COL_AMBER; b.bg = COL_AMBER_BG; b.bdr = COL_AMBER_BDR;
            return b;
        }
        snprintf(b.label, sizeof(b.label), "[TOR:OFF]");
        if (strict) {
            b.fg = COL_RED; b.bg = COL_RED_BG; b.bdr = COL_RED_BDR;
        } else {
            b.fg = COL_AMBER; b.bg = COL_AMBER_BG; b.bdr = COL_AMBER_BDR;
        }
        return b;
    }
    if (mode == PRIV_PROXY) {
        bool has_url = st && st->settings.privacy.proxy_url[0] != '\0';
        if (ok && has_url) {
            snprintf(b.label, sizeof(b.label), "[PROXY]");
            b.fg = COL_AMBER; b.bg = COL_AMBER_BG; b.bdr = COL_AMBER_BDR;
            return b;
        }
        snprintf(b.label, sizeof(b.label), "[PROXY:OFF]");
        if (strict) {
            b.fg = COL_RED; b.bg = COL_RED_BG; b.bdr = COL_RED_BDR;
        } else {
            b.fg = COL_AMBER; b.bg = COL_AMBER_BG; b.bdr = COL_AMBER_BDR;
        }
        return b;
    }
    snprintf(b.label, sizeof(b.label), "[DOH]");
    b.fg = COL_AMBER; b.bg = COL_AMBER_BG; b.bdr = COL_AMBER_BDR;
    return b;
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

/* Crisp inline single-line text box with UTF-8 horizontal scroll & 2px cursor */
static void draw_inline_input(const canvas_t *c, rect_t box, const char *prefix,
                              const char *buf, size_t cursor) {
    if (box.w <= 0 || box.h <= 0) return;
    int sc = c->sc;
    fill_rect(c, box.x, box.y, box.w, box.h, COL_INPUT_BG);
    stroke_rect(c, box, sc, COL_INPUT_BDR);

    int ty = box.y + (box.h - FONT_H * sc) / 2;
    int ix = box.x + 6 * sc;
    int avail = box.w - 12 * sc;
    if (avail <= 0) return;

    int prefix_w = 0;
    if (prefix && prefix[0]) {
        prefix_w = font_text_width(prefix, sc);
        if (prefix_w < avail - 2 * FONT_W * sc) {
            draw_text(c, ix, ty, prefix, COL_TEXT_SEC);
        } else {
            prefix_w = 0;
        }
    }

    int text_x = ix + prefix_w;
    int text_w = avail - prefix_w;
    int adv = FONT_W * sc;
    int max_chars = text_w / adv;
    if (max_chars <= 0) return;

    const char *s = buf ? buf : "";
    size_t len = strlen(s);
    size_t cur = cursor <= len ? cursor : len;

    /* Count UTF-8 codepoints before cursor */
    int cur_chars = 0;
    {
        const char *p = s;
        const char *end = s + cur;
        while (p < end && *p) {
            (void)font_utf8_next(&p);
            cur_chars++;
        }
    }

    int skip_chars = 0;
    if (cur_chars >= max_chars) {
        skip_chars = cur_chars - (max_chars - 1);
    }

    const char *p = s;
    for (int i = 0; i < skip_chars && *p; i++) {
        (void)font_utf8_next(&p);
    }

    int drawn = 0;
    int cx = text_x;
    uint32_t cp;
    while (drawn < max_chars && (cp = font_utf8_next(&p)) != 0) {
        draw_glyph(c, cx, ty, cp, COL_TEXT_PRI);
        cx += adv;
        drawn++;
    }

    int cur_col = cur_chars - skip_chars;
    if (cur_col < 0) cur_col = 0;
    if (cur_col > max_chars) cur_col = max_chars;
    int cur_x = text_x + cur_col * adv;
    if (cur_x + 2 * sc <= box.x + box.w - 2 * sc) {
        fill_rect(c, cur_x, ty + 1 * sc, 2 * sc, (FONT_H - 2) * sc, COL_ACCENT_BAR);
    }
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

    /* Top bar: Left = kdown + privacy badge, Right = [Rules/Settings] + Dir: <path> */
    int brand_w = font_text_width("kdown", sc);
    int left_end = L->pad_x + brand_w;

    privacy_badge_t pb = compute_privacy_badge(st);
    int badge_w = font_text_width(pb.label, sc) + 12 * sc;
    int badge_h = 22 * sc;
    if (badge_h > L->top_h - 4 * sc) badge_h = L->top_h - 4 * sc;
    if (badge_h < 1) badge_h = L->top_h;
    int badge_x = left_end + 10 * sc;
    if (badge_x + badge_w <= w - L->pad_x) {
        L->privacy_rect = (rect_t){
            .x = badge_x,
            .y = (L->top_h - badge_h) / 2,
            .w = badge_w,
            .h = badge_h
        };
        left_end = badge_x + badge_w;
    }

    int right_min_x = left_end + 12 * sc;
    int avail_right = w - L->pad_x - right_min_x;
    int item_h = L->top_h - 6 * sc;
    if (item_h < 1) item_h = L->top_h;
    int item_y = (L->top_h - item_h) / 2;

    if (avail_right > 0) {
        if (is_top_dir_editing(st)) {
            L->dir_rect = (rect_t){
                .x = right_min_x,
                .y = item_y,
                .w = avail_right,
                .h = item_h
            };
        } else {
            const char *set_lbl = "Rules/Settings";
            int set_w = font_text_width(set_lbl, sc) + 14 * sc;
            int gap = 8 * sc;

            char short_dir[KDOWN_MAX_PATH];
            const char *raw_dir = (st && st->download_dir[0]) ? st->download_dir : "~";
            const char *disp_dir = shorten_home_path(raw_dir, short_dir, sizeof(short_dir));
            int dir_want = font_text_width("Dir: ", sc) + font_text_width(disp_dir, sc) + 14 * sc;

            if (avail_right >= set_w + gap + 64 * sc) {
                int max_dir_w = avail_right - set_w - gap;
                int dir_w = dir_want < max_dir_w ? dir_want : max_dir_w;
                L->dir_rect = (rect_t){
                    .x = w - L->pad_x - dir_w,
                    .y = item_y,
                    .w = dir_w,
                    .h = item_h
                };
                L->settings_btn = (rect_t){
                    .x = L->dir_rect.x - gap - set_w,
                    .y = item_y,
                    .w = set_w,
                    .h = item_h
                };
            } else if (avail_right >= set_w) {
                L->settings_btn = (rect_t){
                    .x = w - L->pad_x - set_w,
                    .y = item_y,
                    .w = set_w,
                    .h = item_h
                };
            } else {
                int dir_w = dir_want < avail_right ? dir_want : avail_right;
                L->dir_rect = (rect_t){
                    .x = w - L->pad_x - dir_w,
                    .y = item_y,
                    .w = dir_w,
                    .h = item_h
                };
            }
        }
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
    bool is_file_picker = st && st->picker_kind == DL_KIND_FILE;
    L->pick_hdr_y = L->canvas_y;
    L->pick_hdr_h = PICKER_HDR_H * sc;
    L->pick_act_h = PICKER_ACT_H * sc;
    if (L->pick_hdr_h + L->pick_act_h > L->canvas_h) {
        L->pick_hdr_h = L->canvas_h / 2;
        L->pick_act_h = L->canvas_h - L->pick_hdr_h;
    }
    L->pick_act_y = L->bot_y - L->pick_act_h;

    if (!is_file_picker) {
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

        /* Slim destination override bar below header */
        L->pick_dir_y = L->pick_hdr_y + L->pick_hdr_h;
        int rem_h = L->pick_act_y - L->pick_dir_y;
        L->pick_dir_h = (rem_h >= PICKER_DIR_H * sc + CAND_ROW_H * sc)
                        ? PICKER_DIR_H * sc : 0;
        if (L->pick_dir_h > 0) {
            int bh = 22 * sc;
            int by = L->pick_dir_y + (L->pick_dir_h - bh) / 2;
            int bw = font_text_width("Folder (d)", sc) + 16 * sc;
            if (bw < w - 2 * L->pad_x) {
                L->picker_dir_btn = (rect_t){
                    .x = w - L->pad_x - bw,
                    .y = by,
                    .w = bw,
                    .h = bh
                };
            }
        }
        L->cand_list_y = L->pick_dir_y + L->pick_dir_h;
    } else {
        L->cand_list_y = L->pick_hdr_y + L->pick_hdr_h;
        /* Folder row is index 3 (0=File, 1=URL, 2=Rule, 3=Folder, 4=Privacy) */
        int row_h = FILE_ROW_H * sc;
        int fy = L->cand_list_y + 12 * sc + 3 * row_h;
        int label_col = 92 * sc;
        int val_x = L->pad_x + label_col;
        int bh = 24 * sc;
        int by = fy + (row_h - bh) / 2;
        if (fy + row_h <= L->pick_act_y && val_x < w - L->pad_x) {
            int btn_w = font_text_width("Change (d)", sc) + 16 * sc;
            if (val_x + btn_w <= w - L->pad_x) {
                L->picker_dir_btn = (rect_t){
                    .x = w - L->pad_x - btn_w,
                    .y = by,
                    .w = btn_w,
                    .h = bh
                };
            }
            L->file_dir_edit_box = (rect_t){
                .x = val_x,
                .y = by,
                .w = w - L->pad_x - val_x,
                .h = bh
            };
        }
    }

    L->cand_list_h = L->pick_act_y - L->cand_list_y;
    if (L->cand_list_h < 0) L->cand_list_h = 0;
    L->cand_row_h = CAND_ROW_H * sc;

    /* Picker action buttons right-aligned in bottom action strip */
    {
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

    /* MODE_SETTINGS geometry */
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
    if (mode == MODE_SETTINGS) {
        if (L.set_row_h <= 0 || L.set_list_h <= 0) return 0;
        /* Reserve worst-case 3 section headers so clamped selection is never clipped */
        int avail = L.set_list_h - 3 * L.set_hdr_h;
        if (avail < L.set_row_h) {
            return (L.set_list_h >= L.set_hdr_h + L.set_row_h) ? 1 : 0;
        }
        return avail / L.set_row_h;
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

    /* Privacy indicator badge (clickable -> opens Settings) */
    if (L->privacy_rect.w > 0) {
        privacy_badge_t pb = compute_privacy_badge(st);
        rect_t r = L->privacy_rect;
        fill_rect(c, r.x, r.y, r.w, r.h, st->hover_privacy ? COL_HOVER_BG : pb.bg);
        stroke_rect(c, r, sc, st->hover_privacy ? pb.fg : pb.bdr);
        int tx = r.x + (r.w - font_text_width(pb.label, sc)) / 2;
        int bty = r.y + (r.h - FONT_H * sc) / 2;
        draw_text(c, tx, bty, pb.label, pb.fg);
    }

    /* [Rules/Settings] button */
    if (L->settings_btn.w > 0) {
        rect_t r = L->settings_btn;
        bool active = (st->mode == MODE_SETTINGS);
        bool hovered = st->hover_settings_btn;
        uint32_t bg = active ? COL_PILL_ACT_BG :
                      (hovered ? COL_PILL_HOVER : COL_PILL_BG);
        uint32_t fg = active ? COL_PILL_ACT_FG :
                      (hovered ? COL_TEXT_PRI : COL_TEXT_SEC);
        fill_rect(c, r.x, r.y, r.w, r.h, bg);
        if (!active) stroke_rect(c, r, sc, COL_PILL_BDR);
        const char *lbl = "Rules/Settings";
        int tx = r.x + (r.w - font_text_width(lbl, sc)) / 2;
        int bty = r.y + (r.h - FONT_H * sc) / 2;
        draw_text(c, tx, bty, lbl, fg);
    }

    if (L->dir_rect.w <= 0) return;

    if (is_top_dir_editing(st)) {
        const char *buf = st->dir_editing ? st->dir_buf : st->edit_buf;
        size_t cur = st->dir_editing ? st->dir_cursor : st->edit_cursor;
        draw_inline_input(c, L->dir_rect, "Dir: ", buf, cur);
    } else {
        if (st->hover_dir) {
            fill_rect(c, L->dir_rect.x, L->dir_rect.y,
                      L->dir_rect.w, L->dir_rect.h, COL_HOVER_BG);
        }
        int ix = L->dir_rect.x + 7 * sc;
        int avail = L->dir_rect.w - 14 * sc;
        int lbl_w = font_text_width("Dir: ", sc);
        draw_text(c, ix, ty, "Dir: ", COL_TEXT_DIM);
        char short_dir[KDOWN_MAX_PATH];
        const char *raw = st->download_dir[0] ? st->download_dir : "~";
        const char *disp = shorten_home_path(raw, short_dir, sizeof(short_dir));
        draw_text_clipped(c, ix + lbl_w, ty, avail - lbl_w, disp,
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
    if (st->dir_editing || st->edit_target != EDIT_NONE) {
        hint = "Enter save   Esc cancel   Ctrl+U clear";
    } else if (st->mode == MODE_DOWNLOADS) {
        hint = "Ctrl+V paste   s settings   d folder   x cancel/remove   j/k select   q quit";
    } else if (st->mode == MODE_PROBING) {
        hint = "Esc cancel";
    } else if (st->mode == MODE_PICKER) {
        if (st->picker_kind == DL_KIND_FILE) {
            hint = "Enter download   d override folder   Esc cancel";
        } else {
            hint = "Space toggle   1-5 quality   d folder   Enter download   j/k move   Esc cancel";
        }
    } else if (st->mode == MODE_SETTINGS) {
        hint = "Enter change/toggle   e edit inline   a add rule   x delete rule   j/k move   Esc back";
    }
    draw_text_clipped(c, L->pad_x, ty, max_w, hint, COL_TEXT_DIM);
}

static void render_downloads(const canvas_t *c, const ui_layout_t *L,
                             const kdown_state_t *st) {
    int sc = c->sc;

    if (st->dl_count == 0) {
        int mid_y = L->dl_list_y + L->dl_list_h / 2;
        int max_w = c->w - 2 * L->pad_x;
        draw_text_centered(c, mid_y - 38 * sc, max_w, "kdown", COL_TEXT_PRI);
        draw_text_centered(c, mid_y - 10 * sc, max_w,
                           "Super+Alt+D in Firefox (video) \xC2\xB7 right-click link (file)",
                           COL_TEXT_SEC);
        draw_text_centered(c, mid_y + 14 * sc, max_w,
                           "Ctrl+V (paste) \xC2\xB7 s (rules & privacy) \xC2\xB7 d (folder)",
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
            snprintf(status_buf, sizeof(status_buf), "Cancelled (cleaned)");
            status_col = COL_TEXT_DIM;
            fill_col = COL_PROG_CANCEL;
        } else if (dl->status == DL_QUEUED) {
            if (st->settings.privacy.mode == PRIV_TOR && st->tor_starting) {
                snprintf(status_buf, sizeof(status_buf), "Starting Tor (%d%%)",
                         st->tor_bootstrap_pct);
                status_col = COL_AMBER;
            } else {
                snprintf(status_buf, sizeof(status_buf), "Queued");
                status_col = COL_TEXT_SEC;
            }
            fill_col = COL_PROG_QUEUE;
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
            status_col = COL_TEXT_PRI;
            fill_col = COL_PROG_RUN;
        }

        /* Line 1: Title + [FILE]/[Quality] on left, status on right */
        int y1 = ry + 8 * sc;
        int status_w = font_text_width(status_buf, sc);
        int status_x = content_r - status_w;
        if (status_x < L->pad_x) status_x = L->pad_x;
        draw_text_clipped(c, status_x, y1, content_r - status_x, status_buf, status_col);

        char badge[32];
        if (dl->kind == DL_KIND_FILE) {
            snprintf(badge, sizeof(badge), "[FILE]");
        } else {
            snprintf(badge, sizeof(badge), "[%s]", kdown_quality_label(dl->quality));
        }
        int badge_w = font_text_width(badge, sc);

        const char *title = dl->title[0] ? dl->title :
                            (dl->filename[0] ? dl->filename :
                            (dl->url[0] ? dl->url : "Untitled"));
        int left_limit = status_x - 12 * sc;
        int title_max_w = left_limit - L->pad_x - badge_w - 8 * sc;
        if (title_max_w > 0) {
            int tx_end = draw_text_clipped(c, L->pad_x, y1, title_max_w, title,
                                           COL_TEXT_PRI);
            draw_text(c, tx_end + 8 * sc, y1, badge, COL_TEXT_SEC);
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

        /* Line 2: subtle resolved destination path or error + size */
        int y2 = ry + 39 * sc;
        if (y2 + FONT_H * sc <= ry + rh + 2 * sc) {
            int size_w = dl->size_str[0] ? font_text_width(dl->size_str, sc) : 0;
            int meta_max = content_r - L->pad_x;
            if (size_w > 0 && size_w + 12 * sc < meta_max) {
                draw_text(c, content_r - size_w, y2, dl->size_str, COL_TEXT_DIM);
                meta_max -= (size_w + 12 * sc);
            }
            if (dl->status == DL_ERROR && dl->err_msg[0]) {
                char err_line[KDOWN_MAX_TITLE + 16];
                if (strncmp(dl->err_msg, "Error:", 6) == 0) {
                    snprintf(err_line, sizeof(err_line), "%s", dl->err_msg);
                } else {
                    snprintf(err_line, sizeof(err_line), "Error: %s", dl->err_msg);
                }
                draw_text_clipped(c, L->pad_x, y2, meta_max, err_line, COL_PROG_ERR);
            } else {
                char short_dest[KDOWN_MAX_PATH];
                char meta_line[KDOWN_MAX_PATH + KDOWN_MAX_RULE_LABEL + 16];
                if (dl->dest_dir[0]) {
                    shorten_home_path(dl->dest_dir, short_dest, sizeof(short_dest));
                    if (dl->rule_label[0]) {
                        snprintf(meta_line, sizeof(meta_line), "-> %s  [%s]",
                                 short_dest, dl->rule_label);
                    } else {
                        snprintf(meta_line, sizeof(meta_line), "-> %s", short_dest);
                    }
                    draw_text_clipped(c, L->pad_x, y2, meta_max, meta_line, COL_TEXT_DIM);
                } else if (dl->filename[0]) {
                    draw_text_clipped(c, L->pad_x, y2, meta_max, dl->filename, COL_TEXT_DIM);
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

    if (st->tor_starting && !st->probe_err[0]) {
        char hdr[64];
        snprintf(hdr, sizeof(hdr), "Starting Tor (%d%%)...", st->tor_bootstrap_pct);
        draw_text_centered(c, mid_y - 44 * sc, max_w, hdr, COL_AMBER);
    } else {
        draw_text_centered(c, mid_y - 44 * sc, max_w, "Fetching videos...", COL_TEXT_PRI);
    }

    if (st->probe_url[0]) {
        draw_text_centered(c, mid_y - 16 * sc, max_w, st->probe_url, COL_TEXT_SEC);
    }
    if (st->probe_err[0]) {
        draw_text_centered(c, mid_y + 8 * sc, max_w, st->probe_err, COL_PROG_ERR);
    } else {
        draw_text_centered(c, mid_y + 8 * sc, max_w, "Esc to cancel", COL_TEXT_DIM);
    }

    rect_t b = L->probe_cancel_btn;
    if (b.y + b.h < L->bot_y) {
        fill_rect(c, b.x, b.y, b.w, b.h,
                  st->hover_cancel_btn ? COL_PILL_HOVER : COL_PILL_BG);
        stroke_rect(c, b, sc, COL_PILL_BDR);
        int tx = b.x + (b.w - font_text_width("Cancel", sc)) / 2;
        int ty = b.y + (b.h - FONT_H * sc) / 2;
        draw_text(c, tx, ty, "Cancel",
                  st->hover_cancel_btn ? COL_TEXT_PRI : COL_TEXT_SEC);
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

static void render_picker_file(const canvas_t *c, const ui_layout_t *L,
                               const kdown_state_t *st) {
    int sc = c->sc;

    /* Header strip */
    fill_rect(c, 0, L->pick_hdr_y, c->w, L->pick_hdr_h, COL_SUB_BG);
    fill_rect(c, 0, L->pick_hdr_y + L->pick_hdr_h - sc, c->w, sc, COL_HAIRLINE);

    int hty = L->pick_hdr_y + (L->pick_hdr_h - FONT_H * sc) / 2;
    const char *file_tag = "[FILE]";
    int tag_w = font_text_width(file_tag, sc);
    int hdr_max = c->w - 2 * L->pad_x - tag_w - 12 * sc;
    if (hdr_max > 0) {
        draw_text_clipped(c, L->pad_x, hty, hdr_max,
                          "Confirm file download", COL_TEXT_PRI);
        draw_text(c, c->w - L->pad_x - tag_w, hty, file_tag, COL_TEXT_SEC);
    } else {
        draw_text_clipped(c, L->pad_x, hty, c->w - 2 * L->pad_x,
                          "Confirm file download", COL_TEXT_PRI);
    }

    const kdown_candidate_t *cand = (st->cand_count > 0) ? &st->cands[0] : NULL;
    int row_h = FILE_ROW_H * sc;
    int y = L->cand_list_y + 12 * sc;
    int label_col = 92 * sc;
    int val_x = L->pad_x + label_col;
    int content_r = c->w - L->pad_x;
    int val_max = content_r - val_x;

    if (!cand) {
        int mid_y = L->cand_list_y + (L->cand_list_h - FONT_H * sc) / 2;
        draw_text_centered(c, mid_y, c->w - 2 * L->pad_x,
                           "No file selected", COL_TEXT_SEC);
    } else if (val_max > 0) {
        /* Row 0: File */
        if (y + row_h <= L->pick_act_y) {
            int ty = y + (row_h - FONT_H * sc) / 2;
            draw_text(c, L->pad_x, ty, "File", COL_TEXT_DIM);
            const char *fname = cand->filename[0] ? cand->filename :
                                (cand->title[0] ? cand->title : cand->url);
            draw_text_clipped(c, val_x, ty, val_max, fname, COL_TEXT_PRI);
            fill_rect(c, L->pad_x, y + row_h - sc, content_r - L->pad_x, sc, COL_ROW_SEP);
        }
        y += row_h;

        /* Row 1: URL */
        if (y + row_h <= L->pick_act_y) {
            int ty = y + (row_h - FONT_H * sc) / 2;
            draw_text(c, L->pad_x, ty, "URL", COL_TEXT_DIM);
            draw_text_clipped(c, val_x, ty, val_max, cand->url, COL_TEXT_SEC);
            fill_rect(c, L->pad_x, y + row_h - sc, content_r - L->pad_x, sc, COL_ROW_SEP);
        }
        y += row_h;

        /* Row 2: Rule / Category */
        if (y + row_h <= L->pick_act_y) {
            int ty = y + (row_h - FONT_H * sc) / 2;
            draw_text(c, L->pad_x, ty, "Rule", COL_TEXT_DIM);
            const char *rl = cand->rule_label[0] ? cand->rule_label : "Default";
            draw_text_clipped(c, val_x, ty, val_max, rl, COL_TEXT_SEC);
            fill_rect(c, L->pad_x, y + row_h - sc, content_r - L->pad_x, sc, COL_ROW_SEP);
        }
        y += row_h;

        /* Row 3: Resolved destination folder + override button */
        if (y + row_h <= L->pick_act_y) {
            int ty = y + (row_h - FONT_H * sc) / 2;
            draw_text(c, L->pad_x, ty, "Folder", COL_TEXT_DIM);
            if (st->edit_target == EDIT_PICKER_DIR) {
                draw_inline_input(c, L->file_dir_edit_box, NULL,
                                  st->edit_buf, st->edit_cursor);
            } else {
                char short_dir[KDOWN_MAX_PATH];
                char dest_line[KDOWN_MAX_PATH + 8];
                shorten_home_path(picker_resolved_dir(st), short_dir, sizeof(short_dir));
                snprintf(dest_line, sizeof(dest_line), "-> %s", short_dir);

                int path_max = val_max;
                if (L->picker_dir_btn.w > 0) {
                    path_max = L->picker_dir_btn.x - val_x - 10 * sc;
                    rect_t b = L->picker_dir_btn;
                    fill_rect(c, b.x, b.y, b.w, b.h,
                              st->hover_picker_dir ? COL_PILL_HOVER : COL_PILL_BG);
                    stroke_rect(c, b, sc, COL_PILL_BDR);
                    const char *blbl = "Change (d)";
                    int bx = b.x + (b.w - font_text_width(blbl, sc)) / 2;
                    int by = b.y + (b.h - FONT_H * sc) / 2;
                    draw_text(c, bx, by, blbl,
                              st->hover_picker_dir ? COL_TEXT_PRI : COL_TEXT_SEC);
                }
                if (path_max > 0) {
                    draw_text_clipped(c, val_x, ty, path_max, dest_line, COL_TEXT_PRI);
                }
            }
            fill_rect(c, L->pad_x, y + row_h - sc, content_r - L->pad_x, sc, COL_ROW_SEP);
        }
        y += row_h;

        /* Row 4: Privacy status */
        if (y + row_h <= L->pick_act_y) {
            int ty = y + (row_h - FONT_H * sc) / 2;
            draw_text(c, L->pad_x, ty, "Privacy", COL_TEXT_DIM);
            privacy_badge_t pb = compute_privacy_badge(st);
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
            draw_text_clipped(c, val_x, ty, val_max, priv_line, pb.fg);
        }
    }

    /* Footer strip */
    fill_rect(c, 0, L->pick_act_y, c->w, L->pick_act_h, COL_SUB_BG);
    fill_rect(c, 0, L->pick_act_y, c->w, sc, COL_HAIRLINE);

    int aty = L->pick_act_y + (L->pick_act_h - FONT_H * sc) / 2;
    int info_max = L->cancel_btn.x - L->pad_x - 10 * sc;
    if (info_max > 0) {
        char short_dir[KDOWN_MAX_PATH];
        char info[KDOWN_MAX_PATH + 16];
        shorten_home_path(picker_resolved_dir(st), short_dir, sizeof(short_dir));
        snprintf(info, sizeof(info), "-> %s", short_dir);
        draw_text_clipped(c, L->pad_x, aty, info_max, info, COL_TEXT_SEC);
    }

    /* Cancel button */
    {
        rect_t b = L->cancel_btn;
        fill_rect(c, b.x, b.y, b.w, b.h,
                  st->hover_cancel_btn ? COL_PILL_HOVER : COL_PILL_BG);
        stroke_rect(c, b, sc, COL_PILL_BDR);
        int tx = b.x + (b.w - font_text_width("Cancel", sc)) / 2;
        int ty = b.y + (b.h - FONT_H * sc) / 2;
        draw_text(c, tx, ty, "Cancel",
                  st->hover_cancel_btn ? COL_TEXT_PRI : COL_TEXT_SEC);
    }

    /* Download button */
    {
        rect_t b = L->dl_btn;
        bool enabled = (st->cand_count > 0);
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

static void render_picker(const canvas_t *c, const ui_layout_t *L,
                          const kdown_state_t *st) {
    if (st->picker_kind == DL_KIND_FILE) {
        render_picker_file(c, L, st);
        return;
    }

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

    /* Slim destination override sub-strip */
    if (L->pick_dir_h > 0) {
        fill_rect(c, 0, L->pick_dir_y, c->w, L->pick_dir_h, COL_BG);
        fill_rect(c, 0, L->pick_dir_y + L->pick_dir_h - sc, c->w, sc, COL_ROW_SEP);
        if (st->edit_target == EDIT_PICKER_DIR) {
            rect_t box = {
                .x = L->pad_x,
                .y = L->pick_dir_y + 3 * sc,
                .w = c->w - 2 * L->pad_x,
                .h = L->pick_dir_h - 6 * sc
            };
            draw_inline_input(c, box, "Folder: ", st->edit_buf, st->edit_cursor);
        } else {
            int dty = L->pick_dir_y + (L->pick_dir_h - FONT_H * sc) / 2;
            char short_dir[KDOWN_MAX_PATH];
            char dest_line[KDOWN_MAX_PATH + 24];
            shorten_home_path(picker_resolved_dir(st), short_dir, sizeof(short_dir));
            snprintf(dest_line, sizeof(dest_line), "Save to: -> %s", short_dir);
            int max_w = (L->picker_dir_btn.w > 0 ? L->picker_dir_btn.x : c->w - L->pad_x) -
                        L->pad_x - 10 * sc;
            if (max_w > 0) {
                draw_text_clipped(c, L->pad_x, dty, max_w, dest_line, COL_TEXT_SEC);
            }
            if (L->picker_dir_btn.w > 0) {
                rect_t b = L->picker_dir_btn;
                fill_rect(c, b.x, b.y, b.w, b.h,
                          st->hover_picker_dir ? COL_PILL_HOVER : COL_PILL_BG);
                stroke_rect(c, b, sc, COL_PILL_BDR);
                const char *blbl = "Folder (d)";
                int bx = b.x + (b.w - font_text_width(blbl, sc)) / 2;
                int by = b.y + (b.h - FONT_H * sc) / 2;
                draw_text(c, bx, by, blbl,
                          st->hover_picker_dir ? COL_TEXT_PRI : COL_TEXT_SEC);
            }
        }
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
                                      (cand->source == CAND_SRC_PAGE ? "page" :
                                      (cand->source == CAND_SRC_FILE ? "file" : "yt-dlp"));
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
        fill_rect(c, b.x, b.y, b.w, b.h,
                  st->hover_cancel_btn ? COL_PILL_HOVER : COL_PILL_BG);
        stroke_rect(c, b, sc, COL_PILL_BDR);
        int tx = b.x + (b.w - font_text_width("Cancel", sc)) / 2;
        int ty = b.y + (b.h - FONT_H * sc) / 2;
        draw_text(c, tx, ty, "Cancel",
                  st->hover_cancel_btn ? COL_TEXT_PRI : COL_TEXT_SEC);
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

/* Shared row geometry visitor for MODE_SETTINGS so render & hit-test stay 100% in sync */
typedef struct {
    int y;
    int h;
    rect_t del_rect;
    bool has_del;
    bool has_hdr;
    int hdr_y;
    int hdr_sec;
} set_row_geom_t;

static size_t settings_compute_visible_rows(const ui_layout_t *L, int w,
                                            const kdown_state_t *st,
                                            size_t *out_start,
                                            int *out_sb_reserve,
                                            set_row_geom_t *geoms,
                                            size_t *row_indices,
                                            size_t max_items) {
    size_t ext_cnt = safe_ext_rule_count(st);
    size_t total = (size_t)SET_ROW_EXT_BASE + ext_cnt + 1;
    size_t start = (st->settings_scroll < total) ? st->settings_scroll : 0;
    if (out_start) *out_start = start;

    int vis = ui_visible_rows(L->bot_y + L->bot_h, L->sc, MODE_SETTINGS);
    if (vis < 1) vis = 1;
    int sb_reserve = (total > (size_t)vis) ? 8 * L->sc : 0;
    if (out_sb_reserve) *out_sb_reserve = sb_reserve;

    int sc = L->sc;
    int list_end = L->set_list_y + L->set_list_h;
    int y = L->set_list_y;
    int prev_sec = -1;
    size_t count = 0;

    int del_w = font_text_width("[x]", sc) + 8 * sc;
    int del_h = 20 * sc;
    int content_r = w - L->pad_x - sb_reserve;

    for (size_t i = start; i < total && count < max_items; i++) {
        int sec = settings_section_for_row(i);
        bool need_hdr = (sec != prev_sec);
        int hdr_y = y;
        if (need_hdr) {
            if (y + L->set_hdr_h > list_end) break;
            y += L->set_hdr_h;
            prev_sec = sec;
        }
        if (y >= list_end) break;
        int rh = L->set_row_h;
        if (y + rh > list_end) rh = list_end - y;
        if (rh <= 0) break;

        set_row_geom_t g;
        memset(&g, 0, sizeof(g));
        g.y = y;
        g.h = rh;
        g.has_hdr = need_hdr;
        g.hdr_y = hdr_y;
        g.hdr_sec = sec;

        if (i >= (size_t)SET_ROW_EXT_BASE && i < (size_t)SET_ROW_EXT_BASE + ext_cnt) {
            int dx = content_r - del_w;
            if (dx > L->pad_x + 40 * sc) {
                int dh = del_h <= rh ? del_h : rh;
                g.has_del = true;
                g.del_rect = (rect_t){
                    .x = dx,
                    .y = y + (rh - dh) / 2,
                    .w = del_w,
                    .h = dh
                };
            }
        }

        geoms[count] = g;
        row_indices[count] = i;
        count++;
        y += L->set_row_h;
    }

    return count;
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

static void render_settings(const canvas_t *c, const ui_layout_t *L,
                            const kdown_state_t *st) {
    int sc = c->sc;

    /* Settings subheader strip */
    fill_rect(c, 0, L->set_top_y, c->w, L->set_top_h, COL_SUB_BG);
    fill_rect(c, 0, L->set_top_y + L->set_top_h - sc, c->w, sc, COL_HAIRLINE);

    int sty = L->set_top_y + (L->set_top_h - FONT_H * sc) / 2;
    const char *right_note = (st->edit_target != EDIT_NONE &&
                              st->edit_target != EDIT_TOP_DIR &&
                              st->edit_target != EDIT_PICKER_DIR)
                             ? "Enter save  Esc cancel" : "Esc back";
    int rnote_w = font_text_width(right_note, sc);
    int left_max = c->w - 2 * L->pad_x - rnote_w - 12 * sc;
    if (left_max > 0) {
        draw_text_clipped(c, L->pad_x, sty, left_max,
                          "Settings & Folder Rules", COL_TEXT_PRI);
        draw_text(c, c->w - L->pad_x - rnote_w, sty, right_note,
                  (st->edit_target != EDIT_NONE) ? COL_AMBER : COL_TEXT_DIM);
    } else {
        draw_text_clipped(c, L->pad_x, sty, c->w - 2 * L->pad_x,
                          "Settings & Folder Rules", COL_TEXT_PRI);
    }

    set_row_geom_t geoms[SET_MAX_ROWS];
    size_t row_indices[SET_MAX_ROWS];
    size_t start = 0;
    int sb_reserve = 0;
    size_t drawn_cnt = settings_compute_visible_rows(L, c->w, st, &start,
                                                     &sb_reserve, geoms,
                                                     row_indices, SET_MAX_ROWS);

    size_t ext_cnt = safe_ext_rule_count(st);
    size_t total = (size_t)SET_ROW_EXT_BASE + ext_cnt + 1;
    int content_r = c->w - L->pad_x - sb_reserve;
    int label_col = 180 * sc;
    if (label_col > (content_r - L->pad_x) / 2) {
        label_col = (content_r - L->pad_x) / 2;
    }
    int val_x = L->pad_x + label_col;
    bool drew_new_ext_row = false;

    for (size_t k = 0; k < drawn_cnt; k++) {
        set_row_geom_t g = geoms[k];
        size_t row = row_indices[k];

        if (g.has_hdr) {
            if (g.hdr_y > L->set_list_y) {
                fill_rect(c, 0, g.hdr_y, c->w - sb_reserve, sc, COL_HAIRLINE);
            }
            int hty = g.hdr_y + (L->set_hdr_h - FONT_H * sc) / 2 + sc;
            draw_text_clipped(c, L->pad_x, hty, content_r - L->pad_x,
                              settings_section_title(g.hdr_sec), COL_TEXT_DIM);
            fill_rect(c, L->pad_x, g.hdr_y + L->set_hdr_h - sc,
                      content_r - L->pad_x, sc, COL_HAIRLINE);
        }

        bool selected = (row == st->settings_sel);
        bool hovered = ((int)row == st->hover_settings_row);
        if (selected) {
            fill_rect(c, 0, g.y, c->w - sb_reserve, g.h, COL_ROW_SEL);
            fill_rect(c, 0, g.y, 2 * sc, g.h, COL_ACCENT_BAR);
        } else if (hovered) {
            fill_rect(c, 0, g.y, c->w - sb_reserve, g.h, COL_ROW_HOVER);
            fill_rect(c, L->pad_x, g.y + g.h - sc,
                      content_r - L->pad_x, sc, COL_ROW_SEP);
        } else {
            fill_rect(c, L->pad_x, g.y + g.h - sc,
                      content_r - L->pad_x, sc, COL_ROW_SEP);
        }

        int ty = g.y + (g.h - FONT_H * sc) / 2;
        int val_r = g.has_del ? (g.del_rect.x - 10 * sc) : content_r;
        int val_w = val_r - val_x;
        bool editing = settings_row_is_editing(st, row, ext_cnt);

        if (row == (size_t)SET_ROW_EXT_BASE + ext_cnt) {
            drew_new_ext_row = true;
            if (editing) {
                char prompt[KDOWN_MAX_STR + 16];
                if (st->edit_target == EDIT_SET_NEW_EXT) {
                    snprintf(prompt, sizeof(prompt), "%s",
                             st->edit_prompt[0] ? st->edit_prompt : "Ext (e.g. .iso): ");
                } else {
                    if (st->new_ext_pending[0]) {
                        snprintf(prompt, sizeof(prompt), ".%s -> ", st->new_ext_pending);
                    } else {
                        snprintf(prompt, sizeof(prompt), "%s",
                                 st->edit_prompt[0] ? st->edit_prompt : "Folder: ");
                    }
                }
                rect_t box = {
                    .x = L->pad_x,
                    .y = g.y + 3 * sc,
                    .w = content_r - L->pad_x,
                    .h = g.h - 6 * sc
                };
                draw_inline_input(c, box, prompt, st->edit_buf, st->edit_cursor);
            } else {
                const char *add_lbl = "[+ Add extension rule]";
                draw_text_clipped(c, L->pad_x, ty, content_r - L->pad_x, add_lbl,
                                  (selected || hovered) ? COL_TEXT_PRI : COL_TEXT_SEC);
                const char *key_hint = "a";
                int kw = font_text_width(key_hint, sc);
                if (content_r - kw > L->pad_x + font_text_width(add_lbl, sc) + 12 * sc) {
                    draw_text(c, content_r - kw, ty, key_hint, COL_TEXT_DIM);
                }
            }
            continue;
        }

        /* Left column label */
        char lbl_buf[64];
        const char *lbl = "";
        if (row == SET_ROW_PRIV_MODE) lbl = "Mode";
        else if (row == SET_ROW_PRIV_STRICT) lbl = "Strict fail-closed";
        else if (row == SET_ROW_PRIV_HTTPS) lbl = "HTTPS-only";
        else if (row == SET_ROW_PRIV_PROXY_URL) lbl = "Proxy URL";
        else if (row == SET_ROW_PRIV_DOH_URL) lbl = "DoH URL";
        else if (row >= (size_t)SET_ROW_CAT_BASE && row < (size_t)SET_ROW_EXT_BASE) {
            lbl = kdown_cat_label((kdown_cat_t)(row - (size_t)SET_ROW_CAT_BASE));
        } else if (row >= (size_t)SET_ROW_EXT_BASE &&
                   row < (size_t)SET_ROW_EXT_BASE + ext_cnt) {
            const kdown_ext_rule_t *rule = &st->settings.ext_rules[row - (size_t)SET_ROW_EXT_BASE];
            if (rule->ext[0] == '.') {
                snprintf(lbl_buf, sizeof(lbl_buf), "%s", rule->ext);
            } else {
                snprintf(lbl_buf, sizeof(lbl_buf), ".%s", rule->ext);
            }
            lbl = lbl_buf;
        }

        draw_text_clipped(c, L->pad_x, ty, label_col - 10 * sc, lbl,
                          selected ? COL_TEXT_PRI : COL_TEXT_SEC);

        /* Right column value or inline edit box */
        if (editing && val_w > 24 * sc) {
            rect_t box = {
                .x = val_x,
                .y = g.y + 3 * sc,
                .w = val_w,
                .h = g.h - 6 * sc
            };
            draw_inline_input(c, box, NULL, st->edit_buf, st->edit_cursor);
        } else if (val_w > 0) {
            char val_buf[KDOWN_MAX_URL + 64];
            uint32_t val_col = COL_TEXT_PRI;

            if (row == SET_ROW_PRIV_MODE) {
                privacy_badge_t pb = compute_privacy_badge(st);
                const char *mlbl = kdown_privacy_label(st->settings.privacy.mode);
                if (st->settings.privacy.mode == PRIV_TOR) {
                    snprintf(val_buf, sizeof(val_buf), "%s  (%s)", mlbl,
                             st->privacy_proxy_ok ? "active" : "offline");
                } else if (st->settings.privacy.mode == PRIV_PROXY) {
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
                val_col = on ? COL_GREEN : COL_AMBER;
            } else if (row == SET_ROW_PRIV_HTTPS) {
                bool on = st->settings.privacy.https_only;
                snprintf(val_buf, sizeof(val_buf), "%s",
                         on ? "ON   (reject plaintext http://)"
                            : "OFF  (allow http://)");
                val_col = on ? COL_GREEN : COL_AMBER;
            } else if (row == SET_ROW_PRIV_PROXY_URL) {
                if (st->settings.privacy.proxy_url[0]) {
                    snprintf(val_buf, sizeof(val_buf), "%s", st->settings.privacy.proxy_url);
                    val_col = COL_TEXT_PRI;
                } else {
                    snprintf(val_buf, sizeof(val_buf), "(not set - e.g. socks5h://127.0.0.1:1080)");
                    val_col = COL_TEXT_DIM;
                }
            } else if (row == SET_ROW_PRIV_DOH_URL) {
                if (st->settings.privacy.doh_url[0]) {
                    snprintf(val_buf, sizeof(val_buf), "%s", st->settings.privacy.doh_url);
                    val_col = COL_TEXT_PRI;
                } else {
                    snprintf(val_buf, sizeof(val_buf), "(not set)");
                    val_col = COL_TEXT_DIM;
                }
            } else if (row >= (size_t)SET_ROW_CAT_BASE && row < (size_t)SET_ROW_EXT_BASE) {
                kdown_cat_t cat = (kdown_cat_t)(row - (size_t)SET_ROW_CAT_BASE);
                const char *dir = st->settings.cat_dirs[cat][0]
                                  ? st->settings.cat_dirs[cat]
                                  : st->download_dir;
                char short_dir[KDOWN_MAX_PATH];
                shorten_home_path(dir, short_dir, sizeof(short_dir));
                snprintf(val_buf, sizeof(val_buf), "-> %s", short_dir[0] ? short_dir : "~");
                val_col = selected ? COL_TEXT_PRI : COL_TEXT_SEC;
            } else if (row >= (size_t)SET_ROW_EXT_BASE &&
                       row < (size_t)SET_ROW_EXT_BASE + ext_cnt) {
                const kdown_ext_rule_t *rule = &st->settings.ext_rules[row - (size_t)SET_ROW_EXT_BASE];
                char short_dir[KDOWN_MAX_PATH];
                shorten_home_path(rule->dir, short_dir, sizeof(short_dir));
                snprintf(val_buf, sizeof(val_buf), "-> %s", short_dir[0] ? short_dir : "~");
                val_col = selected ? COL_TEXT_PRI : COL_TEXT_SEC;
            } else {
                val_buf[0] = '\0';
            }

            draw_text_clipped(c, val_x, ty, val_w, val_buf, val_col);
        }

        /* [x] delete button on custom extension rules */
        if (g.has_del) {
            int ext_idx = (int)(row - (size_t)SET_ROW_EXT_BASE);
            bool del_hov = (st->hover_settings_del == ext_idx);
            fill_rect(c, g.del_rect.x, g.del_rect.y, g.del_rect.w, g.del_rect.h,
                      del_hov ? COL_RED_BG : COL_PILL_BG);
            stroke_rect(c, g.del_rect, sc, del_hov ? COL_RED_BDR : COL_PILL_BDR);
            int dx = g.del_rect.x + (g.del_rect.w - font_text_width("[x]", sc)) / 2;
            int dy = g.del_rect.y + (g.del_rect.h - FONT_H * sc) / 2;
            draw_text(c, dx, dy, "[x]", del_hov ? COL_RED : COL_TEXT_DIM);
        }
    }

    /* Fallback pinned inline input if adding a rule while scrolled above bottom */
    if (!drew_new_ext_row &&
        (st->edit_target == EDIT_SET_NEW_EXT || st->edit_target == EDIT_SET_NEW_EXT_DIR) &&
        L->set_list_h >= L->set_row_h) {
        int by = L->set_list_y + L->set_list_h - L->set_row_h;
        fill_rect(c, 0, by, c->w, L->set_row_h, COL_ROW_SEL);
        fill_rect(c, 0, by, c->w, sc, COL_HAIRLINE);
        fill_rect(c, 0, by, 2 * sc, L->set_row_h, COL_ACCENT_BAR);
        char prompt[KDOWN_MAX_STR + 16];
        if (st->edit_target == EDIT_SET_NEW_EXT) {
            snprintf(prompt, sizeof(prompt), "%s",
                     st->edit_prompt[0] ? st->edit_prompt : "Ext (e.g. .iso): ");
        } else {
            snprintf(prompt, sizeof(prompt), ".%s -> ",
                     st->new_ext_pending[0] ? st->new_ext_pending : "ext");
        }
        rect_t box = {
            .x = L->pad_x,
            .y = by + 3 * sc,
            .w = c->w - 2 * L->pad_x,
            .h = L->set_row_h - 6 * sc
        };
        draw_inline_input(c, box, prompt, st->edit_buf, st->edit_cursor);
    }

    int vis = ui_visible_rows(L->bot_y + L->bot_h, sc, MODE_SETTINGS);
    if (vis < 1) vis = 1;
    draw_scrollbar(c, L->set_list_y, L->set_list_h, total, (size_t)vis, start);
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
    case MODE_SETTINGS:
        render_settings(&c, &L, st);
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

    /* Top bar interactive controls */
    if (rect_contains(L.privacy_rect, x, y)) {
        return (kdown_hit_t){ .kind = HIT_PRIVACY_BADGE, .index = 0 };
    }
    if (rect_contains(L.settings_btn, x, y)) {
        return (kdown_hit_t){ .kind = HIT_SETTINGS_BTN, .index = 0 };
    }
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
        if (st->picker_kind != DL_KIND_FILE) {
            for (int i = 0; i < QUAL_COUNT; i++) {
                if (rect_contains(L.qual_pills[i], x, y)) {
                    return (kdown_hit_t){ .kind = HIT_QUALITY_PILL, .index = i };
                }
            }
        }
        if (rect_contains(L.picker_dir_btn, x, y)) {
            return (kdown_hit_t){ .kind = HIT_PICKER_DIR_BTN, .index = 0 };
        }
        if (st->picker_kind == DL_KIND_FILE &&
            rect_contains(L.file_dir_edit_box, x, y)) {
            return (kdown_hit_t){ .kind = HIT_PICKER_DIR_BTN, .index = 0 };
        }
        if (rect_contains(L.dl_btn, x, y)) {
            return (kdown_hit_t){ .kind = HIT_DOWNLOAD_BTN, .index = 0 };
        }
        if (rect_contains(L.cancel_btn, x, y)) {
            return (kdown_hit_t){ .kind = HIT_CANCEL_BTN, .index = 0 };
        }
        if (st->picker_kind != DL_KIND_FILE &&
            y >= L.cand_list_y && y < L.cand_list_y + L.cand_list_h &&
            L.cand_row_h > 0 && st->cand_count > 0) {
            size_t start = st->cand_scroll < st->cand_count ? st->cand_scroll : 0;
            size_t row = start + (size_t)((y - L.cand_list_y) / L.cand_row_h);
            if (row < st->cand_count) {
                return (kdown_hit_t){ .kind = HIT_CAND_ROW, .index = (int)row };
            }
        }
        return none;
    }

    if (st->mode == MODE_SETTINGS) {
        set_row_geom_t geoms[SET_MAX_ROWS];
        size_t row_indices[SET_MAX_ROWS];
        int sb_reserve = 0;
        size_t cnt = settings_compute_visible_rows(&L, w, st, NULL,
                                                   &sb_reserve, geoms,
                                                   row_indices, SET_MAX_ROWS);
        int row_r = w - sb_reserve;
        for (size_t k = 0; k < cnt; k++) {
            set_row_geom_t g = geoms[k];
            if (y >= g.y && y < g.y + g.h && x < row_r) {
                if (g.has_del && rect_contains(g.del_rect, x, y)) {
                    int ext_idx = (int)(row_indices[k] - (size_t)SET_ROW_EXT_BASE);
                    return (kdown_hit_t){ .kind = HIT_SETTINGS_DEL_BTN, .index = ext_idx };
                }
                return (kdown_hit_t){ .kind = HIT_SETTINGS_ROW, .index = (int)row_indices[k] };
            }
        }
        return none;
    }

    return none;
}
