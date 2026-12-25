// Native C11 Linux window host for BloodCraft Desktop CAD.
// Supports Native Wayland (wl_shm + xdg-shell + xkbcommon) with automatic X11 fallback.
// Exports bc_win_* symbols.

#define _GNU_SOURCE

#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/cursorfont.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/input-event-codes.h>
#include <poll.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>
#include <wayland-cursor.h>
#include <xkbcommon/xkbcommon.h>

#include "xdg-shell-client-protocol.h"

enum {
    BC_EV_NONE = 0,
    BC_EV_CLOSE = 1,
    BC_EV_RESIZE = 2,
    BC_EV_MOUSE_DOWN = 3,
    BC_EV_MOUSE_UP = 4,
    BC_EV_MOUSE_MOVE = 5,
    BC_EV_WHEEL = 6,
    BC_EV_KEY_DOWN = 7
};

enum {
    BC_MOD_SHIFT = 1,
    BC_MOD_CTRL = 2,
    BC_MOD_ALT = 4
};

enum {
    BC_BACKEND_X11 = 1,
    BC_BACKEND_WAYLAND = 2
};

#define BC_EV_QUEUE_CAP 256

typedef struct BcQueuedEvent {
    int32_t type;
    int32_t a;
    int32_t b;
    int32_t c;
} BcQueuedEvent;

typedef struct BcWlBuffer {
    struct wl_buffer *buffer;
    uint8_t *data;
    size_t size;
    int32_t width;
    int32_t height;
    int busy;
} BcWlBuffer;

typedef struct BcWindow {
    int backend;
    int32_t width;
    int32_t height;

    // Event ring buffer (used by Wayland backend)
    BcQueuedEvent ev_q[BC_EV_QUEUE_CAP];
    int ev_head;
    int ev_tail;
    int ev_count;

    // X11 fields
    Display *x_dpy;
    int x_screen;
    Window x_win;
    GC x_gc;
    Atom x_wm_delete;
    Visual *x_visual;
    unsigned int x_depth;
    uint8_t *x_bgra_buf;
    size_t x_bgra_cap;
    int32_t x_frame_w;
    int32_t x_frame_h;

    // Wayland fields
    struct wl_display *wl_dpy;
    struct wl_registry *wl_reg;
    struct wl_compositor *wl_comp;
    struct wl_shm *wl_shm;
    struct xdg_wm_base *xdg_base;
    struct wl_seat *wl_seat;
    struct wl_pointer *wl_ptr;
    struct wl_keyboard *wl_kbd;
    struct wl_surface *wl_surf;
    struct xdg_surface *xdg_surf;
    struct xdg_toplevel *xdg_top;
    struct xkb_context *xkb_ctx;
    struct xkb_keymap *xkb_keymap;
    struct xkb_state *xkb_state;
    struct wl_cursor_theme *wl_cur_theme;
    struct wl_surface *wl_cur_surf;
    uint32_t ptr_enter_serial;
    int32_t cur_cursor_kind;
    Cursor x_cursors[4];
    BcWlBuffer wl_bufs[2];
    int wl_configured;
    int32_t wl_pending_w;
    int32_t wl_pending_h;
    int32_t ptr_x;
    int32_t ptr_y;
    int32_t kbd_mods;
} BcWindow;

static void bc_ev_push(BcWindow *ctx, int32_t type, int32_t a, int32_t b, int32_t c) {
    // Coalesce consecutive mouse move events if the queue already ends with one
    if (type == BC_EV_MOUSE_MOVE && ctx->ev_count > 0) {
        int prev = (ctx->ev_tail - 1 + BC_EV_QUEUE_CAP) % BC_EV_QUEUE_CAP;
        if (ctx->ev_q[prev].type == BC_EV_MOUSE_MOVE) {
            ctx->ev_q[prev].a = a;
            ctx->ev_q[prev].b = b;
            ctx->ev_q[prev].c = c;
            return;
        }
    }
    if (ctx->ev_count >= BC_EV_QUEUE_CAP) {
        // Drop oldest to avoid deadlock, unless it is a close event
        if (ctx->ev_q[ctx->ev_head].type == BC_EV_CLOSE) {
            return;
        }
        ctx->ev_head = (ctx->ev_head + 1) % BC_EV_QUEUE_CAP;
        ctx->ev_count -= 1;
    }
    ctx->ev_q[ctx->ev_tail].type = type;
    ctx->ev_q[ctx->ev_tail].a = a;
    ctx->ev_q[ctx->ev_tail].b = b;
    ctx->ev_q[ctx->ev_tail].c = c;
    ctx->ev_tail = (ctx->ev_tail + 1) % BC_EV_QUEUE_CAP;
    ctx->ev_count += 1;
}

static int bc_ev_pop(BcWindow *ctx, int32_t *t, int32_t *a, int32_t *b, int32_t *c) {
    if (ctx->ev_count <= 0) {
        return 0;
    }
    BcQueuedEvent ev = ctx->ev_q[ctx->ev_head];
    ctx->ev_head = (ctx->ev_head + 1) % BC_EV_QUEUE_CAP;
    ctx->ev_count -= 1;
    if (t != NULL) { *t = ev.type; }
    if (a != NULL) { *a = ev.a; }
    if (b != NULL) { *b = ev.b; }
    if (c != NULL) { *c = ev.c; }
    return 1;
}

// ===========================================================================
// Native Wayland Backend (wl_shm + xdg-shell + xkbcommon)
// ===========================================================================

static void bc_wl_buf_release(void *data, struct wl_buffer *wl_buffer) {
    (void)wl_buffer;
    BcWlBuffer *b = (BcWlBuffer *)data;
    b->busy = 0;
}

static const struct wl_buffer_listener bc_wl_buf_listener = {
    .release = bc_wl_buf_release,
};

static void bc_wl_buf_destroy(BcWlBuffer *b) {
    if (b->buffer != NULL) {
        wl_buffer_destroy(b->buffer);
        b->buffer = NULL;
    }
    if (b->data != NULL && b->size > 0u) {
        munmap(b->data, b->size);
        b->data = NULL;
    }
    b->size = 0u;
    b->width = 0;
    b->height = 0;
    b->busy = 0;
}

