// Native C11 X11 window host for BloodCraft Desktop CAD.
// Exports bc_win_* symbols and links only libX11.

#define _POSIX_C_SOURCE 200809L

#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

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

typedef struct BcX11Window {
    Display *dpy;
    int screen;
    Window win;
    GC gc;
    Atom wm_delete;
    Visual *visual;
    unsigned int depth;
    int32_t width;
    int32_t height;
    uint8_t *bgra_buf;
    size_t bgra_cap;
    int32_t frame_w;
    int32_t frame_h;
} BcX11Window;

static int32_t bc_translate_mods(unsigned int state) {
    int32_t mods = 0;
    if ((state & ShiftMask) != 0u) {
        mods |= BC_MOD_SHIFT;
    }
    if ((state & ControlMask) != 0u) {
        mods |= BC_MOD_CTRL;
    }
    if ((state & Mod1Mask) != 0u) {
        mods |= BC_MOD_ALT;
    }
    return mods;
}

static int32_t bc_blit_cached(BcX11Window *ctx) {
    if (ctx == NULL || ctx->bgra_buf == NULL || ctx->frame_w <= 0 || ctx->frame_h <= 0) {
        return -1;
    }
    XImage *img = XCreateImage(
        ctx->dpy,
        ctx->visual,
        ctx->depth,
        ZPixmap,
        0,
        (char *)ctx->bgra_buf,
        (unsigned int)ctx->frame_w,
        (unsigned int)ctx->frame_h,
        32,
        ctx->frame_w * 4
    );
    if (img == NULL) {
        return -1;
    }
    XPutImage(
        ctx->dpy,
        ctx->win,
        ctx->gc,
        img,
        0,
        0,
        0,
        0,
        (unsigned int)ctx->frame_w,
        (unsigned int)ctx->frame_h
    );
    // Detach reusable backing buffer before destroying the XImage wrapper.
    img->data = NULL;
    XDestroyImage(img);
    XFlush(ctx->dpy);
    return 0;
}

uint64_t bc_win_open(int32_t width, int32_t height, const char *title) {
    Display *dpy = XOpenDisplay(NULL);
    if (dpy == NULL) {
        return 0u;
    }

    int32_t w = width > 0 ? width : 1280;
    int32_t h = height > 0 ? height : 720;
    int screen = DefaultScreen(dpy);
    Window root = RootWindow(dpy, screen);
    Visual *visual = DefaultVisual(dpy, screen);
    unsigned int depth = (unsigned int)DefaultDepth(dpy, screen);

    unsigned long black = BlackPixel(dpy, screen);
    Window win = XCreateSimpleWindow(
        dpy,
        root,
        0,
        0,
        (unsigned int)w,
        (unsigned int)h,
        0u,
        black,
        black
    );
    if (win == 0) {
        XCloseDisplay(dpy);
        return 0u;
    }

    XSelectInput(
        dpy,
        win,
        ExposureMask
            | StructureNotifyMask
            | KeyPressMask
            | ButtonPressMask
            | ButtonReleaseMask
            | PointerMotionMask
    );

    Atom wm_delete = XInternAtom(dpy, "WM_DELETE_WINDOW", False);
    XSetWMProtocols(dpy, win, &wm_delete, 1);

    if (title != NULL && title[0] != '\0') {
        XStoreName(dpy, win, title);
    } else {
        XStoreName(dpy, win, "BloodCraft");
    }

    XClassHint class_hint;
    class_hint.res_name = "bloodcraft";
    class_hint.res_class = "BloodCraft";
    XSetClassHint(dpy, win, &class_hint);

    GC gc = XCreateGC(dpy, win, 0u, NULL);
    BcX11Window *ctx = (BcX11Window *)calloc(1u, sizeof(BcX11Window));
    if (ctx == NULL) {
        XFreeGC(dpy, gc);
        XDestroyWindow(dpy, win);
        XCloseDisplay(dpy);
        return 0u;
    }

    ctx->dpy = dpy;
    ctx->screen = screen;
    ctx->win = win;
    ctx->gc = gc;
    ctx->wm_delete = wm_delete;
    ctx->visual = visual;
    ctx->depth = depth;
    ctx->width = w;
    ctx->height = h;
    ctx->bgra_buf = NULL;
    ctx->bgra_cap = 0u;
    ctx->frame_w = 0;
    ctx->frame_h = 0;

    XMapWindow(dpy, win);
    XFlush(dpy);

    return (uint64_t)(uintptr_t)ctx;
}

void bc_win_close(uint64_t handle) {
    if (handle == 0u) {
        return;
    }
    BcX11Window *ctx = (BcX11Window *)(uintptr_t)handle;
    free(ctx->bgra_buf);
    ctx->bgra_buf = NULL;
    if (ctx->dpy != NULL) {
        if (ctx->gc != NULL) {
            XFreeGC(ctx->dpy, ctx->gc);
        }
        if (ctx->win != 0) {
            XDestroyWindow(ctx->dpy, ctx->win);
        }
        XCloseDisplay(ctx->dpy);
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

    BcX11Window *ctx = (BcX11Window *)(uintptr_t)handle;
    if (need > ctx->bgra_cap) {
        uint8_t *next = (uint8_t *)realloc(ctx->bgra_buf, need);
        if (next == NULL) {
            return -1;
        }
        ctx->bgra_buf = next;
        ctx->bgra_cap = need;
    }

    uint8_t *dst = ctx->bgra_buf;
    size_t n_px = uw * uh;
    for (size_t i = 0u; i < n_px; ++i) {
        size_t p = i * 4u;
        dst[p + 0u] = rgba[p + 2u];
        dst[p + 1u] = rgba[p + 1u];
        dst[p + 2u] = rgba[p + 0u];
        dst[p + 3u] = 0xFFu;
    }

    ctx->frame_w = width;
    ctx->frame_h = height;
    return bc_blit_cached(ctx);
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

    BcX11Window *ctx = (BcX11Window *)(uintptr_t)handle;
    while (XPending(ctx->dpy) > 0) {
        XEvent ev;
        XNextEvent(ctx->dpy, &ev);

        switch (ev.type) {
            case ClientMessage:
                if ((Atom)ev.xclient.data.l[0] == ctx->wm_delete) {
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
                if (ev.xexpose.count == 0 && ctx->bgra_buf != NULL) {
                    (void)bc_blit_cached(ctx);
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
                int32_t x = (int32_t)ev.xmotion.x;
                int32_t y = (int32_t)ev.xmotion.y;
                int32_t mods = bc_translate_mods(ev.xmotion.state);
                if (out_type != NULL) { *out_type = BC_EV_MOUSE_MOVE; }
                if (out_a != NULL) { *out_a = x; }
                if (out_b != NULL) { *out_b = y; }
                if (out_c != NULL) { *out_c = mods; }
                return 1;
            }

            case KeyPress: {
                char buf[8];
                KeySym ks = NoSymbol;
                int n = XLookupString(&ev.xkey, buf, (int)sizeof(buf), &ks, NULL);
                int32_t mods = bc_translate_mods(ev.xkey.state);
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

void bc_win_sleep_ms(int32_t ms) {
    if (ms <= 0) {
        return;
    }
    struct timespec ts;
    ts.tv_sec = (time_t)(ms / 1000);
    ts.tv_nsec = (long)(ms % 1000) * 1000000L;
    (void)nanosleep(&ts, NULL);
}
