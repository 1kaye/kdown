#ifndef KDOWN_UI_H
#define KDOWN_UI_H

#include <stdint.h>

#include "kdown.h"

/* Render the full kdown frame into an XRGB8888 pixel buffer.
 * Pure C11 with zero Wayland dependencies (safe to link in unit tests). */
void ui_render(uint32_t *px, int w, int h, int stride_px, int scale,
               const kdown_state_t *st);

/* Hit-test physical buffer coordinates (x, y) against interactive UI elements. */
kdown_hit_t ui_hit_test(int w, int h, int scale, const kdown_state_t *st,
                        int x, int y);

/* Return how many list rows fit in the main list area for scroll clamping. */
int ui_visible_rows(int h, int scale, kdown_mode_t mode);

#endif /* KDOWN_UI_H */