static int bc_wl_buf_ensure(BcWindow *ctx, BcWlBuffer *b, int32_t w, int32_t h) {
    if (b->buffer != NULL && b->width == w && b->height == h) {
        return 0;
    }
    bc_wl_buf_destroy(b);

    size_t stride = (size_t)w * 4u;
    size_t size = stride * (size_t)h;
    int fd = memfd_create("bloodcraft-shm", MFD_CLOEXEC);
    if (fd < 0) {
        return -1;
    }
    if (ftruncate(fd, (off_t)size) < 0) {
        close(fd);
        return -1;
    }
    uint8_t *data = (uint8_t *)mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (data == MAP_FAILED) {
        close(fd);
        return -1;
    }
    struct wl_shm_pool *pool = wl_shm_create_pool(ctx->wl_shm, fd, (int32_t)size);
    close(fd);
    if (pool == NULL) {
        munmap(data, size);
        return -1;
    }
    struct wl_buffer *buf = wl_shm_pool_create_buffer(
        pool, 0, w, h, (int32_t)stride, WL_SHM_FORMAT_XRGB8888
    );
    wl_shm_pool_destroy(pool);
    if (buf == NULL) {
        munmap(data, size);
        return -1;
    }
    b->buffer = buf;
    b->data = data;
    b->size = size;
    b->width = w;
    b->height = h;
    b->busy = 0;
    wl_buffer_add_listener(buf, &bc_wl_buf_listener, b);
    return 0;
}

static void bc_xdg_wm_ping(void *data, struct xdg_wm_base *base, uint32_t serial) {
    (void)data;
    xdg_wm_base_pong(base, serial);
}

static const struct xdg_wm_base_listener bc_xdg_wm_listener = {
    .ping = bc_xdg_wm_ping,
};

static void bc_xdg_surf_configure(void *data, struct xdg_surface *surf, uint32_t serial) {
    BcWindow *ctx = (BcWindow *)data;
    xdg_surface_ack_configure(surf, serial);
    ctx->wl_configured = 1;
    if (ctx->wl_pending_w >= 64 && ctx->wl_pending_h >= 64) {
        if (ctx->wl_pending_w != ctx->width || ctx->wl_pending_h != ctx->height) {
            ctx->width = ctx->wl_pending_w;
            ctx->height = ctx->wl_pending_h;
            bc_ev_push(ctx, BC_EV_RESIZE, ctx->width, ctx->height, 0);
        }
    }
}

static const struct xdg_surface_listener bc_xdg_surf_listener = {
    .configure = bc_xdg_surf_configure,
};

static void bc_xdg_top_configure(
    void *data,
    struct xdg_toplevel *top,
    int32_t width,
    int32_t height,
    struct wl_array *states
) {
    (void)top;
    (void)states;
    BcWindow *ctx = (BcWindow *)data;
    if (width >= 64 && height >= 64) {
        ctx->wl_pending_w = width;
        ctx->wl_pending_h = height;
    }
}

static void bc_xdg_top_close(void *data, struct xdg_toplevel *top) {
    (void)top;
    BcWindow *ctx = (BcWindow *)data;
    bc_ev_push(ctx, BC_EV_CLOSE, 0, 0, 0);
}

static void bc_xdg_top_configure_bounds(
    void *data,
    struct xdg_toplevel *top,
    int32_t width,
    int32_t height
) {
    (void)data;
    (void)top;
    (void)width;
    (void)height;
}

static void bc_xdg_top_wm_caps(
    void *data,
    struct xdg_toplevel *top,
    struct wl_array *caps
) {
    (void)data;
    (void)top;
    (void)caps;
}

static const struct xdg_toplevel_listener bc_xdg_top_listener = {
    .configure = bc_xdg_top_configure,
    .close = bc_xdg_top_close,
    .configure_bounds = bc_xdg_top_configure_bounds,
    .wm_capabilities = bc_xdg_top_wm_caps,
};

static void bc_wl_apply_cursor(BcWindow *ctx, int32_t kind) {
    if (ctx->wl_ptr == NULL || ctx->wl_cur_theme == NULL || ctx->wl_cur_surf == NULL || ctx->ptr_enter_serial == 0u) {
        return;
    }
    const char *names[4][3] = {
        { "left_ptr", "default", "arrow" },
        { "hand2", "pointer", "hand1" },
        { "grabbing", "fleur", "closedhand" },
        { "xterm", "text", "ibeam" },
    };
    int k = (kind >= 0 && kind < 4) ? kind : 0;
    struct wl_cursor *cur = NULL;
    for (int i = 0; i < 3 && cur == NULL; ++i) {
        cur = wl_cursor_theme_get_cursor(ctx->wl_cur_theme, names[k][i]);
    }
    if (cur == NULL || cur->image_count == 0u) {
        return;
    }
    struct wl_cursor_image *img = cur->images[0];
    struct wl_buffer *buf = wl_cursor_image_get_buffer(img);
    if (buf == NULL) {
        return;
    }
    wl_pointer_set_cursor(
        ctx->wl_ptr, ctx->ptr_enter_serial, ctx->wl_cur_surf,
        (int32_t)img->hotspot_x, (int32_t)img->hotspot_y
    );
    wl_surface_attach(ctx->wl_cur_surf, buf, 0, 0);
    wl_surface_damage_buffer(ctx->wl_cur_surf, 0, 0, (int32_t)img->width, (int32_t)img->height);
    wl_surface_commit(ctx->wl_cur_surf);
}

// Pointer callbacks
static void bc_ptr_enter(
    void *data,
    struct wl_pointer *ptr,
    uint32_t serial,
    struct wl_surface *surf,
    wl_fixed_t sx,
    wl_fixed_t sy
) {
    (void)ptr;
    (void)surf;
    BcWindow *ctx = (BcWindow *)data;
    ctx->ptr_enter_serial = serial;
    ctx->ptr_x = wl_fixed_to_int(sx);
    ctx->ptr_y = wl_fixed_to_int(sy);
    bc_wl_apply_cursor(ctx, ctx->cur_cursor_kind);
}

