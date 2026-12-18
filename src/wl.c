#include "wl.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#include <wayland-client.h>
#include <wayland-cursor.h>
#include <xkbcommon/xkbcommon.h>

#include "xdg-shell-client-protocol.h"
#include "xdg-decoration-unstable-v1-client-protocol.h"
#include "viewporter-client-protocol.h"
#include "fractional-scale-v1-client-protocol.h"
#include "tablet-unstable-v2-client-protocol.h"
#include "cursor-shape-v1-client-protocol.h"

#define WL_MIN_DIM         1
#define WL_MAX_DIM         16384
#define WL_SHM_SLOTS       2
#define WL_DROP_MAX_BYTES  (256u * 1024u)
#define WL_DROP_TIMEOUT_MS 500
#define WL_CLIP_TIMEOUT_MS 300

typedef struct {
    struct wl_buffer *buf;
    uint32_t *pixels;
    size_t bytes;
    int fd;
    int w;
    int h;
    bool busy;
} shm_slot_t;

typedef struct wl_offer_node {
    struct wl_data_offer *offer;
    bool has_uri_list;
    bool has_utf8;
    bool has_plain;
    struct wl_offer_node *next;
} wl_offer_node_t;

struct kdown_wl {
    /* Core Wayland globals */
    struct wl_display *display;
    struct wl_registry *registry;
    struct wl_compositor *compositor;
    struct wl_shm *shm;
    struct xdg_wm_base *xdg_wm_base;
    struct wl_seat *seat;
    struct wp_viewporter *viewporter;
    struct wp_fractional_scale_manager_v1 *frac_mgr;
    struct zxdg_decoration_manager_v1 *deco_mgr;
    struct wp_cursor_shape_manager_v1 *cursor_shape_mgr;
    struct wl_data_device_manager *data_dev_mgr;

    /* Surface & toplevel */
    struct wl_surface *surface;
    struct xdg_surface *xdg_surf;
    struct xdg_toplevel *xdg_tl;
    struct zxdg_toplevel_decoration_v1 *xdg_deco;
    struct wp_viewport *viewport;
    struct wp_fractional_scale_v1 *frac_scale;
    struct wl_callback *frame_cb;

    /* Input devices */
    struct wl_keyboard *keyboard;
    struct wl_pointer *pointer;
    struct wp_cursor_shape_device_v1 *cursor_shape_dev;
    struct wl_data_device *data_dev;

    /* Lazy cursor-theme fallback (only if cursor_shape_mgr == NULL) */
    struct wl_cursor_theme *cursor_theme;
    struct wl_surface *cursor_surf;
    int cursor_theme_scale;
    wl_cursor_t want_cursor;
    wl_cursor_t active_cursor;

    /* XKB state */
    struct xkb_context *xkb_ctx;
    struct xkb_keymap *xkb_keymap;
    struct xkb_state *xkb_state;
    uint32_t mods;

    /* Key repeat state */
    int repeat_rate;
    int repeat_delay;
    bool repeating;
    uint32_t repeat_keycode;
    uint32_t repeat_keysym;
    char repeat_utf8[32];
    int64_t repeat_next_ms;

    /* Pointer state */
    bool ptr_inside;
    uint32_t ptr_enter_serial;
    double ptr_lx;
    double ptr_ly;
    int ptr_px;
    int ptr_py;
    double scroll_accum;

    /* Data offers (clipboard + DnD) */
    wl_offer_node_t *offers;
    wl_offer_node_t *sel_offer;
    wl_offer_node_t *dnd_offer;
    uint32_t dnd_serial;

    /* Geometry & scaling */
    int logical_w;
    int logical_h;
    int pending_w;
    int pending_h;
    int phys_w;
    int phys_h;
    int scale_120;
    int ui_scale;
    int last_reported_pw;
    int last_reported_ph;
    int last_reported_scale;

    /* SHM double-buffer ring */
    shm_slot_t slots[WL_SHM_SLOTS];
    int active_slot;

    /* Frame & flush state */
    bool configured;
    bool configure_pending;
    bool frame_pending;
    bool needs_flush;
    bool read_prepared;

    /* User callbacks */
    kdown_wl_cb_t cb;
    void *user;
};

static int64_t now_mono_ms(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0;
    return (int64_t)ts.tv_sec * 1000 + (int64_t)(ts.tv_nsec / 1000000);
}

static int clamp_dim(int v) {
    if (v < WL_MIN_DIM) return WL_MIN_DIM;
    if (v > WL_MAX_DIM) return WL_MAX_DIM;
    return v;
}

static void recompute_dims(struct kdown_wl *wl) {
    int lw = clamp_dim(wl->logical_w);
    int lh = clamp_dim(wl->logical_h);
    wl->logical_w = lw;
    wl->logical_h = lh;

    if (wl->viewport && wl->frac_scale) {
        int s120 = wl->scale_120;
        if (s120 < 60) s120 = 120;
        if (s120 > 1920) s120 = 1920;
        int64_t pw = ((int64_t)lw * s120 + 60) / 120;
        int64_t ph = ((int64_t)lh * s120 + 60) / 120;
        wl->phys_w = clamp_dim((int)pw);
        wl->phys_h = clamp_dim((int)ph);
        int us = (s120 + 60) / 120;
        if (us < 1) us = 1;
        if (us > 16) us = 16;
        wl->ui_scale = us;
    } else {
        wl->phys_w = lw;
        wl->phys_h = lh;
        wl->ui_scale = 1;
    }
}

static void update_ptr_phys(struct kdown_wl *wl) {
    if (wl->logical_w > 0 && wl->logical_h > 0) {
        double sx = (double)wl->phys_w / (double)wl->logical_w;
        double sy = (double)wl->phys_h / (double)wl->logical_h;
        wl->ptr_px = (int)(wl->ptr_lx * sx + 0.5);
        wl->ptr_py = (int)(wl->ptr_ly * sy + 0.5);
    } else {
        wl->ptr_px = (int)wl->ptr_lx;
        wl->ptr_py = (int)wl->ptr_ly;
    }
}

