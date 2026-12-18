#ifndef KDOWN_FONT_H
#define KDOWN_FONT_H

#include <stddef.h>
#include <stdint.h>

#define FONT_W 8
#define FONT_H 16
#define FONT_SCALE_MIN 1
#define FONT_SCALE_MAX 16

/* Clamp integer font scale to [FONT_SCALE_MIN, FONT_SCALE_MAX]. */
int font_clamp_scale(int scale);

/* Return glyph bitmap (16 bytes, MSB left) for a Unicode codepoint. */
const uint8_t *font_glyph(uint32_t cp);

/* Decode one UTF-8 codepoint from *p, advancing *p. Returns 0 at NUL. */
uint32_t font_utf8_next(const char **p);

/* Count display columns (codepoints) in UTF-8 string s. */
int font_char_count(const char *s);

/* Return pixel width of UTF-8 string s at integer scale. */
int font_text_width(const char *s, int scale);

/* Draw a single glyph at (x, y) into an XRGB8888 buffer (bw x bh). */
void font_draw_glyph(uint32_t *buf, int bw, int bh, int x, int y,
                     uint32_t cp, uint32_t fg, int scale);

/* Draw UTF-8 string at (x, y) into XRGB8888 buffer. Returns ending x. */
int font_draw_text(uint32_t *buf, int bw, int bh, int x, int y,
                   const char *s, uint32_t fg, int scale);

/* Draw UTF-8 string clipped to max_w pixels, adding "..." if truncated.
 * Returns ending x. */
int font_draw_text_clipped(uint32_t *buf, int bw, int bh, int x, int y,
                           int max_w, const char *s, uint32_t fg, int scale);

#endif /* KDOWN_FONT_H */