static void bc_ptr_leave(void *data, struct wl_pointer *ptr, uint32_t serial, struct wl_surface *surf) {
    (void)data;
    (void)ptr;
    (void)serial;
    (void)surf;
}

static void bc_ptr_motion(void *data, struct wl_pointer *ptr, uint32_t time_ms, wl_fixed_t sx, wl_fixed_t sy) {
    (void)ptr;
    (void)time_ms;
    BcWindow *ctx = (BcWindow *)data;
    ctx->ptr_x = wl_fixed_to_int(sx);
    ctx->ptr_y = wl_fixed_to_int(sy);
    bc_ev_push(ctx, BC_EV_MOUSE_MOVE, ctx->ptr_x, ctx->ptr_y, ctx->kbd_mods);
}

static void bc_ptr_button(
    void *data,
    struct wl_pointer *ptr,
    uint32_t serial,
    uint32_t time_ms,
    uint32_t button,
    uint32_t state
) {
    (void)ptr;
    (void)serial;
    (void)time_ms;
    BcWindow *ctx = (BcWindow *)data;
    int32_t btn = 0;
    if (button == BTN_LEFT) {
        btn = 1;
    } else if (button == BTN_MIDDLE) {
        btn = 2;
    } else if (button == BTN_RIGHT) {
        btn = 3;
    }
    if (btn != 0) {
        int32_t et = (state == WL_POINTER_BUTTON_STATE_PRESSED) ? BC_EV_MOUSE_DOWN : BC_EV_MOUSE_UP;
        bc_ev_push(ctx, et, ctx->ptr_x, ctx->ptr_y, btn);
    }
}

static void bc_ptr_axis(void *data, struct wl_pointer *ptr, uint32_t time_ms, uint32_t axis, wl_fixed_t value) {
    (void)ptr;
    (void)time_ms;
    BcWindow *ctx = (BcWindow *)data;
    if (axis == WL_POINTER_AXIS_VERTICAL_SCROLL) {
        double v = wl_fixed_to_double(value);
        if (v != 0.0) {
            int32_t delta = (v < 0.0) ? 120 : -120;
            bc_ev_push(ctx, BC_EV_WHEEL, ctx->ptr_x, ctx->ptr_y, delta);
        }
    }
}

static void bc_ptr_frame(void *data, struct wl_pointer *ptr) { (void)data; (void)ptr; }
static void bc_ptr_axis_source(void *data, struct wl_pointer *ptr, uint32_t src) { (void)data; (void)ptr; (void)src; }
static void bc_ptr_axis_stop(void *data, struct wl_pointer *ptr, uint32_t t, uint32_t ax) { (void)data; (void)ptr; (void)t; (void)ax; }
static void bc_ptr_axis_discrete(void *data, struct wl_pointer *ptr, uint32_t ax, int32_t d) { (void)data; (void)ptr; (void)ax; (void)d; }

static const struct wl_pointer_listener bc_ptr_listener = {
    .enter = bc_ptr_enter,
    .leave = bc_ptr_leave,
    .motion = bc_ptr_motion,
    .button = bc_ptr_button,
    .axis = bc_ptr_axis,
    .frame = bc_ptr_frame,
    .axis_source = bc_ptr_axis_source,
    .axis_stop = bc_ptr_axis_stop,
    .axis_discrete = bc_ptr_axis_discrete,
};

// Keyboard callbacks
static void bc_kbd_keymap(void *data, struct wl_keyboard *kbd, uint32_t format, int32_t fd, uint32_t size) {
    (void)kbd;
    BcWindow *ctx = (BcWindow *)data;
    if (format != WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1 || size == 0u) {
        close(fd);
        return;
    }
    char *map_str = (char *)mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, 0);
    close(fd);
    if (map_str == MAP_FAILED) {
        return;
    }
    if (ctx->xkb_state != NULL) {
        xkb_state_unref(ctx->xkb_state);
        ctx->xkb_state = NULL;
    }
    if (ctx->xkb_keymap != NULL) {
        xkb_keymap_unref(ctx->xkb_keymap);
        ctx->xkb_keymap = NULL;
    }
    ctx->xkb_keymap = xkb_keymap_new_from_string(
        ctx->xkb_ctx, map_str, XKB_KEYMAP_FORMAT_TEXT_V1, XKB_KEYMAP_COMPILE_NO_FLAGS
    );
    munmap(map_str, size);
    if (ctx->xkb_keymap != NULL) {
        ctx->xkb_state = xkb_state_new(ctx->xkb_keymap);
    }
}

static void bc_kbd_enter(
    void *data,
    struct wl_keyboard *kbd,
    uint32_t serial,
    struct wl_surface *surf,
    struct wl_array *keys
) {
    (void)data; (void)kbd; (void)serial; (void)surf; (void)keys;
}

static void bc_kbd_leave(void *data, struct wl_keyboard *kbd, uint32_t serial, struct wl_surface *surf) {
    (void)data; (void)kbd; (void)serial; (void)surf;
}

static void bc_kbd_key(
    void *data,
    struct wl_keyboard *kbd,
    uint32_t serial,
    uint32_t time_ms,
    uint32_t key,
    uint32_t state
) {
    (void)kbd; (void)serial; (void)time_ms;
    BcWindow *ctx = (BcWindow *)data;
    if (state != WL_KEYBOARD_KEY_STATE_PRESSED || ctx->xkb_state == NULL) {
        return;
    }
    xkb_keycode_t kc = key + 8u;
    xkb_keysym_t sym = xkb_state_key_get_one_sym(ctx->xkb_state, kc);
    char buf[8];
    int n = xkb_state_key_get_utf8(ctx->xkb_state, kc, buf, sizeof(buf));
    int32_t ascii = (n > 0) ? (int32_t)(unsigned char)buf[0] : 0;
    bc_ev_push(ctx, BC_EV_KEY_DOWN, (int32_t)sym, ctx->kbd_mods, ascii);
}