static void shm_slot_free(shm_slot_t *s) {
    if (!s) return;
    if (s->buf) {
        wl_buffer_destroy(s->buf);
        s->buf = NULL;
    }
    if (s->pixels && s->bytes > 0) {
        munmap(s->pixels, s->bytes);
        s->pixels = NULL;
    }
    if (s->fd >= 0) {
        close(s->fd);
        s->fd = -1;
    }
    s->bytes = 0;
    s->w = 0;
    s->h = 0;
    s->busy = false;
}

static void shm_reclaim_mismatched(struct kdown_wl *wl, bool force_busy) {
    for (int i = 0; i < WL_SHM_SLOTS; i++) {
        shm_slot_t *s = &wl->slots[i];
        if (!s->buf) continue;
        if (s->w != wl->phys_w || s->h != wl->phys_h) {
            if (!s->busy || force_busy) {
                shm_slot_free(s);
            }
        }
    }
}

static void buf_release(void *data, struct wl_buffer *buf) {
    struct kdown_wl *wl = data;
    for (int i = 0; i < WL_SHM_SLOTS; i++) {
        shm_slot_t *s = &wl->slots[i];
        if (s->buf == buf) {
            s->busy = false;
            if (s->w != wl->phys_w || s->h != wl->phys_h) {
                shm_slot_free(s);
            }
            return;
        }
    }
}

static const struct wl_buffer_listener buf_listener = {
    .release = buf_release,
};

