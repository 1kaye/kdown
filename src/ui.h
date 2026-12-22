#ifndef KDOWN_UI_H
#define KDOWN_UI_H

#include "kbit.h"
#include "kdown.h"

#include <stdint.h>

#define KDOWN_CAND_ROW_H 54

/* Immediate-mode kbit_ui draw entry point (zero Wayland dependencies, zero malloc).
 * Renders the full kdown frame into ui->canvas, populates ui->nodes with stable IDs
 * for kbit_test / KBIT_INSPECT, and reports any clicked element in *out_clicked. */
void ui_draw(kbit_ui_t *ui, kdown_state_t *st, kdown_hit_t *out_clicked);

/* Render the full kdown frame into an XRGB8888 pixel buffer (headless/legacy wrapper). */
void ui_render(uint32_t *px, int w, int h, int stride_px, int scale,
               const kdown_state_t *st);

/* Hit-test physical buffer coordinates (x, y) against interactive UI elements. */
kdown_hit_t ui_hit_test(int w, int h, int scale, const kdown_state_t *st,
                        int x, int y);

/* Return how many list rows fit in the main list area for scroll clamping. */
int ui_visible_rows(int h, int scale, kdown_mode_t mode);

/* Return true if candidate matches the active picker filter text. */
bool ui_cand_matches_filter(const kdown_candidate_t *cand, const char *filter);

#endif /* KDOWN_UI_H */