static void bc_kbd_modifiers(
    void *data,
    struct wl_keyboard *kbd,
    uint32_t serial,
    uint32_t depressed,
    uint32_t latched,
    uint32_t locked,
    uint32_t group
) {
    (void)kbd; (void)serial;
    BcWindow *ctx = (BcWindow *)data;
    if (ctx->xkb_state == NULL) {
        return;
    }
    xkb_state_update_mask(ctx->xkb_state, depressed, latched, locked, 0, 0, group);
    int32_t mods = 0;
    if (xkb_state_mod_name_is_active(ctx->xkb_state, XKB_MOD_NAME_SHIFT, XKB_STATE_MODS_EFFECTIVE) > 0) {
        mods |= BC_MOD_SHIFT;
    }
    if (xkb_state_mod_name_is_active(ctx->xkb_state, XKB_MOD_NAME_CTRL, XKB_STATE_MODS_EFFECTIVE) > 0) {
        mods |= BC_MOD_CTRL;
    }
    if (xkb_state_mod_name_is_active(ctx->xkb_state, XKB_MOD_NAME_ALT, XKB_STATE_MODS_EFFECTIVE) > 0) {
        mods |= BC_MOD_ALT;
    }
    ctx->kbd_mods = mods;
}

static void bc_kbd_repeat_info(void *data, struct wl_keyboard *kbd, int32_t rate, int32_t delay) {
    (void)data; (void)kbd; (void)rate; (void)delay;
}

static const struct wl_keyboard_listener bc_kbd_listener = {
    .keymap = bc_kbd_keymap,
    .enter = bc_kbd_enter,
    .leave = bc_kbd_leave,
    .key = bc_kbd_key,
    .modifiers = bc_kbd_modifiers,
    .repeat_info = bc_kbd_repeat_info,
};

static void bc_seat_capabilities(void *data, struct wl_seat *seat, uint32_t caps) {
    BcWindow *ctx = (BcWindow *)data;
    if ((caps & WL_SEAT_CAPABILITY_POINTER) != 0u && ctx->wl_ptr == NULL) {
        ctx->wl_ptr = wl_seat_get_pointer(seat);
        wl_pointer_add_listener(ctx->wl_ptr, &bc_ptr_listener, ctx);
    }
    if ((caps & WL_SEAT_CAPABILITY_KEYBOARD) != 0u && ctx->wl_kbd == NULL) {
        ctx->wl_kbd = wl_seat_get_keyboard(seat);
        wl_keyboard_add_listener(ctx->wl_kbd, &bc_kbd_listener, ctx);
    }
}

static void bc_seat_name(void *data, struct wl_seat *seat, const char *name) {
    (void)data; (void)seat; (void)name;
}

static const struct wl_seat_listener bc_seat_listener = {
    .capabilities = bc_seat_capabilities,
    .name = bc_seat_name,
};

static void bc_reg_global(
    void *data,
    struct wl_registry *reg,
    uint32_t name,
    const char *iface,
    uint32_t version
) {
    BcWindow *ctx = (BcWindow *)data;
    if (strcmp(iface, wl_compositor_interface.name) == 0) {
        uint32_t v = version < 4u ? version : 4u;
        ctx->wl_comp = (struct wl_compositor *)wl_registry_bind(reg, name, &wl_compositor_interface, v);
    } else if (strcmp(iface, wl_shm_interface.name) == 0) {
        ctx->wl_shm = (struct wl_shm *)wl_registry_bind(reg, name, &wl_shm_interface, 1u);
    } else if (strcmp(iface, xdg_wm_base_interface.name) == 0) {
        uint32_t v = version < 2u ? version : 2u;
        ctx->xdg_base = (struct xdg_wm_base *)wl_registry_bind(reg, name, &xdg_wm_base_interface, v);
        xdg_wm_base_add_listener(ctx->xdg_base, &bc_xdg_wm_listener, ctx);
    } else if (strcmp(iface, wl_seat_interface.name) == 0 && ctx->wl_seat == NULL) {
        uint32_t v = version < 5u ? version : 5u;
        ctx->wl_seat = (struct wl_seat *)wl_registry_bind(reg, name, &wl_seat_interface, v);
        wl_seat_add_listener(ctx->wl_seat, &bc_seat_listener, ctx);
    }
}

static void bc_reg_global_remove(void *data, struct wl_registry *reg, uint32_t name) {
    (void)data; (void)reg; (void)name;
}

static const struct wl_registry_listener bc_reg_listener = {
    .global = bc_reg_global,
    .global_remove = bc_reg_global_remove,
};

static void bc_wl_destroy(BcWindow *ctx) {
    bc_wl_buf_destroy(&ctx->wl_bufs[0]);
    bc_wl_buf_destroy(&ctx->wl_bufs[1]);
    if (ctx->wl_cur_surf != NULL) { wl_surface_destroy(ctx->wl_cur_surf); }
    if (ctx->wl_cur_theme != NULL) { wl_cursor_theme_destroy(ctx->wl_cur_theme); }
    if (ctx->xkb_state != NULL) { xkb_state_unref(ctx->xkb_state); }
    if (ctx->xkb_keymap != NULL) { xkb_keymap_unref(ctx->xkb_keymap); }
    if (ctx->xkb_ctx != NULL) { xkb_context_unref(ctx->xkb_ctx); }
    if (ctx->wl_kbd != NULL) { wl_keyboard_destroy(ctx->wl_kbd); }
    if (ctx->wl_ptr != NULL) { wl_pointer_destroy(ctx->wl_ptr); }
    if (ctx->wl_seat != NULL) { wl_seat_destroy(ctx->wl_seat); }
    if (ctx->xdg_top != NULL) { xdg_toplevel_destroy(ctx->xdg_top); }
    if (ctx->xdg_surf != NULL) { xdg_surface_destroy(ctx->xdg_surf); }
    if (ctx->wl_surf != NULL) { wl_surface_destroy(ctx->wl_surf); }
    if (ctx->xdg_base != NULL) { xdg_wm_base_destroy(ctx->xdg_base); }
    if (ctx->wl_shm != NULL) { wl_shm_destroy(ctx->wl_shm); }
    if (ctx->wl_comp != NULL) { wl_compositor_destroy(ctx->wl_comp); }
    if (ctx->wl_reg != NULL) { wl_registry_destroy(ctx->wl_reg); }
    if (ctx->wl_dpy != NULL) { wl_display_disconnect(ctx->wl_dpy); }
}