static bool shm_slot_alloc(struct kdown_wl *wl, shm_slot_t *s, int w, int h) {
    shm_slot_free(s);
    w = clamp_dim(w);
    h = clamp_dim(h);

    uint64_t stride = (uint64_t)w * 4ULL;
    uint64_t bytes = stride * (uint64_t)h;
    if (stride > (uint64_t)INT32_MAX || bytes == 0 || bytes > (uint64_t)INT32_MAX) {
        return false;
    }

    int fd = memfd_create("kdown-shm", MFD_CLOEXEC);
    if (fd < 0) return false;
    if (ftruncate(fd, (off_t)bytes) != 0) {
        close(fd);
        return false;
    }

    void *mem = mmap(NULL, (size_t)bytes, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (mem == MAP_FAILED) {
        close(fd);
        return false;
    }

    struct wl_shm_pool *pool = wl_shm_create_pool(wl->shm, fd, (int32_t)bytes);
    if (!pool) {
        munmap(mem, (size_t)bytes);
        close(fd);
        return false;
    }

    struct wl_buffer *buf = wl_shm_pool_create_buffer(
        pool, 0, w, h, (int32_t)stride, WL_SHM_FORMAT_XRGB8888);
    wl_shm_pool_destroy(pool);
    if (!buf) {
        munmap(mem, (size_t)bytes);
        close(fd);
        return false;
    }

    wl_buffer_add_listener(buf, &buf_listener, wl);
    s->buf = buf;
    s->pixels = (uint32_t *)mem;
    s->bytes = (size_t)bytes;
    s->fd = fd;
    s->w = w;
    s->h = h;
    s->busy = false;
    return true;
}

static void notify_resize_once(struct kdown_wl *wl) {
    if (wl->phys_w == wl->last_reported_pw &&
        wl->phys_h == wl->last_reported_ph &&
        wl->ui_scale == wl->last_reported_scale) {
        return;
    }
    wl->last_reported_pw = wl->phys_w;
    wl->last_reported_ph = wl->phys_h;
    wl->last_reported_scale = wl->ui_scale;
    if (wl->cb.on_resize) {
        wl->cb.on_resize(wl->user, wl->phys_w, wl->phys_h, wl->ui_scale);
    }
}

/* --- Cursor helpers --- */

static void apply_cursor(struct kdown_wl *wl, bool force) {
    if (!wl->pointer || !wl->ptr_inside || wl->ptr_enter_serial == 0) return;
    if (!force && wl->active_cursor == wl->want_cursor) return;

    if (wl->cursor_shape_dev) {
        enum wp_cursor_shape_device_v1_shape shape =
            WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_DEFAULT;
        if (wl->want_cursor == WL_CURSOR_POINTER) {
            shape = WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_POINTER;
        } else if (wl->want_cursor == WL_CURSOR_TEXT) {
            shape = WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_TEXT;
        }
        wp_cursor_shape_device_v1_set_shape(
            wl->cursor_shape_dev, wl->ptr_enter_serial, shape);
        wl->active_cursor = wl->want_cursor;
        return;
    }

    /* Lazy wayland-cursor fallback when cursor-shape protocol is absent */
    int sc = wl->ui_scale > 0 ? wl->ui_scale : 1;
    if (!wl->cursor_theme || wl->cursor_theme_scale != sc) {
        if (wl->cursor_theme) wl_cursor_theme_destroy(wl->cursor_theme);
        wl->cursor_theme = wl_cursor_theme_load(NULL, 24 * sc, wl->shm);
        wl->cursor_theme_scale = sc;
    }
    if (!wl->cursor_theme) return;
    if (!wl->cursor_surf && wl->compositor) {
        wl->cursor_surf = wl_compositor_create_surface(wl->compositor);
    }
    if (!wl->cursor_surf) return;

    struct wl_cursor *cur = NULL;
    if (wl->want_cursor == WL_CURSOR_POINTER) {
        cur = wl_cursor_theme_get_cursor(wl->cursor_theme, "pointer");
        if (!cur) cur = wl_cursor_theme_get_cursor(wl->cursor_theme, "hand2");
    } else if (wl->want_cursor == WL_CURSOR_TEXT) {
        cur = wl_cursor_theme_get_cursor(wl->cursor_theme, "text");
        if (!cur) cur = wl_cursor_theme_get_cursor(wl->cursor_theme, "xterm");
    }
    if (!cur) cur = wl_cursor_theme_get_cursor(wl->cursor_theme, "left_ptr");
    if (!cur || cur->image_count == 0) return;

    struct wl_cursor_image *img = cur->images[0];
    struct wl_buffer *cbuf = wl_cursor_image_get_buffer(img);
    if (!cbuf) return;

    wl_surface_set_buffer_scale(wl->cursor_surf, sc);
    wl_pointer_set_cursor(wl->pointer, wl->ptr_enter_serial, wl->cursor_surf,
                          (int32_t)(img->hotspot_x / (uint32_t)sc),
                          (int32_t)(img->hotspot_y / (uint32_t)sc));
    wl_surface_attach(wl->cursor_surf, cbuf, 0, 0);
    wl_surface_damage_buffer(wl->cursor_surf, 0, 0,
                             (int32_t)img->width, (int32_t)img->height);
    wl_surface_commit(wl->cursor_surf);
    wl->active_cursor = wl->want_cursor;
}

/* --- Data offers (clipboard + DnD) --- */

static wl_offer_node_t *offer_find(struct kdown_wl *wl, struct wl_data_offer *o) {
    for (wl_offer_node_t *n = wl->offers; n; n = n->next) {
        if (n->offer == o) return n;
    }
    return NULL;
}

static void offer_destroy(struct kdown_wl *wl, wl_offer_node_t *target) {
    if (!target) return;
    wl_offer_node_t **pp = &wl->offers;
    while (*pp) {
        if (*pp == target) {
            *pp = target->next;
            break;
        }
        pp = &(*pp)->next;
    }
    if (wl->sel_offer == target) wl->sel_offer = NULL;
    if (wl->dnd_offer == target) wl->dnd_offer = NULL;
    if (target->offer) wl_data_offer_destroy(target->offer);
    free(target);
}

static void offer_handle_offer(void *data, struct wl_data_offer *offer, const char *mime) {
    (void)offer;
    wl_offer_node_t *n = data;
    if (!n || !mime) return;
    if (strcmp(mime, "text/uri-list") == 0) n->has_uri_list = true;
    else if (strcmp(mime, "text/plain;charset=utf-8") == 0) n->has_utf8 = true;
    else if (strcmp(mime, "text/plain") == 0) n->has_plain = true;
}

static void offer_handle_source_actions(void *data, struct wl_data_offer *offer,
                                        uint32_t actions) {
    (void)data; (void)offer; (void)actions;
}

static void offer_handle_action(void *data, struct wl_data_offer *offer,
                                uint32_t action) {
    (void)data; (void)offer; (void)action;
}

static const struct wl_data_offer_listener data_offer_listener = {
    .offer = offer_handle_offer,
    .source_actions = offer_handle_source_actions,
    .action = offer_handle_action,
};

static bool read_offer_mime(struct kdown_wl *wl, struct wl_data_offer *offer,
                            const char *mime, char *buf, size_t cap,
                            size_t *out_len, int timeout_ms) {
    if (!wl || !offer || !mime || !buf || cap < 2) return false;
    int pfd[2];
    if (pipe2(pfd, O_NONBLOCK | O_CLOEXEC) != 0) return false;

    wl_data_offer_receive(offer, mime, pfd[1]);
    close(pfd[1]);
    wl_display_flush(wl->display);

    size_t max_read = cap - 1;
    if (max_read > WL_DROP_MAX_BYTES) max_read = WL_DROP_MAX_BYTES;
    size_t total = 0;
    int64_t deadline = now_mono_ms() + timeout_ms;

    for (;;) {
        int64_t now = now_mono_ms();
        int rem = (now < deadline) ? (int)(deadline - now) : 0;
        struct pollfd fds[1] = {{ .fd = pfd[0], .events = POLLIN }};
        int pr = poll(fds, 1, rem);
        if (pr < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (pr == 0) break;

        if (fds[0].revents & (POLLIN | POLLHUP)) {
            ssize_t r = read(pfd[0], buf + total, max_read - total);
            if (r > 0) {
                total += (size_t)r;
                if (total >= max_read) break;
            } else if (r == 0) {
                break;
            } else if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) {
                break;
            }
        }
        if (fds[0].revents & POLLERR) break;
    }

    close(pfd[0]);
    buf[total] = '\0';
    if (out_len) *out_len = total;
    return total > 0;
}

static void ddev_data_offer(void *data, struct wl_data_device *dev,
                            struct wl_data_offer *id) {
    (void)dev;
    struct kdown_wl *wl = data;
    if (!id) return;
    wl_offer_node_t *n = calloc(1, sizeof(*n));
    if (!n) {
        wl_data_offer_destroy(id);
        return;
    }
    n->offer = id;
    n->next = wl->offers;
    wl->offers = n;
    wl_data_offer_add_listener(id, &data_offer_listener, n);
}

static const char *pick_dnd_mime(const wl_offer_node_t *n) {
    if (!n) return NULL;
    if (n->has_uri_list) return "text/uri-list";
    if (n->has_utf8) return "text/plain;charset=utf-8";
    if (n->has_plain) return "text/plain";
    return NULL;
}

static void ddev_enter(void *data, struct wl_data_device *dev, uint32_t serial,
                       struct wl_surface *surf, wl_fixed_t x, wl_fixed_t y,
                       struct wl_data_offer *id) {
    (void)dev; (void)surf; (void)x; (void)y;
    struct kdown_wl *wl = data;
    if (wl->dnd_offer && wl->dnd_offer->offer != id) {
        offer_destroy(wl, wl->dnd_offer);
    }
    wl->dnd_serial = serial;
    wl->dnd_offer = id ? offer_find(wl, id) : NULL;
    if (wl->dnd_offer) {
        const char *mime = pick_dnd_mime(wl->dnd_offer);
        wl_data_offer_accept(wl->dnd_offer->offer, serial, mime);
        if (wl_data_offer_get_version(wl->dnd_offer->offer) >= 3) {
            wl_data_offer_set_actions(
                wl->dnd_offer->offer,
                WL_DATA_DEVICE_MANAGER_DND_ACTION_COPY,
                WL_DATA_DEVICE_MANAGER_DND_ACTION_COPY);
        }
    }
}

static void ddev_leave(void *data, struct wl_data_device *dev) {
    (void)dev;
    struct kdown_wl *wl = data;
    if (wl->dnd_offer) {
        offer_destroy(wl, wl->dnd_offer);
    }
}

static void ddev_motion(void *data, struct wl_data_device *dev, uint32_t time_ms,
                        wl_fixed_t x, wl_fixed_t y) {
    (void)dev; (void)time_ms; (void)x; (void)y;
    struct kdown_wl *wl = data;
    if (wl->dnd_offer) {
        const char *mime = pick_dnd_mime(wl->dnd_offer);
        wl_data_offer_accept(wl->dnd_offer->offer, wl->dnd_serial, mime);
    }
}

static void ddev_drop(void *data, struct wl_data_device *dev) {
    (void)dev;
    struct kdown_wl *wl = data;
    wl_offer_node_t *n = wl->dnd_offer;
    if (!n) return;

    const char *mime = pick_dnd_mime(n);
    if (mime) {
        char *buf = malloc(WL_DROP_MAX_BYTES + 1);
        if (buf) {
            size_t len = 0;
            bool ok = read_offer_mime(wl, n->offer, mime, buf,
                                      WL_DROP_MAX_BYTES + 1, &len,
                                      WL_DROP_TIMEOUT_MS);
            if (wl_data_offer_get_version(n->offer) >= 3) {
                wl_data_offer_finish(n->offer);
            }
            offer_destroy(wl, n);
            if (ok && wl->cb.on_drop) {
                wl->cb.on_drop(wl->user, buf, len);
            }
            free(buf);
            return;
        }
    }
    offer_destroy(wl, n);
}

static void ddev_selection(void *data, struct wl_data_device *dev,
                           struct wl_data_offer *id) {
    (void)dev;
    struct kdown_wl *wl = data;
    if (wl->sel_offer && wl->sel_offer->offer != id) {
        offer_destroy(wl, wl->sel_offer);
    }
    wl->sel_offer = id ? offer_find(wl, id) : NULL;
}

static const struct wl_data_device_listener data_dev_listener = {
    .data_offer = ddev_data_offer,
    .enter = ddev_enter,
    .leave = ddev_leave,
    .motion = ddev_motion,
    .drop = ddev_drop,
    .selection = ddev_selection,
};

/* --- Keyboard --- */

static void kbd_keymap(void *data, struct wl_keyboard *kbd, uint32_t format,
                       int32_t fd, uint32_t size) {
    (void)kbd;
    struct kdown_wl *wl = data;
    if (format != WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1 || size == 0) {
        close(fd);
        return;
    }
    char *map_str = mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, 0);
    close(fd);
    if (map_str == MAP_FAILED) return;

    if (!wl->xkb_ctx) wl->xkb_ctx = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
    struct xkb_keymap *km = wl->xkb_ctx
        ? xkb_keymap_new_from_string(wl->xkb_ctx, map_str,
                                     XKB_KEYMAP_FORMAT_TEXT_V1,
                                     XKB_KEYMAP_COMPILE_NO_FLAGS)
        : NULL;
    munmap(map_str, size);
    if (!km) return;

    struct xkb_state *st = xkb_state_new(km);
    if (!st) {
        xkb_keymap_unref(km);
        return;
    }
    if (wl->xkb_state) xkb_state_unref(wl->xkb_state);
    if (wl->xkb_keymap) xkb_keymap_unref(wl->xkb_keymap);
    wl->xkb_keymap = km;
    wl->xkb_state = st;
}

