#ifndef KDOWN_WL_H
#define KDOWN_WL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Linux input button codes (matches <linux/input-event-codes.h>) */
#define WL_BTN_LEFT   0x110u
#define WL_BTN_RIGHT  0x111u
#define WL_BTN_MIDDLE 0x112u

/* Keyboard modifier bitmask */
#define WL_MOD_SHIFT  (1u << 0)
#define WL_MOD_CTRL   (1u << 1)
#define WL_MOD_ALT    (1u << 2)
#define WL_MOD_LOGO   (1u << 3)

typedef enum {
    WL_CURSOR_DEFAULT = 0,
    WL_CURSOR_POINTER,
    WL_CURSOR_TEXT
} wl_cursor_t;

typedef struct {
    void (*on_key)(void *user, uint32_t keysym, uint32_t mods, const char *utf8);
    void (*on_pointer_move)(void *user, int x, int y);
    void (*on_pointer_button)(void *user, int x, int y, uint32_t button, bool pressed);
    void (*on_pointer_leave)(void *user);
    void (*on_scroll)(void *user, double delta_y);
    void (*on_resize)(void *user, int pw, int ph, int ui_scale);
    void (*on_drop)(void *user, const char *data, size_t len);
    void (*on_close)(void *user);
} kdown_wl_cb_t;

struct kdown_wl;

struct kdown_wl *wl_create(const char *app_id, const char *title,
                           int init_w, int init_h,
                           const kdown_wl_cb_t *cb, void *user);
void wl_destroy(struct kdown_wl *wl);

/* Event loop & flush integration */
int wl_fd(const struct kdown_wl *wl);
bool wl_can_draw(const struct kdown_wl *wl);
bool wl_needs_flush(const struct kdown_wl *wl);
bool wl_flush(struct kdown_wl *wl);
bool wl_prepare_read(struct kdown_wl *wl);
bool wl_finish_read(struct kdown_wl *wl, bool readable);

/* Key repeat scheduling (monotonic ms, -1 when not repeating) */
int64_t wl_repeat_next_ms(const struct kdown_wl *wl);
void wl_repeat_tick(struct kdown_wl *wl, int64_t now_ms);

/* Frame rendering (2-slot memfd XRGB8888 SHM ring) */
void wl_get_size(const struct kdown_wl *wl, int *pw, int *ph, int *ui_scale);
uint32_t *wl_begin_frame(struct kdown_wl *wl, int *pw, int *ph,
                         int *stride_px, int *ui_scale);
bool wl_end_frame(struct kdown_wl *wl);

/* Window metadata, cursor, clipboard */
void wl_set_title(struct kdown_wl *wl, const char *title);
void wl_set_cursor(struct kdown_wl *wl, wl_cursor_t cursor);
bool wl_clipboard_read(struct kdown_wl *wl, char *buf, size_t cap, size_t *out_len);

#endif /* KDOWN_WL_H */