static BcWindow *bc_wl_open(int32_t w, int32_t h, const char *title) {
    struct wl_display *dpy = wl_display_connect(NULL);
    if (dpy == NULL) {
        return NULL;
    }

    BcWindow *ctx = (BcWindow *)calloc(1u, sizeof(BcWindow));
    if (ctx == NULL) {
        wl_display_disconnect(dpy);
        return NULL;
    }
    ctx->backend = BC_BACKEND_WAYLAND;
    ctx->width = w;
    ctx->height = h;
    ctx->wl_dpy = dpy;
    ctx->xkb_ctx = xkb_context_new(XKB_CONTEXT_NO_FLAGS);

    ctx->wl_reg = wl_display_get_registry(dpy);
    wl_registry_add_listener(ctx->wl_reg, &bc_reg_listener, ctx);
    wl_display_roundtrip(dpy);

    if (ctx->wl_comp == NULL || ctx->wl_shm == NULL || ctx->xdg_base == NULL) {
        bc_wl_destroy(ctx);
        free(ctx);
        return NULL;
    }

    // Second roundtrip completes seat capability binding
    wl_display_roundtrip(dpy);

    // Load native Wayland cursor theme cleanly (default size 24)
    ctx->wl_cur_theme = wl_cursor_theme_load(NULL, 24, ctx->wl_shm);
    if (ctx->wl_cur_theme != NULL) {
        ctx->wl_cur_surf = wl_compositor_create_surface(ctx->wl_comp);
    }
    ctx->cur_cursor_kind = 0;

    ctx->wl_surf = wl_compositor_create_surface(ctx->wl_comp);
    ctx->xdg_surf = xdg_wm_base_get_xdg_surface(ctx->xdg_base, ctx->wl_surf);
    xdg_surface_add_listener(ctx->xdg_surf, &bc_xdg_surf_listener, ctx);

    ctx->xdg_top = xdg_surface_get_toplevel(ctx->xdg_surf);
    xdg_toplevel_add_listener(ctx->xdg_top, &bc_xdg_top_listener, ctx);
    xdg_toplevel_set_title(ctx->xdg_top, (title != NULL && title[0] != '\0') ? title : "BloodCraft");
    xdg_toplevel_set_app_id(ctx->xdg_top, "BloodCraft");

    wl_surface_commit(ctx->wl_surf);
    for (int tries = 0; tries < 20 && !ctx->wl_configured; ++tries) {
        if (wl_display_roundtrip(dpy) < 0) {
            break;
        }
    }

    return ctx;
}

static int32_t bc_wl_present_rgba(
    BcWindow *ctx,
    const uint8_t *rgba,
    int32_t width,
    int32_t height
) {
    // Pick a free buffer slot (0 or 1); fallback to 0 if compositor hasn't released yet
    BcWlBuffer *slot = !ctx->wl_bufs[0].busy ? &ctx->wl_bufs[0]
                     : !ctx->wl_bufs[1].busy ? &ctx->wl_bufs[1]
                     : &ctx->wl_bufs[0];
    if (bc_wl_buf_ensure(ctx, slot, width, height) != 0) {
        return -1;
    }

    uint8_t *dst = slot->data;
    size_t n_px = (size_t)width * (size_t)height;
    for (size_t i = 0u; i < n_px; ++i) {
        size_t p = i * 4u;
        dst[p + 0u] = rgba[p + 2u];
        dst[p + 1u] = rgba[p + 1u];
        dst[p + 2u] = rgba[p + 0u];
        dst[p + 3u] = 0xFFu;
    }

    slot->busy = 1;
    wl_surface_attach(ctx->wl_surf, slot->buffer, 0, 0);
    wl_surface_damage_buffer(ctx->wl_surf, 0, 0, width, height);
    wl_surface_commit(ctx->wl_surf);
    wl_display_flush(ctx->wl_dpy);
    return 0;
}

static void bc_wl_pump(BcWindow *ctx) {
    if (ctx->wl_dpy == NULL) {
        return;
    }
    wl_display_dispatch_pending(ctx->wl_dpy);
    if (wl_display_prepare_read(ctx->wl_dpy) == 0) {
        wl_display_flush(ctx->wl_dpy);
        struct pollfd pfd;
        pfd.fd = wl_display_get_fd(ctx->wl_dpy);
        pfd.events = POLLIN;
        pfd.revents = 0;
        if (poll(&pfd, 1, 0) > 0 && (pfd.revents & POLLIN) != 0) {
            if (wl_display_read_events(ctx->wl_dpy) == 0) {
                wl_display_dispatch_pending(ctx->wl_dpy);
            } else {
                bc_ev_push(ctx, BC_EV_CLOSE, 0, 0, 0);
            }
        } else {
            wl_display_cancel_read(ctx->wl_dpy);
        }
    } else {
        wl_display_dispatch_pending(ctx->wl_dpy);
    }
}

// ===========================================================================
// X11 Fallback Backend
// ===========================================================================

static int32_t bc_x11_translate_mods(unsigned int state) {
    int32_t mods = 0;
    if ((state & ShiftMask) != 0u) { mods |= BC_MOD_SHIFT; }
    if ((state & ControlMask) != 0u) { mods |= BC_MOD_CTRL; }
    if ((state & Mod1Mask) != 0u) { mods |= BC_MOD_ALT; }
    return mods;
}

static int32_t bc_x11_blit_cached(BcWindow *ctx) {
    if (ctx == NULL || ctx->x_bgra_buf == NULL || ctx->x_frame_w <= 0 || ctx->x_frame_h <= 0) {
        return -1;
    }
    XImage *img = XCreateImage(
        ctx->x_dpy, ctx->x_visual, ctx->x_depth, ZPixmap, 0,
        (char *)ctx->x_bgra_buf, (unsigned int)ctx->x_frame_w, (unsigned int)ctx->x_frame_h,
        32, ctx->x_frame_w * 4
    );
    if (img == NULL) {
        return -1;
    }
    XPutImage(
        ctx->x_dpy, ctx->x_win, ctx->x_gc, img, 0, 0, 0, 0,
        (unsigned int)ctx->x_frame_w, (unsigned int)ctx->x_frame_h
    );
    img->data = NULL;
    XDestroyImage(img);
    XFlush(ctx->x_dpy);
    return 0;
}