static void kbd_enter(void *data, struct wl_keyboard *kbd, uint32_t serial,
                      struct wl_surface *surf, struct wl_array *keys) {
    (void)data; (void)kbd; (void)serial; (void)surf; (void)keys;
}

static void kbd_leave(void *data, struct wl_keyboard *kbd, uint32_t serial,
                      struct wl_surface *surf) {
    (void)kbd; (void)serial; (void)surf;
    struct kdown_wl *wl = data;
    wl->repeating = false;
    wl->mods = 0;
}

static void kbd_key(void *data, struct wl_keyboard *kbd, uint32_t serial,
                    uint32_t time_ms, uint32_t key, uint32_t state) {
    (void)kbd; (void)serial; (void)time_ms;
    struct kdown_wl *wl = data;
    if (!wl->xkb_state) return;

    uint32_t keycode = key + 8;
    if (state == WL_KEYBOARD_KEY_STATE_RELEASED) {
        if (wl->repeating && wl->repeat_keycode == keycode) {
            wl->repeating = false;
        }
        return;
    }
    if (state != WL_KEYBOARD_KEY_STATE_PRESSED) return;

    xkb_keysym_t sym = xkb_state_key_get_one_sym(wl->xkb_state, keycode);
    char utf8[32] = {0};
    int n = xkb_state_key_get_utf8(wl->xkb_state, keycode, utf8, sizeof(utf8));
    if (n < 0 || (size_t)n >= sizeof(utf8)) utf8[0] = '\0';

    if (wl->repeat_rate > 0 && wl->xkb_keymap &&
        xkb_keymap_key_repeats(wl->xkb_keymap, keycode)) {
        wl->repeating = true;
        wl->repeat_keycode = keycode;
        wl->repeat_keysym = (uint32_t)sym;
        memcpy(wl->repeat_utf8, utf8, sizeof(wl->repeat_utf8));
        wl->repeat_next_ms = now_mono_ms() + (wl->repeat_delay > 0 ? wl->repeat_delay : 400);
    } else {
        wl->repeating = false;
    }

    if (wl->cb.on_key) {
        wl->cb.on_key(wl->user, (uint32_t)sym, wl->mods, utf8);
    }
}

static void kbd_modifiers(void *data, struct wl_keyboard *kbd, uint32_t serial,
                          uint32_t depressed, uint32_t latched, uint32_t locked,
                          uint32_t group) {
    (void)kbd; (void)serial;
    struct kdown_wl *wl = data;
    if (!wl->xkb_state) return;
    xkb_state_update_mask(wl->xkb_state, depressed, latched, locked, 0, 0, group);

    uint32_t m = 0;
    if (xkb_state_mod_name_is_active(wl->xkb_state, XKB_MOD_NAME_SHIFT,
                                     XKB_STATE_MODS_EFFECTIVE) > 0) m |= WL_MOD_SHIFT;
    if (xkb_state_mod_name_is_active(wl->xkb_state, XKB_MOD_NAME_CTRL,
                                     XKB_STATE_MODS_EFFECTIVE) > 0) m |= WL_MOD_CTRL;
    if (xkb_state_mod_name_is_active(wl->xkb_state, XKB_MOD_NAME_ALT,
                                     XKB_STATE_MODS_EFFECTIVE) > 0) m |= WL_MOD_ALT;
    if (xkb_state_mod_name_is_active(wl->xkb_state, XKB_MOD_NAME_LOGO,
                                     XKB_STATE_MODS_EFFECTIVE) > 0) m |= WL_MOD_LOGO;
    wl->mods = m;
}

static void kbd_repeat_info(void *data, struct wl_keyboard *kbd,
                            int32_t rate, int32_t delay) {
    (void)kbd;
    struct kdown_wl *wl = data;
    wl->repeat_rate = rate;
    wl->repeat_delay = delay;
}

static const struct wl_keyboard_listener kbd_listener = {
    .keymap = kbd_keymap,
    .enter = kbd_enter,
    .leave = kbd_leave,
    .key = kbd_key,
    .modifiers = kbd_modifiers,
    .repeat_info = kbd_repeat_info,
};

/* --- Pointer --- */

static void ptr_enter(void *data, struct wl_pointer *ptr, uint32_t serial,
                      struct wl_surface *surf, wl_fixed_t sx, wl_fixed_t sy) {
    (void)ptr; (void)surf;
    struct kdown_wl *wl = data;
    wl->ptr_inside = true;
    wl->ptr_enter_serial = serial;
    wl->ptr_lx = wl_fixed_to_double(sx);
    wl->ptr_ly = wl_fixed_to_double(sy);
    update_ptr_phys(wl);
    apply_cursor(wl, true);
    if (wl->cb.on_pointer_move) {
        wl->cb.on_pointer_move(wl->user, wl->ptr_px, wl->ptr_py);
    }
}

static void ptr_leave(void *data, struct wl_pointer *ptr, uint32_t serial,
                      struct wl_surface *surf) {
    (void)ptr; (void)serial; (void)surf;
    struct kdown_wl *wl = data;
    wl->ptr_inside = false;
    wl->ptr_enter_serial = 0;
    if (wl->cb.on_pointer_leave) {
        wl->cb.on_pointer_leave(wl->user);
    }
}

static void ptr_motion(void *data, struct wl_pointer *ptr, uint32_t time_ms,
                       wl_fixed_t sx, wl_fixed_t sy) {
    (void)ptr; (void)time_ms;
    struct kdown_wl *wl = data;
    wl->ptr_lx = wl_fixed_to_double(sx);
    wl->ptr_ly = wl_fixed_to_double(sy);
    update_ptr_phys(wl);
    if (wl->cb.on_pointer_move) {
        wl->cb.on_pointer_move(wl->user, wl->ptr_px, wl->ptr_py);
    }
}

static void ptr_button(void *data, struct wl_pointer *ptr, uint32_t serial,
                       uint32_t time_ms, uint32_t button, uint32_t state) {
    (void)ptr; (void)serial; (void)time_ms;
    struct kdown_wl *wl = data;
    if (wl->cb.on_pointer_button) {
        wl->cb.on_pointer_button(wl->user, wl->ptr_px, wl->ptr_py, button,
                                 state == WL_POINTER_BUTTON_STATE_PRESSED);
    }
}

static void ptr_axis(void *data, struct wl_pointer *ptr, uint32_t time_ms,
                     uint32_t axis, wl_fixed_t value) {
    (void)ptr; (void)time_ms;
    struct kdown_wl *wl = data;
    if (axis == WL_POINTER_AXIS_VERTICAL_SCROLL) {
        wl->scroll_accum += wl_fixed_to_double(value) / 15.0;
    }
}

static void ptr_frame(void *data, struct wl_pointer *ptr) {
    (void)ptr;
    struct kdown_wl *wl = data;
    if (wl->scroll_accum != 0.0) {
        double d = wl->scroll_accum;
        wl->scroll_accum = 0.0;
        if (wl->cb.on_scroll) {
            wl->cb.on_scroll(wl->user, d);
        }
    }
}

static void ptr_axis_source(void *data, struct wl_pointer *ptr, uint32_t src) {
    (void)data; (void)ptr; (void)src;
}

static void ptr_axis_stop(void *data, struct wl_pointer *ptr, uint32_t time_ms,
                          uint32_t axis) {
    (void)data; (void)ptr; (void)time_ms; (void)axis;
}

static void ptr_axis_discrete(void *data, struct wl_pointer *ptr, uint32_t axis,
                              int32_t discrete) {
    (void)data; (void)ptr; (void)axis; (void)discrete;
}

static const struct wl_pointer_listener ptr_listener = {
    .enter = ptr_enter,
    .leave = ptr_leave,
    .motion = ptr_motion,
    .button = ptr_button,
    .axis = ptr_axis,
    .frame = ptr_frame,
    .axis_source = ptr_axis_source,
    .axis_stop = ptr_axis_stop,
    .axis_discrete = ptr_axis_discrete,
};

/* --- Seat --- */

static void seat_capabilities(void *data, struct wl_seat *seat, uint32_t caps) {
    struct kdown_wl *wl = data;

    if ((caps & WL_SEAT_CAPABILITY_KEYBOARD) && !wl->keyboard) {
        wl->keyboard = wl_seat_get_keyboard(seat);
        wl_keyboard_add_listener(wl->keyboard, &kbd_listener, wl);
    } else if (!(caps & WL_SEAT_CAPABILITY_KEYBOARD) && wl->keyboard) {
        wl_keyboard_release(wl->keyboard);
        wl->keyboard = NULL;
        wl->repeating = false;
        wl->mods = 0;
    }

    if ((caps & WL_SEAT_CAPABILITY_POINTER) && !wl->pointer) {
        wl->pointer = wl_seat_get_pointer(seat);
        wl_pointer_add_listener(wl->pointer, &ptr_listener, wl);
        if (wl->cursor_shape_mgr) {
            wl->cursor_shape_dev = wp_cursor_shape_manager_v1_get_pointer(
                wl->cursor_shape_mgr, wl->pointer);
        }
    } else if (!(caps & WL_SEAT_CAPABILITY_POINTER) && wl->pointer) {
        if (wl->cursor_shape_dev) {
            wp_cursor_shape_device_v1_destroy(wl->cursor_shape_dev);
            wl->cursor_shape_dev = NULL;
        }
        wl_pointer_release(wl->pointer);
        wl->pointer = NULL;
        wl->ptr_inside = false;
        wl->ptr_enter_serial = 0;
        wl->scroll_accum = 0.0;
        if (wl->cb.on_pointer_leave) wl->cb.on_pointer_leave(wl->user);
    }
}

static void seat_name(void *data, struct wl_seat *seat, const char *name) {
    (void)data; (void)seat; (void)name;
}