static BcWindow *bc_x11_open(int32_t w, int32_t h, const char *title) {
    Display *dpy = XOpenDisplay(NULL);
    if (dpy == NULL) {
        return NULL;
    }
    int screen = DefaultScreen(dpy);
    Window root = RootWindow(dpy, screen);
    Visual *visual = DefaultVisual(dpy, screen);
    unsigned int depth = (unsigned int)DefaultDepth(dpy, screen);
    unsigned long black = BlackPixel(dpy, screen);
    Window win = XCreateSimpleWindow(
        dpy, root, 0, 0, (unsigned int)w, (unsigned int)h, 0u, black, black
    );
    if (win == 0) {
        XCloseDisplay(dpy);
        return NULL;
    }
    XSelectInput(
        dpy, win,
        ExposureMask | StructureNotifyMask | KeyPressMask
            | ButtonPressMask | ButtonReleaseMask | PointerMotionMask
    );
    Atom wm_delete = XInternAtom(dpy, "WM_DELETE_WINDOW", False);
    XSetWMProtocols(dpy, win, &wm_delete, 1);
    XStoreName(dpy, win, (title != NULL && title[0] != '\0') ? title : "BloodCraft");

    XClassHint class_hint;
    class_hint.res_name = "bloodcraft";
    class_hint.res_class = "BloodCraft";
    XSetClassHint(dpy, win, &class_hint);

    GC gc = XCreateGC(dpy, win, 0u, NULL);
    BcWindow *ctx = (BcWindow *)calloc(1u, sizeof(BcWindow));
    if (ctx == NULL) {
        XFreeGC(dpy, gc);
        XDestroyWindow(dpy, win);
        XCloseDisplay(dpy);
        return NULL;
    }
    ctx->backend = BC_BACKEND_X11;
    ctx->width = w;
    ctx->height = h;
    ctx->x_dpy = dpy;
    ctx->x_screen = screen;
    ctx->x_win = win;
    ctx->x_gc = gc;
    ctx->x_wm_delete = wm_delete;
    ctx->x_visual = visual;
    ctx->x_depth = depth;

    XMapWindow(dpy, win);
    XFlush(dpy);
    return ctx;
}

static int32_t bc_x11_present_rgba(
    BcWindow *ctx,
    const uint8_t *rgba,
    int32_t width,
    int32_t height
) {
    size_t need = (size_t)width * (size_t)height * 4u;
    if (need > ctx->x_bgra_cap) {
        uint8_t *next = (uint8_t *)realloc(ctx->x_bgra_buf, need);
        if (next == NULL) {
            return -1;
        }
        ctx->x_bgra_buf = next;
        ctx->x_bgra_cap = need;
    }
    uint8_t *dst = ctx->x_bgra_buf;
    size_t n_px = (size_t)width * (size_t)height;
    for (size_t i = 0u; i < n_px; ++i) {
        size_t p = i * 4u;
        dst[p + 0u] = rgba[p + 2u];
        dst[p + 1u] = rgba[p + 1u];
        dst[p + 2u] = rgba[p + 0u];
        dst[p + 3u] = 0xFFu;
    }
    ctx->x_frame_w = width;
    ctx->x_frame_h = height;
    return bc_x11_blit_cached(ctx);
}

static int32_t bc_x11_poll_event(
    BcWindow *ctx,
    int32_t *out_type,
    int32_t *out_a,
    int32_t *out_b,
    int32_t *out_c
) {
    while (XPending(ctx->x_dpy) > 0) {
        XEvent ev;
        XNextEvent(ctx->x_dpy, &ev);
        switch (ev.type) {
            case ClientMessage:
                if ((Atom)ev.xclient.data.l[0] == ctx->x_wm_delete) {
                    if (out_type != NULL) { *out_type = BC_EV_CLOSE; }
                    return 1;
                }
                break;
            case DestroyNotify:
                if (out_type != NULL) { *out_type = BC_EV_CLOSE; }
                return 1;
            case ConfigureNotify: {
                int32_t nw = (int32_t)ev.xconfigure.width;
                int32_t nh = (int32_t)ev.xconfigure.height;
                if (nw > 0 && nh > 0 && (nw != ctx->width || nh != ctx->height)) {
                    ctx->width = nw;
                    ctx->height = nh;
                    if (out_type != NULL) { *out_type = BC_EV_RESIZE; }
                    if (out_a != NULL) { *out_a = nw; }
                    if (out_b != NULL) { *out_b = nh; }
                    return 1;
                }
                break;
            }
            case Expose:
                if (ev.xexpose.count == 0 && ctx->x_bgra_buf != NULL) {
                    (void)bc_x11_blit_cached(ctx);
                }
                break;
            case ButtonPress: {
                unsigned int btn = ev.xbutton.button;
                int32_t x = (int32_t)ev.xbutton.x;
                int32_t y = (int32_t)ev.xbutton.y;
                if (btn == 4u || btn == 5u) {
                    if (out_type != NULL) { *out_type = BC_EV_WHEEL; }
                    if (out_a != NULL) { *out_a = x; }
                    if (out_b != NULL) { *out_b = y; }
                    if (out_c != NULL) { *out_c = (btn == 4u) ? 120 : -120; }
                    return 1;
                }
                if (btn >= 1u && btn <= 3u) {
                    if (out_type != NULL) { *out_type = BC_EV_MOUSE_DOWN; }
                    if (out_a != NULL) { *out_a = x; }
                    if (out_b != NULL) { *out_b = y; }
                    if (out_c != NULL) { *out_c = (int32_t)btn; }
                    return 1;
                }
                break;
            }
            case ButtonRelease: {
                unsigned int btn = ev.xbutton.button;
                if (btn >= 1u && btn <= 3u) {
                    if (out_type != NULL) { *out_type = BC_EV_MOUSE_UP; }
                    if (out_a != NULL) { *out_a = (int32_t)ev.xbutton.x; }
                    if (out_b != NULL) { *out_b = (int32_t)ev.xbutton.y; }
                    if (out_c != NULL) { *out_c = (int32_t)btn; }
                    return 1;
                }
                break;
            }
            case MotionNotify: {
                if (out_type != NULL) { *out_type = BC_EV_MOUSE_MOVE; }
                if (out_a != NULL) { *out_a = (int32_t)ev.xmotion.x; }
                if (out_b != NULL) { *out_b = (int32_t)ev.xmotion.y; }
                if (out_c != NULL) { *out_c = bc_x11_translate_mods(ev.xmotion.state); }
                return 1;
            }
            case KeyPress: {
                char buf[8];
                KeySym ks = NoSymbol;
                int n = XLookupString(&ev.xkey, buf, (int)sizeof(buf), &ks, NULL);
                int32_t mods = bc_x11_translate_mods(ev.xkey.state);
                int32_t ascii = (n > 0) ? (int32_t)(unsigned char)buf[0] : 0;
                if (out_type != NULL) { *out_type = BC_EV_KEY_DOWN; }
                if (out_a != NULL) { *out_a = (int32_t)ks; }
                if (out_b != NULL) { *out_b = mods; }
                if (out_c != NULL) { *out_c = ascii; }
                return 1;
            }
            default:
                break;
        }
    }
    return 0;
}