static const struct wl_seat_listener seat_listener = {
    .capabilities = seat_capabilities,
    .name = seat_name,
};

/* --- XDG Shell & Fractional Scale & Frame Callback --- */

static void xdg_wm_ping(void *data, struct xdg_wm_base *wm, uint32_t serial) {
    (void)data;
    xdg_wm_base_pong(wm, serial);
}

static const struct xdg_wm_base_listener xdg_wm_listener = {
    .ping = xdg_wm_ping,
};

static void xdg_surf_configure(void *data, struct xdg_surface *surf, uint32_t serial) {
    struct kdown_wl *wl = data;
    xdg_surface_ack_configure(surf, serial);
    if (wl->pending_w > 0) wl->logical_w = clamp_dim(wl->pending_w);
    if (wl->pending_h > 0) wl->logical_h = clamp_dim(wl->pending_h);
    recompute_dims(wl);
    update_ptr_phys(wl);
    shm_reclaim_mismatched(wl, false);

    wl->configured = true;
    wl->configure_pending = true;
    notify_resize_once(wl);
}

static const struct xdg_surface_listener xdg_surf_listener = {
    .configure = xdg_surf_configure,
};

static void xdg_tl_configure(void *data, struct xdg_toplevel *tl,
                             int32_t w, int32_t h, struct wl_array *states) {
    (void)tl; (void)states;
    struct kdown_wl *wl = data;
    wl->pending_w = (w > 0) ? clamp_dim(w) : wl->logical_w;
    wl->pending_h = (h > 0) ? clamp_dim(h) : wl->logical_h;
}

static void xdg_tl_close(void *data, struct xdg_toplevel *tl) {
    (void)tl;
    struct kdown_wl *wl = data;
    if (wl->cb.on_close) wl->cb.on_close(wl->user);
}

static const struct xdg_toplevel_listener xdg_tl_listener = {
    .configure = xdg_tl_configure,
    .close = xdg_tl_close,
};

static void frac_preferred_scale(void *data, struct wp_fractional_scale_v1 *fs,
                                 uint32_t scale) {
    (void)fs;
    struct kdown_wl *wl = data;
    int s120 = (scale < 60) ? 120 : (scale > 1920 ? 1920 : (int)scale);
    if (s120 == wl->scale_120) return;
    wl->scale_120 = s120;
    recompute_dims(wl);
    update_ptr_phys(wl);
    shm_reclaim_mismatched(wl, false);
    if (wl->configured) {
        wl->configure_pending = true;
        notify_resize_once(wl);
    }
}

static const struct wp_fractional_scale_v1_listener frac_listener = {
    .preferred_scale = frac_preferred_scale,
};

static void frame_done(void *data, struct wl_callback *cb, uint32_t time_ms) {
    (void)time_ms;
    struct kdown_wl *wl = data;
    if (wl->frame_cb == cb) wl->frame_cb = NULL;
    wl_callback_destroy(cb);
    wl->frame_pending = false;
}

static const struct wl_callback_listener frame_listener = {
    .done = frame_done,
};

/* --- Table-Driven Registry --- */

typedef struct {
    const char *name;
    const struct wl_interface *iface;
    uint32_t max_ver;
    size_t offset;
} reg_binding_t;

static const reg_binding_t reg_table[] = {
    { "wl_compositor", &wl_compositor_interface, 4,
      offsetof(struct kdown_wl, compositor) },
    { "wl_shm", &wl_shm_interface, 1,
      offsetof(struct kdown_wl, shm) },
    { "xdg_wm_base", &xdg_wm_base_interface, 2,
      offsetof(struct kdown_wl, xdg_wm_base) },
    { "wl_seat", &wl_seat_interface, 5,
      offsetof(struct kdown_wl, seat) },
    { "wp_viewporter", &wp_viewporter_interface, 1,
      offsetof(struct kdown_wl, viewporter) },
    { "wp_fractional_scale_manager_v1", &wp_fractional_scale_manager_v1_interface, 1,
      offsetof(struct kdown_wl, frac_mgr) },
    { "zxdg_decoration_manager_v1", &zxdg_decoration_manager_v1_interface, 1,
      offsetof(struct kdown_wl, deco_mgr) },
    { "wp_cursor_shape_manager_v1", &wp_cursor_shape_manager_v1_interface, 1,
      offsetof(struct kdown_wl, cursor_shape_mgr) },
    { "wl_data_device_manager", &wl_data_device_manager_interface, 3,
      offsetof(struct kdown_wl, data_dev_mgr) },
};

static void reg_global(void *data, struct wl_registry *reg, uint32_t id,
                       const char *iface, uint32_t ver) {
    struct kdown_wl *wl = data;
    for (size_t i = 0; i < sizeof(reg_table) / sizeof(reg_table[0]); i++) {
        if (strcmp(iface, reg_table[i].name) == 0) {
            void **slot = (void **)((char *)wl + reg_table[i].offset);
            if (*slot) return;
            uint32_t v = ver < reg_table[i].max_ver ? ver : reg_table[i].max_ver;
            *slot = wl_registry_bind(reg, id, reg_table[i].iface, v);
            return;
        }
    }
}

static void reg_global_remove(void *data, struct wl_registry *reg, uint32_t id) {
    (void)data; (void)reg; (void)id;
}

static const struct wl_registry_listener reg_listener = {
    .global = reg_global,
    .global_remove = reg_global_remove,
};

/* --- Public API --- */

struct kdown_wl *wl_create(const char *app_id, const char *title,
                           int init_w, int init_h,
                           const kdown_wl_cb_t *cb, void *user) {
    struct kdown_wl *wl = calloc(1, sizeof(*wl));
    if (!wl) return NULL;
    for (int i = 0; i < WL_SHM_SLOTS; i++) wl->slots[i].fd = -1;
    wl->active_slot = -1;
    wl->logical_w = clamp_dim(init_w > 0 ? init_w : 780);
    wl->logical_h = clamp_dim(init_h > 0 ? init_h : 500);
    wl->pending_w = wl->logical_w;
    wl->pending_h = wl->logical_h;
    wl->scale_120 = 120;
    wl->ui_scale = 1;
    wl->repeat_rate = 25;
    wl->repeat_delay = 400;
    if (cb) wl->cb = *cb;
    wl->user = user;

    wl->display = wl_display_connect(NULL);
    if (!wl->display) {
        wl_destroy(wl);
        return NULL;
    }

    wl->registry = wl_display_get_registry(wl->display);
    wl_registry_add_listener(wl->registry, &reg_listener, wl);
    wl_display_roundtrip(wl->display);

    if (!wl->compositor || !wl->shm || !wl->xdg_wm_base) {
        wl_destroy(wl);
        return NULL;
    }

    xdg_wm_base_add_listener(wl->xdg_wm_base, &xdg_wm_listener, wl);

    if (wl->seat) {
        wl_seat_add_listener(wl->seat, &seat_listener, wl);
        if (wl->data_dev_mgr) {
            wl->data_dev = wl_data_device_manager_get_data_device(
                wl->data_dev_mgr, wl->seat);
            wl_data_device_add_listener(wl->data_dev, &data_dev_listener, wl);
        }
    }

    wl->surface = wl_compositor_create_surface(wl->compositor);
    if (!wl->surface) {
        wl_destroy(wl);
        return NULL;
    }

    if (wl->viewporter) {
        wl->viewport = wp_viewporter_get_viewport(wl->viewporter, wl->surface);
        /* Guard fractional scale strictly on viewporter != NULL */
        if (wl->viewport && wl->frac_mgr) {
            wl->frac_scale = wp_fractional_scale_manager_v1_get_fractional_scale(
                wl->frac_mgr, wl->surface);
            wp_fractional_scale_v1_add_listener(wl->frac_scale, &frac_listener, wl);
        }
    }

    wl->xdg_surf = xdg_wm_base_get_xdg_surface(wl->xdg_wm_base, wl->surface);
    xdg_surface_add_listener(wl->xdg_surf, &xdg_surf_listener, wl);

    wl->xdg_tl = xdg_surface_get_toplevel(wl->xdg_surf);
    xdg_toplevel_add_listener(wl->xdg_tl, &xdg_tl_listener, wl);
    xdg_toplevel_set_app_id(wl->xdg_tl, app_id ? app_id : "kdown");
    xdg_toplevel_set_title(wl->xdg_tl, title ? title : "kdown");
    xdg_toplevel_set_min_size(wl->xdg_tl, 360, 240);

    if (wl->deco_mgr) {
        wl->xdg_deco = zxdg_decoration_manager_v1_get_toplevel_decoration(
            wl->deco_mgr, wl->xdg_tl);
        zxdg_toplevel_decoration_v1_set_mode(
            wl->xdg_deco, ZXDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE);
    }

    recompute_dims(wl);
    wl_surface_commit(wl->surface);
    wl_display_roundtrip(wl->display);
    return wl;
}

void wl_destroy(struct kdown_wl *wl) {
    if (!wl) return;
    if (wl->read_prepared && wl->display) {
        wl_display_cancel_read(wl->display);
        wl->read_prepared = false;
    }
    if (wl->frame_cb) {
        wl_callback_destroy(wl->frame_cb);
        wl->frame_cb = NULL;
    }

    for (int i = 0; i < WL_SHM_SLOTS; i++) {
        shm_slot_free(&wl->slots[i]);
    }

    while (wl->offers) {
        offer_destroy(wl, wl->offers);
    }

    if (wl->cursor_surf) wl_surface_destroy(wl->cursor_surf);
    if (wl->cursor_theme) wl_cursor_theme_destroy(wl->cursor_theme);
    if (wl->cursor_shape_dev) wp_cursor_shape_device_v1_destroy(wl->cursor_shape_dev);
    if (wl->data_dev) wl_data_device_release(wl->data_dev);
    if (wl->keyboard) wl_keyboard_release(wl->keyboard);
    if (wl->pointer) wl_pointer_release(wl->pointer);

    if (wl->xkb_state) xkb_state_unref(wl->xkb_state);
    if (wl->xkb_keymap) xkb_keymap_unref(wl->xkb_keymap);
    if (wl->xkb_ctx) xkb_context_unref(wl->xkb_ctx);

    if (wl->xdg_deco) zxdg_toplevel_decoration_v1_destroy(wl->xdg_deco);
    if (wl->xdg_tl) xdg_toplevel_destroy(wl->xdg_tl);
    if (wl->xdg_surf) xdg_surface_destroy(wl->xdg_surf);
    if (wl->frac_scale) wp_fractional_scale_v1_destroy(wl->frac_scale);
    if (wl->viewport) wp_viewport_destroy(wl->viewport);
    if (wl->surface) wl_surface_destroy(wl->surface);

    if (wl->data_dev_mgr) wl_data_device_manager_destroy(wl->data_dev_mgr);
    if (wl->cursor_shape_mgr) wp_cursor_shape_manager_v1_destroy(wl->cursor_shape_mgr);
    if (wl->deco_mgr) zxdg_decoration_manager_v1_destroy(wl->deco_mgr);
    if (wl->frac_mgr) wp_fractional_scale_manager_v1_destroy(wl->frac_mgr);
    if (wl->viewporter) wp_viewporter_destroy(wl->viewporter);
    if (wl->seat) wl_seat_release(wl->seat);
    if (wl->xdg_wm_base) xdg_wm_base_destroy(wl->xdg_wm_base);
    if (wl->shm) wl_shm_destroy(wl->shm);
    if (wl->compositor) wl_compositor_destroy(wl->compositor);
    if (wl->registry) wl_registry_destroy(wl->registry);
    if (wl->display) wl_display_disconnect(wl->display);

    free(wl);
}

int wl_fd(const struct kdown_wl *wl) {
    return (wl && wl->display) ? wl_display_get_fd(wl->display) : -1;
}

bool wl_can_draw(const struct kdown_wl *wl) {
    if (!wl) return false;
    /* Never stall xdg_surface.configure behind frame_pending */
    return wl->configured && (!wl->frame_pending || wl->configure_pending);
}

bool wl_needs_flush(const struct kdown_wl *wl) {
    return wl ? wl->needs_flush : false;
}

bool wl_flush(struct kdown_wl *wl) {
    if (!wl || !wl->display) return false;
    int r = wl_display_flush(wl->display);
    if (r < 0) {
        if (errno == EAGAIN) {
            wl->needs_flush = true;
            return true;
        }
        return false;
    }
    wl->needs_flush = false;
    return true;
}