// ===========================================================================
// Public C ABI (`bc_win_*`)
// ===========================================================================

uint64_t bc_win_open(int32_t width, int32_t height, const char *title) {
    int32_t w = width > 0 ? width : 1280;
    int32_t h = height > 0 ? height : 720;

    // Prefer native Wayland whenever WAYLAND_DISPLAY is active (Hyprland, Sway, GNOME, KDE).
    BcWindow *ctx = bc_wl_open(w, h, title);
    if (ctx != NULL) {
        return (uint64_t)(uintptr_t)ctx;
    }

    // Fallback cleanly to X11.
    ctx = bc_x11_open(w, h, title);
    return (uint64_t)(uintptr_t)ctx;
}

void bc_win_close(uint64_t handle) {
    if (handle == 0u) {
        return;
    }
    BcWindow *ctx = (BcWindow *)(uintptr_t)handle;
    if (ctx->backend == BC_BACKEND_WAYLAND) {
        bc_wl_destroy(ctx);
    } else if (ctx->backend == BC_BACKEND_X11) {
        free(ctx->x_bgra_buf);
        ctx->x_bgra_buf = NULL;
        if (ctx->x_dpy != NULL) {
            if (ctx->x_gc != NULL) { XFreeGC(ctx->x_dpy, ctx->x_gc); }
            if (ctx->x_win != 0) { XDestroyWindow(ctx->x_dpy, ctx->x_win); }
            XCloseDisplay(ctx->x_dpy);
        }
    }
    free(ctx);
}

int32_t bc_win_present_rgba(
    uint64_t handle,
    const uint8_t *rgba,
    size_t len,
    int32_t width,
    int32_t height
) {
    if (handle == 0u || rgba == NULL || width <= 0 || height <= 0) {
        return -1;
    }
    size_t uw = (size_t)width;
    size_t uh = (size_t)height;
    if (uw > SIZE_MAX / 4u / uh) {
        return -1;
    }
    size_t need = uw * uh * 4u;
    if (len < need) {
        return -1;
    }
    BcWindow *ctx = (BcWindow *)(uintptr_t)handle;
    if (ctx->backend == BC_BACKEND_WAYLAND) {
        return bc_wl_present_rgba(ctx, rgba, width, height);
    }
    return bc_x11_present_rgba(ctx, rgba, width, height);
}

int32_t bc_win_poll_event(
    uint64_t handle,
    int32_t *out_type,
    int32_t *out_a,
    int32_t *out_b,
    int32_t *out_c
) {
    if (out_type != NULL) { *out_type = BC_EV_NONE; }
    if (out_a != NULL) { *out_a = 0; }
    if (out_b != NULL) { *out_b = 0; }
    if (out_c != NULL) { *out_c = 0; }
    if (handle == 0u) {
        return 0;
    }
    BcWindow *ctx = (BcWindow *)(uintptr_t)handle;
    if (ctx->backend == BC_BACKEND_WAYLAND) {
        if (ctx->ev_count == 0) {
            bc_wl_pump(ctx);
        }
        return bc_ev_pop(ctx, out_type, out_a, out_b, out_c);
    }
    return bc_x11_poll_event(ctx, out_type, out_a, out_b, out_c);
}

void bc_win_sleep_ms(int32_t ms) {
    if (ms <= 0) {
        return;
    }
    struct timespec ts;
    ts.tv_sec = ms / 1000;
    ts.tv_nsec = (long)(ms % 1000) * 1000000L;
    while (nanosleep(&ts, &ts) == -1 && errno == EINTR) {
        // Retry remaining sleep interval if interrupted by a signal.
    }
}