bool wl_prepare_read(struct kdown_wl *wl) {
    if (!wl || !wl->display) return false;
    while (wl_display_prepare_read(wl->display) != 0) {
        if (wl_display_dispatch_pending(wl->display) < 0) return false;
    }
    wl->read_prepared = true;
    if (!wl_flush(wl)) {
        wl_display_cancel_read(wl->display);
        wl->read_prepared = false;
        return false;
    }
    return true;
}

bool wl_finish_read(struct kdown_wl *wl, bool readable) {
    if (!wl || !wl->display) return false;
    if (!wl->read_prepared) return true;
    wl->read_prepared = false;

    if (readable) {
        if (wl_display_read_events(wl->display) < 0) return false;
    } else {
        wl_display_cancel_read(wl->display);
    }
    return wl_display_dispatch_pending(wl->display) >= 0;
}

int64_t wl_repeat_next_ms(const struct kdown_wl *wl) {
    if (!wl || !wl->repeating || wl->repeat_rate <= 0) return -1;
    return wl->repeat_next_ms;
}

void wl_repeat_tick(struct kdown_wl *wl, int64_t now_ms) {
    if (!wl || !wl->repeating || wl->repeat_rate <= 0) return;
    if (now_ms < wl->repeat_next_ms) return;
    int step = 1000 / wl->repeat_rate;
    if (step < 1) step = 1;
    wl->repeat_next_ms = now_ms + step;
    if (wl->cb.on_key) {
        wl->cb.on_key(wl->user, wl->repeat_keysym, wl->mods, wl->repeat_utf8);
    }
}

void wl_get_size(const struct kdown_wl *wl, int *pw, int *ph, int *ui_scale) {
    if (!wl) return;
    if (pw) *pw = wl->phys_w;
    if (ph) *ph = wl->phys_h;
    if (ui_scale) *ui_scale = wl->ui_scale;
}

uint32_t *wl_begin_frame(struct kdown_wl *wl, int *pw, int *ph,
                         int *stride_px, int *ui_scale) {
    if (!wl || !wl->configured || !wl->shm) return NULL;

    int chosen = -1;
    /* Prefer a free slot already matching current physical size */
    for (int i = 0; i < WL_SHM_SLOTS; i++) {
        shm_slot_t *s = &wl->slots[i];
        if (!s->busy && s->buf && s->w == wl->phys_w && s->h == wl->phys_h) {
            chosen = i;
            break;
        }
    }
    /* Otherwise pick any free slot and allocate for current size */
    if (chosen < 0) {
        for (int i = 0; i < WL_SHM_SLOTS; i++) {
            if (!wl->slots[i].busy) {
                chosen = i;
                break;
            }
        }
    }
    /* If all slots are busy and dimensions changed, replace slot 0 immediately */
    if (chosen < 0) {
        for (int i = 0; i < WL_SHM_SLOTS; i++) {
            if (wl->slots[i].w != wl->phys_w || wl->slots[i].h != wl->phys_h) {
                chosen = i;
                break;
            }
        }
    }
    if (chosen < 0) return NULL;

    shm_slot_t *s = &wl->slots[chosen];
    if (!s->buf || s->w != wl->phys_w || s->h != wl->phys_h) {
        if (!shm_slot_alloc(wl, s, wl->phys_w, wl->phys_h)) return NULL;
    }

    wl->active_slot = chosen;
    if (pw) *pw = s->w;
    if (ph) *ph = s->h;
    if (stride_px) *stride_px = s->w;
    if (ui_scale) *ui_scale = wl->ui_scale;
    return s->pixels;
}

bool wl_end_frame(struct kdown_wl *wl) {
    if (!wl || wl->active_slot < 0 || wl->active_slot >= WL_SHM_SLOTS) return false;
    shm_slot_t *s = &wl->slots[wl->active_slot];
    wl->active_slot = -1;
    if (!s->buf) return false;

    if (wl->frame_cb) {
        wl_callback_destroy(wl->frame_cb);
        wl->frame_cb = NULL;
    }
    wl->frame_cb = wl_surface_frame(wl->surface);
    wl_callback_add_listener(wl->frame_cb, &frame_listener, wl);
    wl->frame_pending = true;
    wl->configure_pending = false;

    s->busy = true;
    wl_surface_attach(wl->surface, s->buf, 0, 0);

    if (wl->viewport) {
        wp_viewport_set_destination(wl->viewport, wl->logical_w, wl->logical_h);
    } else {
        wl_surface_set_buffer_scale(wl->surface, 1);
    }

    struct wl_region *opaque = wl_compositor_create_region(wl->compositor);
    if (opaque) {
        wl_region_add(opaque, 0, 0, wl->logical_w, wl->logical_h);
        wl_surface_set_opaque_region(wl->surface, opaque);
        wl_region_destroy(opaque);
    }

    wl_surface_damage_buffer(wl->surface, 0, 0, s->w, s->h);
    wl_surface_commit(wl->surface);
    return wl_flush(wl);
}

void wl_set_title(struct kdown_wl *wl, const char *title) {
    if (wl && wl->xdg_tl && title) {
        xdg_toplevel_set_title(wl->xdg_tl, title);
        wl_flush(wl);
    }
}

void wl_set_cursor(struct kdown_wl *wl, wl_cursor_t cursor) {
    if (!wl) return;
    wl->want_cursor = cursor;
    apply_cursor(wl, false);
}

bool wl_clipboard_read(struct kdown_wl *wl, char *buf, size_t cap, size_t *out_len) {
    if (!wl || !wl->sel_offer || !buf || cap < 2) {
        if (out_len) *out_len = 0;
        return false;
    }
    const char *mime = NULL;
    if (wl->sel_offer->has_utf8) mime = "text/plain;charset=utf-8";
    else if (wl->sel_offer->has_plain) mime = "text/plain";
    else if (wl->sel_offer->has_uri_list) mime = "text/uri-list";
    if (!mime) {
        if (out_len) *out_len = 0;
        return false;
    }
    return read_offer_mime(wl, wl->sel_offer->offer, mime, buf, cap,
                           out_len, WL_CLIP_TIMEOUT_MS);
}