void bc_win_wait_event(uint64_t handle, int32_t timeout_ms) {
    if (timeout_ms <= 0) {
        return;
    }
    if (handle == 0u) {
        bc_win_sleep_ms(timeout_ms);
        return;
    }
    BcWindow *ctx = (BcWindow *)(uintptr_t)handle;
    if (ctx->backend == BC_BACKEND_WAYLAND && ctx->wl_dpy != NULL) {
        if (ctx->ev_count > 0) {
            return;
        }
        wl_display_dispatch_pending(ctx->wl_dpy);
        if (ctx->ev_count > 0) {
            return;
        }
        if (wl_display_prepare_read(ctx->wl_dpy) == 0) {
            wl_display_flush(ctx->wl_dpy);
            struct pollfd pfd;
            pfd.fd = wl_display_get_fd(ctx->wl_dpy);
            pfd.events = POLLIN;
            pfd.revents = 0;
            int pr = poll(&pfd, 1, timeout_ms);
            if (pr > 0 && (pfd.revents & POLLIN) != 0) {
                if (wl_display_read_events(ctx->wl_dpy) == 0) {
                    wl_display_dispatch_pending(ctx->wl_dpy);
                } else {
                    bc_ev_push(ctx, BC_EV_CLOSE, 0, 0, 0);
                }
            } else {
                wl_display_cancel_read(ctx->wl_dpy);
            }
        } else {
            wl_display_dispatch_pending(ctx->wl_dpy);
        }
        return;
    }
    if (ctx->backend == BC_BACKEND_X11 && ctx->x_dpy != NULL) {
        if (XPending(ctx->x_dpy) > 0) {
            return;
        }
        struct pollfd pfd;
        pfd.fd = ConnectionNumber(ctx->x_dpy);
        pfd.events = POLLIN;
        pfd.revents = 0;
        (void)poll(&pfd, 1, timeout_ms);
        return;
    }
    bc_win_sleep_ms(timeout_ms);
}

void bc_win_set_cursor(uint64_t handle, int32_t cursor_kind) {
    if (handle == 0u) {
        return;
    }
    BcWindow *ctx = (BcWindow *)(uintptr_t)handle;
    int32_t k = (cursor_kind >= 0 && cursor_kind < 4) ? cursor_kind : 0;
    if (k == ctx->cur_cursor_kind) {
        return;
    }
    ctx->cur_cursor_kind = k;
    if (ctx->backend == BC_BACKEND_WAYLAND) {
        bc_wl_apply_cursor(ctx, k);
        if (ctx->wl_dpy != NULL) {
            wl_display_flush(ctx->wl_dpy);
        }
    } else if (ctx->backend == BC_BACKEND_X11 && ctx->x_dpy != NULL && ctx->x_win != 0) {
        unsigned int shapes[4] = { XC_left_ptr, XC_hand2, XC_fleur, XC_xterm };
        if (ctx->x_cursors[k] == 0) {
            ctx->x_cursors[k] = XCreateFontCursor(ctx->x_dpy, shapes[k]);
        }
        XDefineCursor(ctx->x_dpy, ctx->x_win, ctx->x_cursors[k]);
        XFlush(ctx->x_dpy);
    }
}

// ===========================================================================
// Native OS File Picker Dialogs (`zenity` via fork/pipe/execvp, zero shell!)
// ===========================================================================

static int32_t bc_run_zenity_picker(
    int is_save,
    const char *title,
    const char *default_name,
    const char *filter_spec,
    uint8_t *out_buf,
    size_t out_cap
) {
    if (out_buf == NULL || out_cap == 0u) {
        return 0;
    }
    int fds[2];
    if (pipe(fds) != 0) {
        return 0;
    }

    pid_t pid = fork();
    if (pid < 0) {
        close(fds[0]);
        close(fds[1]);
        return 0;
    }
    if (pid == 0) {
        close(fds[0]);
        dup2(fds[1], STDOUT_FILENO);
        int devnull = open("/dev/null", O_WRONLY);
        if (devnull >= 0) {
            dup2(devnull, STDERR_FILENO);
            close(devnull);
        }
        close(fds[1]);

        char title_arg[256];
        snprintf(title_arg, sizeof(title_arg), "--title=%s", (title != NULL && title[0] != '\0') ? title : "BloodCraft");
        char filename_arg[512];
        filename_arg[0] = '\0';
        if (default_name != NULL && default_name[0] != '\0') {
            snprintf(filename_arg, sizeof(filename_arg), "--filename=%s", default_name);
        }

        // Split semicolon-separated zenity filter specs (`Label | *.ext ...;Label2 | *.ext2`).
        char filter_copy[1024];
        char filter_args[8][256];
        int n_filters = 0;
        if (filter_spec != NULL && filter_spec[0] != '\0') {
            strncpy(filter_copy, filter_spec, sizeof(filter_copy) - 1u);
            filter_copy[sizeof(filter_copy) - 1u] = '\0';
            char *p = filter_copy;
            while (p != NULL && *p != '\0' && n_filters < 8) {
                char *sep = strchr(p, ';');
                if (sep != NULL) { *sep = '\0'; }
                if (*p != '\0') {
                    snprintf(filter_args[n_filters], sizeof(filter_args[n_filters]), "--file-filter=%s", p);
                    n_filters++;
                }
                p = (sep != NULL) ? (sep + 1) : NULL;
            }
        }

        char *argv[20];
        int argc = 0;
        argv[argc++] = "zenity";
        argv[argc++] = "--file-selection";
        argv[argc++] = title_arg;
        if (is_save) {
            argv[argc++] = "--save";
            argv[argc++] = "--confirm-overwrite";
        }
        if (filename_arg[0] != '\0') {
            argv[argc++] = filename_arg;
        }
        for (int i = 0; i < n_filters; ++i) {
            argv[argc++] = filter_args[i];
        }
        argv[argc] = NULL;

        execvp("zenity", argv);
        _exit(127);
    }

    close(fds[1]);
    size_t total = 0u;
    while (total < out_cap) {
        ssize_t n = read(fds[0], out_buf + total, out_cap - total);
        if (n <= 0) {
            if (n < 0 && errno == EINTR) { continue; }
            break;
        }
        total += (size_t)n;
    }
    close(fds[0]);
    int status = 0;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        return 0;
    }
    while (total > 0u && (out_buf[total - 1u] == '\n' || out_buf[total - 1u] == '\r')) {
        total--;
    }
    return (int32_t)total;
}

int32_t bc_win_pick_file_open(
    const char *title,
    const char *filter_spec,
    uint8_t *out_buf,
    size_t out_len
) {
    return bc_run_zenity_picker(0, title, NULL, filter_spec, out_buf, out_len);
}

int32_t bc_win_pick_file_save(
    const char *title,
    const char *default_name,
    const char *filter_spec,
    uint8_t *out_buf,
    size_t out_len
) {
    return bc_run_zenity_picker(1, title, default_name, filter_spec, out_buf, out_len);
}
