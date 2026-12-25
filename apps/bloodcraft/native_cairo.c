// Studio-grade anti-aliased 2D vector graphics, FreeType Inter/JetBrainsMono typography,
// soft elevation shadows, and dual-tone CAD iconography for BloodCraft Desktop IDE.
// Uses system libcairo (#include <cairo/cairo.h>, zero extra include_dirs).

#define _GNU_SOURCE

#include <cairo/cairo.h>
#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

typedef struct BcGfxCtx {
    cairo_surface_t *surf;
    cairo_t *cr;
    uint8_t *argb_buf;
    uint8_t *rgba_dst;
    int32_t width;
    int32_t height;
    int stride;
} BcGfxCtx;

// Persistent reusable ARGB32 scratch buffer to avoid per-frame multi-MB malloc/free churn.
static uint8_t *g_bc_argb_scratch = NULL;
static size_t g_bc_argb_cap = 0u;
static int g_bc_scratch_in_use = 0;

static uint8_t *bc_acquire_argb_buf(size_t bytes, int *out_owned) {
    if (!g_bc_scratch_in_use) {
        if (bytes > g_bc_argb_cap) {
            uint8_t *nb = (uint8_t *)realloc(g_bc_argb_scratch, bytes);
            if (nb == NULL) {
                return NULL;
            }
            g_bc_argb_scratch = nb;
            g_bc_argb_cap = bytes;
        }
        g_bc_scratch_in_use = 1;
        *out_owned = 0;
        return g_bc_argb_scratch;
    }
    *out_owned = 1;
    return (uint8_t *)malloc(bytes);
}

static void bc_set_rgba(cairo_t *cr, uint32_t rgba) {
    double r = (double)((rgba >> 24) & 0xFFu) / 255.0;
    double g = (double)((rgba >> 16) & 0xFFu) / 255.0;
    double b = (double)((rgba >> 8) & 0xFFu) / 255.0;
    double a = (double)(rgba & 0xFFu) / 255.0;
    cairo_set_source_rgba(cr, r, g, b, a);
}

static void bc_rrect_path(cairo_t *cr, double x, double y, double w, double h, double r) {
    if (w <= 0.0 || h <= 0.0) {
        return;
    }
    double max_r = 0.5 * (w < h ? w : h);
    if (r > max_r) { r = max_r; }
    if (r <= 0.25) {
        cairo_rectangle(cr, x, y, w, h);
        return;
    }
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - r, y + r, r, -0.5 * M_PI, 0.0);
    cairo_arc(cr, x + w - r, y + h - r, r, 0.0, 0.5 * M_PI);
    cairo_arc(cr, x + r, y + h - r, r, 0.5 * M_PI, M_PI);
    cairo_arc(cr, x + r, y + r, r, M_PI, 1.5 * M_PI);
    cairo_close_path(cr);
}

// Begins a Cairo vector painting pass over an existing RGBA8 framebuffer (typically the 3D viewport).
uint64_t bc_gfx_begin(uint8_t *rgba, size_t len, int32_t width, int32_t height) {
    if (rgba == NULL || width <= 0 || height <= 0) {
        return 0u;
    }
    size_t n_px = (size_t)width * (size_t)height;
    if (len < n_px * 4u) {
        return 0u;
    }

    int stride = cairo_format_stride_for_width(CAIRO_FORMAT_ARGB32, width);
    size_t buf_bytes = (size_t)stride * (size_t)height;
    int owned_buf = 0;
    uint8_t *argb = bc_acquire_argb_buf(buf_bytes, &owned_buf);
    if (argb == NULL) {
        return 0u;
    }

    // Fast SIMD-friendly RGBA8 -> premultiplied BGRA (little-endian ARGB32) swizzle.
    for (int32_t y = 0; y < height; ++y) {
        const uint32_t *src = (const uint32_t *)(rgba + (size_t)y * (size_t)width * 4u);
        uint32_t *dst = (uint32_t *)(argb + (size_t)y * (size_t)stride);
        for (int32_t x = 0; x < width; ++x) {
            uint32_t px = src[x];
            dst[x] = ((px & 0x00FF0000u) >> 16)
                | (px & 0x0000FF00u)
                | ((px & 0x000000FFu) << 16)
                | 0xFF000000u;
        }
    }

    cairo_surface_t *surf = cairo_image_surface_create_for_data(
        argb, CAIRO_FORMAT_ARGB32, width, height, stride
    );
    if (cairo_surface_status(surf) != CAIRO_STATUS_SUCCESS) {
        cairo_surface_destroy(surf);
        if (owned_buf) { free(argb); } else { g_bc_scratch_in_use = 0; }
        return 0u;
    }

    cairo_t *cr = cairo_create(surf);
    cairo_set_antialias(cr, CAIRO_ANTIALIAS_BEST);
    cairo_font_options_t *fo = cairo_font_options_create();
    cairo_font_options_set_antialias(fo, CAIRO_ANTIALIAS_GRAY);
    cairo_font_options_set_hint_style(fo, CAIRO_HINT_STYLE_NONE);
    cairo_font_options_set_hint_metrics(fo, CAIRO_HINT_METRICS_OFF);
    cairo_set_font_options(cr, fo);
    cairo_font_options_destroy(fo);

    BcGfxCtx *ctx = (BcGfxCtx *)calloc(1u, sizeof(BcGfxCtx));
    if (ctx == NULL) {
        cairo_destroy(cr);
        cairo_surface_destroy(surf);
        if (owned_buf) { free(argb); } else { g_bc_scratch_in_use = 0; }
        return 0u;
    }
    ctx->surf = surf;
    ctx->cr = cr;
    ctx->argb_buf = argb;
    ctx->rgba_dst = rgba;
    ctx->width = width;
    ctx->height = height;
    ctx->stride = owned_buf ? -stride : stride;
    return (uint64_t)(uintptr_t)ctx;
}

// Finishes Cairo vector painting and writes composited RGBA8 back to Blood's framebuffer.
void bc_gfx_end(uint64_t handle) {
    if (handle == 0u) {
        return;
    }
    BcGfxCtx *ctx = (BcGfxCtx *)(uintptr_t)handle;
    int owned_buf = ctx->stride < 0;
    int stride = owned_buf ? -ctx->stride : ctx->stride;
    cairo_surface_flush(ctx->surf);

    for (int32_t y = 0; y < ctx->height; ++y) {
        const uint32_t *src = (const uint32_t *)(ctx->argb_buf + (size_t)y * (size_t)stride);
        uint32_t *dst = (uint32_t *)(ctx->rgba_dst + (size_t)y * (size_t)ctx->width * 4u);
        for (int32_t x = 0; x < ctx->width; ++x) {
            uint32_t px = src[x];
            dst[x] = ((px & 0x00FF0000u) >> 16)
                | (px & 0x0000FF00u)
                | ((px & 0x000000FFu) << 16)
                | 0xFF000000u;
        }
    }

    cairo_destroy(ctx->cr);
    cairo_surface_destroy(ctx->surf);
    if (owned_buf) {
        free(ctx->argb_buf);
    } else {
        g_bc_scratch_in_use = 0;
    }
    free(ctx);
}

void bc_gfx_fill_rrect(uint64_t handle, double x, double y, double w, double h, double r, uint32_t rgba) {
    if (handle == 0u) { return; }
    BcGfxCtx *ctx = (BcGfxCtx *)(uintptr_t)handle;
    cairo_new_path(ctx->cr);
    bc_rrect_path(ctx->cr, x, y, w, h, r);
    bc_set_rgba(ctx->cr, rgba);
    cairo_fill(ctx->cr);
}

void bc_gfx_stroke_rrect(
    uint64_t handle,
    double x,
    double y,
    double w,
    double h,
    double r,
    double lw,
    uint32_t rgba
) {
    if (handle == 0u) { return; }
    BcGfxCtx *ctx = (BcGfxCtx *)(uintptr_t)handle;
    cairo_new_path(ctx->cr);
    bc_rrect_path(ctx->cr, x + 0.5, y + 0.5, w - 1.0, h - 1.0, r);
    bc_set_rgba(ctx->cr, rgba);
    cairo_set_line_width(ctx->cr, lw);
    cairo_stroke(ctx->cr);
}

// Smooth multi-pass soft elevation drop shadow for floating cards, docks, and modals.
void bc_gfx_shadow_rrect(
    uint64_t handle,
    double x,
    double y,
    double w,
    double h,
    double r,
    double spread,
    double alpha
) {
    if (handle == 0u || spread <= 0.0 || alpha <= 0.0) { return; }
    BcGfxCtx *ctx = (BcGfxCtx *)(uintptr_t)handle;
    const int steps = 6;
    for (int i = steps; i >= 1; --i) {
        double frac = (double)i / (double)steps;
        double pad = spread * frac;
        double oy = spread * 0.35 * frac;
        double a = alpha * (1.0 - frac * 0.85) / (double)steps * 2.1;
        bc_rrect_path(ctx->cr, x - pad, y - pad * 0.5 + oy, w + pad * 2.0, h + pad * 1.5, r + pad * 0.6);
        cairo_set_source_rgba(ctx->cr, 0.02, 0.0, 0.01, a);
        cairo_fill(ctx->cr);
    }
}

void bc_gfx_fill_grad_v(
    uint64_t handle,
    double x,
    double y,
    double w,
    double h,
    double r,
    uint32_t top_rgba,
    uint32_t bot_rgba
) {
    if (handle == 0u) { return; }
    BcGfxCtx *ctx = (BcGfxCtx *)(uintptr_t)handle;
    cairo_pattern_t *pat = cairo_pattern_create_linear(x, y, x, y + h);
    cairo_pattern_add_color_stop_rgba(
        pat, 0.0,
        (double)((top_rgba >> 24) & 0xFFu) / 255.0,
        (double)((top_rgba >> 16) & 0xFFu) / 255.0,
        (double)((top_rgba >> 8) & 0xFFu) / 255.0,
        (double)(top_rgba & 0xFFu) / 255.0
    );
    cairo_pattern_add_color_stop_rgba(
        pat, 1.0,
        (double)((bot_rgba >> 24) & 0xFFu) / 255.0,
        (double)((bot_rgba >> 16) & 0xFFu) / 255.0,
        (double)((bot_rgba >> 8) & 0xFFu) / 255.0,
        (double)(bot_rgba & 0xFFu) / 255.0
    );
    bc_rrect_path(ctx->cr, x, y, w, h, r);
    cairo_set_source(ctx->cr, pat);
    cairo_fill(ctx->cr);
    cairo_pattern_destroy(pat);
}

void bc_gfx_line(uint64_t handle, double x0, double y0, double x1, double y1, double lw, uint32_t rgba) {
    if (handle == 0u) { return; }
    BcGfxCtx *ctx = (BcGfxCtx *)(uintptr_t)handle;
    cairo_new_path(ctx->cr);
    cairo_set_line_cap(ctx->cr, CAIRO_LINE_CAP_ROUND);
    cairo_set_line_width(ctx->cr, lw);
    bc_set_rgba(ctx->cr, rgba);
    cairo_move_to(ctx->cr, x0, y0);
    cairo_line_to(ctx->cr, x1, y1);
    cairo_stroke(ctx->cr);
}

void bc_gfx_circle(
    uint64_t handle,
    double cx,
    double cy,
    double radius,
    uint32_t fill_rgba,
    uint32_t stroke_rgba,
    double lw
) {
    if (handle == 0u || radius <= 0.0) { return; }
    BcGfxCtx *ctx = (BcGfxCtx *)(uintptr_t)handle;
    cairo_new_path(ctx->cr);
    cairo_arc(ctx->cr, cx, cy, radius, 0.0, 2.0 * M_PI);
    if ((fill_rgba & 0xFFu) > 0u) {
        bc_set_rgba(ctx->cr, fill_rgba);
        if ((stroke_rgba & 0xFFu) > 0u && lw > 0.0) {
            cairo_fill_preserve(ctx->cr);
        } else {
            cairo_fill(ctx->cr);
            return;
        }
    }
    if ((stroke_rgba & 0xFFu) > 0u && lw > 0.0) {
        bc_set_rgba(ctx->cr, stroke_rgba);
        cairo_set_line_width(ctx->cr, lw);
        cairo_stroke(ctx->cr);
    } else {
        cairo_new_path(ctx->cr);
    }
}

void bc_gfx_clip_rrect(uint64_t handle, double x, double y, double w, double h, double r) {
    if (handle == 0u) { return; }
    BcGfxCtx *ctx = (BcGfxCtx *)(uintptr_t)handle;
    cairo_save(ctx->cr);
    bc_rrect_path(ctx->cr, x, y, w, h, r);
    cairo_clip(ctx->cr);
}

void bc_gfx_unclip(uint64_t handle) {
    if (handle == 0u) { return; }
    BcGfxCtx *ctx = (BcGfxCtx *)(uintptr_t)handle;
    cairo_restore(ctx->cr);
}

static void bc_select_font(cairo_t *cr, double size, int32_t bold, int32_t mono) {
    const char *family = mono ? "JetBrainsMono Nerd Font" : "Inter";
    cairo_font_weight_t w = bold ? CAIRO_FONT_WEIGHT_BOLD : CAIRO_FONT_WEIGHT_NORMAL;
    cairo_select_font_face(cr, family, CAIRO_FONT_SLANT_NORMAL, w);
    cairo_set_font_size(cr, size);
}

// align: 0 = left, 1 = center, 2 = right. y is vertical center of text!
void bc_gfx_text(
    uint64_t handle,
    const uint8_t *utf8,
    size_t len,
    double x,
    double y,
    double size,
    int32_t bold,
    int32_t mono,
    int32_t align,
    uint32_t rgba
) {
    if (handle == 0u || utf8 == NULL || len == 0u) { return; }
    BcGfxCtx *ctx = (BcGfxCtx *)(uintptr_t)handle;
    char stack_buf[256];
    char *zstr = stack_buf;
    if (len >= sizeof(stack_buf)) {
        zstr = (char *)malloc(len + 1u);
        if (zstr == NULL) { return; }
    }
    memcpy(zstr, utf8, len);
    zstr[len] = '\0';

    bc_select_font(ctx->cr, size, bold, mono);
    cairo_text_extents_t ext;
    cairo_font_extents_t fext;
    cairo_text_extents(ctx->cr, zstr, &ext);
    cairo_font_extents(ctx->cr, &fext);

    double tx = x;
    if (align == 1) {
        tx = x - ext.x_advance * 0.5;
    } else if (align == 2) {
        tx = x - ext.x_advance;
    }
    // Vertically centered around y using consistent font cap metrics
    double ty = y + (fext.ascent - fext.descent) * 0.36;

    bc_set_rgba(ctx->cr, rgba);
    cairo_new_path(ctx->cr);
    cairo_move_to(ctx->cr, tx, ty);
    cairo_show_text(ctx->cr, zstr);
    cairo_new_path(ctx->cr);

    if (zstr != stack_buf) {
        free(zstr);
    }
}

double bc_gfx_measure_text(
    uint64_t handle,
    const uint8_t *utf8,
    size_t len,
    double size,
    int32_t bold,
    int32_t mono
) {
    if (handle == 0u || utf8 == NULL || len == 0u) { return 0.0; }
    BcGfxCtx *ctx = (BcGfxCtx *)(uintptr_t)handle;
    char stack_buf[256];
    char *zstr = stack_buf;
    if (len >= sizeof(stack_buf)) {
        zstr = (char *)malloc(len + 1u);
        if (zstr == NULL) { return 0.0; }
    }
    memcpy(zstr, utf8, len);
    zstr[len] = '\0';

    bc_select_font(ctx->cr, size, bold, mono);
    cairo_text_extents_t ext;
    cairo_text_extents(ctx->cr, zstr, &ext);
    if (zstr != stack_buf) {
        free(zstr);
    }
    return ext.x_advance;
}

// ===========================================================================
// 32 Bespoke Dual-Tone Vector CAD Icons (SolidCraft-class crisp iconography)
// Normalized in [-1, 1] x [-1, 1] scaled by `size * 0.5` around `(cx, cy)`.
// ===========================================================================
// Icon IDs:
//  1: BloodCraft Cube Logo    2: Home              3: Save              4: Undo
//  5: Redo                    6: Sketch / Pencil   7: Box / Extrude     8: Cylinder
//  9: Sphere                 10: Hole             11: Fillet           12: Chamfer
// 13: Shell                  14: Mirror           15: Pattern          16: Parameters (fx)
// 17: Measure                18: Plane            19: Eye Open         20: Eye Closed
// 21: Folder                 22: Body Cube        23: Origin Triad     24: Gear / Settings
// 25: Search                 26: Sun (Light)      27: Moon (Dark)      28: Fit View
// 29: Grid                   30: Wireframe        31: Shaded Cube      32: Close (X)
// 33: Chevron Down           34: Chevron Right    35: AI Sparkle       36: Inspector Panel
// 37: Orbit                  38: Pan              39: Play             40: Step Back
// 41: Step Forward           42: Jump Start       43: Jump End         44: Plus (+)

static void bc_draw_iso_box_clean(cairo_t *cr, double x, double y, double rx, double ry, double h, uint32_t top_c, uint32_t left_c, uint32_t right_c, uint32_t edge_c) {
    cairo_move_to(cr, x, y - ry);
    cairo_line_to(cr, x + rx, y);
    cairo_line_to(cr, x, y + ry);
    cairo_line_to(cr, x - rx, y);
    cairo_close_path(cr);
    bc_set_rgba(cr, top_c);
    cairo_fill(cr);

    cairo_move_to(cr, x - rx, y);
    cairo_line_to(cr, x, y + ry);
    cairo_line_to(cr, x, y + ry + h);
    cairo_line_to(cr, x - rx, y + h);
    cairo_close_path(cr);
    bc_set_rgba(cr, left_c);
    cairo_fill(cr);

    cairo_move_to(cr, x + rx, y);
    cairo_line_to(cr, x, y + ry);
    cairo_line_to(cr, x, y + ry + h);
    cairo_line_to(cr, x + rx, y + h);
    cairo_close_path(cr);
    bc_set_rgba(cr, right_c);
    cairo_fill(cr);

    bc_set_rgba(cr, edge_c);
    cairo_set_line_width(cr, 1.25);
    cairo_move_to(cr, x, y - ry);
    cairo_line_to(cr, x + rx, y);
    cairo_line_to(cr, x + rx, y + h);
    cairo_line_to(cr, x, y + ry + h);
    cairo_line_to(cr, x - rx, y + h);
    cairo_line_to(cr, x - rx, y);
    cairo_close_path(cr);
    cairo_stroke(cr);
    cairo_move_to(cr, x - rx, y); cairo_line_to(cr, x, y + ry); cairo_line_to(cr, x + rx, y);
    cairo_move_to(cr, x, y + ry); cairo_line_to(cr, x, y + ry + h);
    cairo_stroke(cr);
}

void bc_gfx_icon(
    uint64_t handle,
    int32_t icon_id,
    double cx,
    double cy,
    double size,
    uint32_t primary_rgba,
    uint32_t accent_rgba
) {
    if (handle == 0u || size <= 1.0) { return; }
    BcGfxCtx *ctx = (BcGfxCtx *)(uintptr_t)handle;
    cairo_t *cr = ctx->cr;
    cairo_save(cr);
    cairo_new_path(cr);
    cairo_translate(cr, cx, cy);
    double r = size * 0.44;
    double lw = size >= 20.0 ? 1.65 : 1.45;
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
    cairo_set_line_width(cr, lw);

    uint32_t fill_soft = (primary_rgba & 0xFFFFFF00u) | 0x26u;
    uint32_t fill_med = (primary_rgba & 0xFFFFFF00u) | 0x44u;
    uint32_t acc_soft = (accent_rgba & 0xFFFFFF00u) | 0x55u;

    switch (icon_id) {
        case 1: { // BloodCraft Crimson Isometric Cube Logo
            double s = size / 34.0;
            cairo_translate(cr, -16.0 * s, -18.0 * s);
            cairo_scale(cr, s, s);
            bc_set_rgba(cr, 0xEB384CFFu);
            cairo_move_to(cr, 16, 1); cairo_line_to(cr, 30, 9); cairo_line_to(cr, 16, 17); cairo_line_to(cr, 2, 9); cairo_close_path(cr); cairo_fill(cr);
            bc_set_rgba(cr, 0xA81C2CFFu);
            cairo_move_to(cr, 2, 12); cairo_line_to(cr, 14.5, 19.2); cairo_line_to(cr, 14.5, 35); cairo_line_to(cr, 2, 27.5); cairo_close_path(cr); cairo_fill(cr);
            bc_set_rgba(cr, 0xFF6675FFu);
            cairo_move_to(cr, 17.5, 19.2); cairo_line_to(cr, 30, 12); cairo_line_to(cr, 30, 18); cairo_line_to(cr, 17.5, 25.2); cairo_close_path(cr); cairo_fill(cr);
            cairo_move_to(cr, 17.5, 29); cairo_line_to(cr, 30, 21.8); cairo_line_to(cr, 30, 27.5); cairo_line_to(cr, 17.5, 35); cairo_close_path(cr); cairo_fill(cr);
            break;
        }
        case 2: { // Home
            bc_set_rgba(cr, primary_rgba);
            cairo_move_to(cr, -r * 0.9, -r * 0.05);
            cairo_line_to(cr, 0.0, -r * 0.9);
            cairo_line_to(cr, r * 0.9, -r * 0.05);
            cairo_stroke(cr);
            cairo_move_to(cr, -r * 0.62, -r * 0.25);
            cairo_line_to(cr, -r * 0.62, r * 0.8);
            cairo_line_to(cr, r * 0.62, r * 0.8);
            cairo_line_to(cr, r * 0.62, -r * 0.25);
            cairo_stroke(cr);
            break;
        }
        case 3: { // Save floppy
            bc_set_rgba(cr, primary_rgba);
            cairo_move_to(cr, -r * 0.78, -r * 0.8);
            cairo_line_to(cr, r * 0.45, -r * 0.8);
            cairo_line_to(cr, r * 0.8, -r * 0.45);
            cairo_line_to(cr, r * 0.8, r * 0.8);
            cairo_line_to(cr, -r * 0.78, r * 0.8);
            cairo_close_path(cr);
            cairo_stroke(cr);
            cairo_rectangle(cr, -r * 0.42, -r * 0.8, r * 0.72, r * 0.48);
            cairo_stroke(cr);
            bc_set_rgba(cr, accent_rgba);
            cairo_rectangle(cr, -r * 0.42, r * 0.15, r * 0.84, r * 0.65);
            cairo_stroke(cr);
            break;
        }
        case 4: { // Undo
            bc_set_rgba(cr, primary_rgba);
            cairo_move_to(cr, -r * 0.75, -r * 0.2);
            cairo_line_to(cr, -r * 0.3, -r * 0.68);
            cairo_move_to(cr, -r * 0.75, -r * 0.2);
            cairo_line_to(cr, -r * 0.3, r * 0.26);
            cairo_stroke(cr);
            cairo_move_to(cr, -r * 0.7, -r * 0.2);
            cairo_line_to(cr, r * 0.25, -r * 0.2);
            cairo_arc(cr, r * 0.25, r * 0.28, r * 0.48, -0.5 * M_PI, 0.5 * M_PI);
            cairo_line_to(cr, -r * 0.1, r * 0.76);
            cairo_stroke(cr);
            break;
        }
        case 5: { // Redo
            bc_set_rgba(cr, primary_rgba);
            cairo_move_to(cr, r * 0.75, -r * 0.2);
            cairo_line_to(cr, r * 0.3, -r * 0.68);
            cairo_move_to(cr, r * 0.75, -r * 0.2);
            cairo_line_to(cr, r * 0.3, r * 0.26);
            cairo_stroke(cr);
            cairo_move_to(cr, r * 0.7, -r * 0.2);
            cairo_line_to(cr, -r * 0.25, -r * 0.2);
            cairo_arc_negative(cr, -r * 0.25, r * 0.28, r * 0.48, -0.5 * M_PI, 0.5 * M_PI);
            cairo_line_to(cr, r * 0.1, r * 0.76);
            cairo_stroke(cr);
            break;
        }
        case 6: { // Sketch / Pencil on plane
            bc_set_rgba(cr, primary_rgba);
            cairo_rectangle(cr, -r * 0.85, -r * 0.55, r * 1.25, r * 1.25);
            cairo_stroke(cr);
            bc_set_rgba(cr, accent_rgba);
            cairo_move_to(cr, -r * 0.15, r * 0.25);
            cairo_line_to(cr, r * 0.85, -r * 0.85);
            cairo_stroke(cr);
            cairo_new_sub_path(cr);
            cairo_arc(cr, -r * 0.22, r * 0.32, r * 0.12, 0, 2 * M_PI);
            cairo_fill(cr);
            break;
        }
        case 7: { // Box / Extrude (dual-tone crimson top)
            bc_draw_iso_box_clean(cr, 0.0, -r * 0.38, r * 0.82, r * 0.42, r * 0.85, acc_soft, fill_soft, fill_med, primary_rgba);
            bc_set_rgba(cr, accent_rgba);
            cairo_move_to(cr, 0.0, -r * 0.35); cairo_line_to(cr, 0.0, -r * 1.02);
            cairo_move_to(cr, -r * 0.22, -r * 0.80); cairo_line_to(cr, 0.0, -r * 1.02); cairo_line_to(cr, r * 0.22, -r * 0.80);
            cairo_stroke(cr);
            break;
        }
        case 8: { // Cylinder
            cairo_save(cr);
            cairo_translate(cr, 0.0, -r * 0.48);
            cairo_scale(cr, r * 0.76, r * 0.36);
            cairo_new_sub_path(cr);
            cairo_arc(cr, 0.0, 0.0, 1.0, 0.0, 2.0 * M_PI);
            cairo_restore(cr);
            bc_set_rgba(cr, acc_soft);
            cairo_fill_preserve(cr);
            bc_set_rgba(cr, accent_rgba);
            cairo_stroke(cr);

            bc_set_rgba(cr, primary_rgba);
            cairo_move_to(cr, -r * 0.76, -r * 0.48); cairo_line_to(cr, -r * 0.76, r * 0.52);
            cairo_move_to(cr, r * 0.76, -r * 0.48); cairo_line_to(cr, r * 0.76, r * 0.52);
            cairo_stroke(cr);

            cairo_save(cr);
            cairo_translate(cr, 0.0, r * 0.52);
            cairo_scale(cr, r * 0.76, r * 0.36);
            cairo_new_sub_path(cr);
            cairo_arc(cr, 0.0, 0.0, 1.0, 0.0, M_PI);
            cairo_restore(cr);
            cairo_stroke(cr);
            break;
        }
        case 9: { // Sphere
            cairo_new_sub_path(cr);
            cairo_arc(cr, 0.0, 0.0, r * 0.85, 0.0, 2.0 * M_PI);
            bc_set_rgba(cr, fill_soft);
            cairo_fill_preserve(cr);
            bc_set_rgba(cr, primary_rgba);
            cairo_stroke(cr);
            cairo_save(cr);
            cairo_scale(cr, r * 0.85, r * 0.32);
            cairo_new_sub_path(cr);
            cairo_arc(cr, 0.0, 0.0, 1.0, 0.0, 2.0 * M_PI);
            cairo_restore(cr);
            bc_set_rgba(cr, accent_rgba);
            cairo_stroke(cr);
            break;
        }
        case 10: { // Hole (plate with crimson bore)
            bc_draw_iso_box_clean(cr, 0.0, -r * 0.25, r * 0.88, r * 0.45, r * 0.48, fill_soft, fill_med, fill_soft, primary_rgba);
            cairo_save(cr);
            cairo_translate(cr, 0.0, -r * 0.25);
            cairo_scale(cr, r * 0.42, r * 0.21);
            cairo_new_sub_path(cr);
            cairo_arc(cr, 0.0, 0.0, 1.0, 0.0, 2.0 * M_PI);
            cairo_restore(cr);
            bc_set_rgba(cr, accent_rgba);
            cairo_fill(cr);
            break;
        }
        case 11: { // Fillet (rounded corner highlighted crimson)
            bc_set_rgba(cr, primary_rgba);
            cairo_move_to(cr, -r * 0.82, r * 0.82);
            cairo_line_to(cr, -r * 0.82, -r * 0.15);
            cairo_move_to(cr, r * 0.15, -r * 0.82);
            cairo_line_to(cr, r * 0.82, -r * 0.82);
            cairo_line_to(cr, r * 0.82, r * 0.82);
            cairo_line_to(cr, -r * 0.82, r * 0.82);
            cairo_stroke(cr);
            bc_set_rgba(cr, accent_rgba);
            cairo_set_line_width(cr, lw * 1.45);
            cairo_new_sub_path(cr);
            cairo_arc(cr, r * 0.15, r * 0.15, r * 0.97, M_PI, 1.5 * M_PI);
            cairo_stroke(cr);
            break;
        }
        case 12: { // Chamfer (beveled corner highlighted crimson)
            bc_set_rgba(cr, primary_rgba);
            cairo_move_to(cr, -r * 0.82, r * 0.82);
            cairo_line_to(cr, -r * 0.82, -r * 0.1);
            cairo_move_to(cr, r * 0.1, -r * 0.82);
            cairo_line_to(cr, r * 0.82, -r * 0.82);
            cairo_line_to(cr, r * 0.82, r * 0.82);
            cairo_line_to(cr, -r * 0.82, r * 0.82);
            cairo_stroke(cr);
            bc_set_rgba(cr, accent_rgba);
            cairo_set_line_width(cr, lw * 1.45);
            cairo_move_to(cr, -r * 0.82, -r * 0.1);
            cairo_line_to(cr, r * 0.1, -r * 0.82);
            cairo_stroke(cr);
            break;
        }
        case 13: { // Shell (hollowed iso box with crimson inner cavity)
            bc_draw_iso_box_clean(cr, 0.0, -r * 0.36, r * 0.86, r * 0.44, r * 0.78, fill_soft, fill_soft, fill_med, primary_rgba);
            cairo_move_to(cr, 0.0, -r * 0.62);
            cairo_line_to(cr, r * 0.50, -r * 0.36);
            cairo_line_to(cr, 0.0, -r * 0.10);
            cairo_line_to(cr, -r * 0.50, -r * 0.36);
            cairo_close_path(cr);
            bc_set_rgba(cr, acc_soft);
            cairo_fill_preserve(cr);
            bc_set_rgba(cr, accent_rgba);
            cairo_stroke(cr);
            break;
        }
        case 14: { // Mirror
            bc_set_rgba(cr, accent_rgba);
            cairo_move_to(cr, 0.0, -r * 0.9); cairo_line_to(cr, 0.0, r * 0.9);
            cairo_stroke(cr);
            bc_set_rgba(cr, primary_rgba);
            cairo_move_to(cr, -r * 0.25, -r * 0.55); cairo_line_to(cr, -r * 0.85, r * 0.55); cairo_line_to(cr, -r * 0.25, r * 0.55); cairo_close_path(cr);
            cairo_stroke(cr);
            bc_set_rgba(cr, acc_soft);
            cairo_move_to(cr, r * 0.25, -r * 0.55); cairo_line_to(cr, r * 0.85, r * 0.55); cairo_line_to(cr, r * 0.25, r * 0.55); cairo_close_path(cr);
            cairo_fill_preserve(cr);
            bc_set_rgba(cr, accent_rgba);
            cairo_stroke(cr);
            break;
        }
        case 15: { // Pattern 2x2 grid
            double b = r * 0.62;
            double o = r * 0.18;
            bc_set_rgba(cr, accent_rgba);
            cairo_rectangle(cr, -o - b, -o - b, b, b); cairo_fill(cr);
            bc_set_rgba(cr, primary_rgba);
            cairo_rectangle(cr, o, -o - b, b, b);
            cairo_rectangle(cr, -o - b, o, b, b);
            cairo_rectangle(cr, o, o, b, b);
            cairo_stroke(cr);
            break;
        }
        case 16: { // Parameters fx (italic math typography)
            cairo_select_font_face(cr, "Inter", CAIRO_FONT_SLANT_ITALIC, CAIRO_FONT_WEIGHT_BOLD);
            cairo_set_font_size(cr, size * 0.68);
            cairo_text_extents_t ext;
            cairo_text_extents(cr, "fx", &ext);
            bc_set_rgba(cr, accent_rgba);
            cairo_move_to(cr, -ext.x_advance * 0.52, ext.height * 0.36);
            cairo_show_text(cr, "fx");
            cairo_new_path(cr);
            break;
        }
        case 17: { // Measure ruler
            bc_set_rgba(cr, primary_rgba);
            cairo_rotate(cr, -M_PI * 0.25);
            cairo_rectangle(cr, -r * 0.9, -r * 0.34, r * 1.8, r * 0.68);
            cairo_stroke(cr);
            bc_set_rgba(cr, accent_rgba);
            for (int k = -2; k <= 2; ++k) {
                double tx = k * r * 0.34;
                cairo_move_to(cr, tx, -r * 0.34);
                cairo_line_to(cr, tx, k % 2 == 0 ? r * 0.05 : -r * 0.08);
            }
            cairo_stroke(cr);
            break;
        }
        case 18: { // Plane
            cairo_move_to(cr, 0.0, -r * 0.65);
            cairo_line_to(cr, r * 0.95, 0.0);
            cairo_line_to(cr, 0.0, r * 0.65);
            cairo_line_to(cr, -r * 0.95, 0.0);
            cairo_close_path(cr);
            bc_set_rgba(cr, acc_soft);
            cairo_fill_preserve(cr);
            bc_set_rgba(cr, accent_rgba);
            cairo_stroke(cr);
            break;
        }
        case 19: { // Eye Open
            bc_set_rgba(cr, primary_rgba);
            cairo_move_to(cr, -r * 0.95, 0.0);
            cairo_curve_to(cr, -r * 0.45, -r * 0.65, r * 0.45, -r * 0.65, r * 0.95, 0.0);
            cairo_curve_to(cr, r * 0.45, r * 0.65, -r * 0.45, r * 0.65, -r * 0.95, 0.0);
            cairo_stroke(cr);
            cairo_new_sub_path(cr);
            cairo_arc(cr, 0.0, 0.0, r * 0.28, 0.0, 2.0 * M_PI);
            cairo_fill(cr);
            break;
        }
        case 20: { // Eye Closed
            bc_set_rgba(cr, primary_rgba);
            cairo_move_to(cr, -r * 0.9, 0.0);
            cairo_curve_to(cr, -r * 0.4, -r * 0.55, r * 0.4, -r * 0.55, r * 0.9, 0.0);
            cairo_stroke(cr);
            cairo_move_to(cr, -r * 0.8, r * 0.65);
            cairo_line_to(cr, r * 0.8, -r * 0.65);
            cairo_stroke(cr);
            break;
        }
        case 21: { // Folder
            bc_set_rgba(cr, fill_soft);
            cairo_move_to(cr, -r * 0.88, -r * 0.62);
            cairo_line_to(cr, -r * 0.2, -r * 0.62);
            cairo_line_to(cr, 0.0, -r * 0.36);
            cairo_line_to(cr, r * 0.88, -r * 0.36);
            cairo_line_to(cr, r * 0.88, r * 0.68);
            cairo_line_to(cr, -r * 0.88, r * 0.68);
            cairo_close_path(cr);
            cairo_fill_preserve(cr);
            bc_set_rgba(cr, primary_rgba);
            cairo_stroke(cr);
            break;
        }
        case 22: { // Body Cube (small browser icon)
            bc_draw_iso_box_clean(cr, 0.0, -r * 0.36, r * 0.82, r * 0.40, r * 0.78, acc_soft, fill_soft, fill_med, primary_rgba);
            break;
        }
        case 23: { // Origin Triad
            bc_set_rgba(cr, 0xEB384CFFu);
            cairo_move_to(cr, 0.0, 0.0); cairo_line_to(cr, r * 0.85, r * 0.42); cairo_stroke(cr);
            bc_set_rgba(cr, 0x45CC78FFu);
            cairo_move_to(cr, 0.0, 0.0); cairo_line_to(cr, -r * 0.85, r * 0.42); cairo_stroke(cr);
            bc_set_rgba(cr, 0x5C9DFFFFu);
            cairo_move_to(cr, 0.0, 0.0); cairo_line_to(cr, 0.0, -r * 0.90); cairo_stroke(cr);
            break;
        }
        case 24: { // Gear / Settings
            bc_set_rgba(cr, primary_rgba);
            cairo_new_sub_path(cr);
            cairo_arc(cr, 0.0, 0.0, r * 0.38, 0.0, 2.0 * M_PI);
            cairo_stroke(cr);
            for (int k = 0; k < 8; ++k) {
                double a = (double)k * M_PI * 0.25;
                cairo_move_to(cr, cos(a) * r * 0.56, sin(a) * r * 0.56);
                cairo_line_to(cr, cos(a) * r * 0.86, sin(a) * r * 0.86);
            }
            cairo_stroke(cr);
            break;
        }
        case 25: { // Search magnifier
            bc_set_rgba(cr, primary_rgba);
            cairo_new_sub_path(cr);
            cairo_arc(cr, -r * 0.16, -r * 0.16, r * 0.54, 0.0, 2.0 * M_PI);
            cairo_stroke(cr);
            cairo_move_to(cr, r * 0.24, r * 0.24);
            cairo_line_to(cr, r * 0.82, r * 0.82);
            cairo_stroke(cr);
            break;
        }
        case 26: { // Sun (Light mode)
            bc_set_rgba(cr, primary_rgba);
            cairo_new_sub_path(cr);
            cairo_arc(cr, 0.0, 0.0, r * 0.42, 0.0, 2.0 * M_PI);
            cairo_stroke(cr);
            for (int k = 0; k < 8; ++k) {
                double a = (double)k * M_PI * 0.25;
                cairo_move_to(cr, cos(a) * r * 0.64, sin(a) * r * 0.64);
                cairo_line_to(cr, cos(a) * r * 0.90, sin(a) * r * 0.90);
            }
            cairo_stroke(cr);
            break;
        }
        case 27: { // Moon (Dark mode crescent)
            bc_set_rgba(cr, primary_rgba);
            cairo_new_sub_path(cr);
            cairo_arc(cr, 0.0, 0.0, r * 0.72, 0.25 * M_PI, 1.75 * M_PI);
            cairo_arc_negative(cr, r * 0.42, -r * 0.08, r * 0.58, 1.52 * M_PI, 0.48 * M_PI);
            cairo_close_path(cr);
            cairo_stroke(cr);
            break;
        }
        case 28: { // Fit View (4 corner brackets + dot)
            bc_set_rgba(cr, primary_rgba);
            double c = r * 0.82, s = r * 0.36;
            cairo_move_to(cr, -c, -c + s); cairo_line_to(cr, -c, -c); cairo_line_to(cr, -c + s, -c);
            cairo_move_to(cr, c - s, -c); cairo_line_to(cr, c, -c); cairo_line_to(cr, c, -c + s);
            cairo_move_to(cr, c, c - s); cairo_line_to(cr, c, c); cairo_line_to(cr, c - s, c);
            cairo_move_to(cr, -c + s, c); cairo_line_to(cr, -c, c); cairo_line_to(cr, -c, c - s);
            cairo_stroke(cr);
            bc_set_rgba(cr, accent_rgba);
            cairo_new_sub_path(cr);
            cairo_arc(cr, 0.0, 0.0, r * 0.20, 0.0, 2.0 * M_PI);
            cairo_fill(cr);
            break;
        }
        case 29: { // Grid
            bc_set_rgba(cr, primary_rgba);
            double c = r * 0.82;
            cairo_rectangle(cr, -c, -c, c * 2.0, c * 2.0);
            cairo_move_to(cr, -c / 3.0, -c); cairo_line_to(cr, -c / 3.0, c);
            cairo_move_to(cr, c / 3.0, -c); cairo_line_to(cr, c / 3.0, c);
            cairo_move_to(cr, -c, -c / 3.0); cairo_line_to(cr, c, -c / 3.0);
            cairo_move_to(cr, -c, c / 3.0); cairo_line_to(cr, c, c / 3.0);
            cairo_stroke(cr);
            break;
        }
        case 30: { // Wireframe Cube
            bc_set_rgba(cr, accent_rgba);
            cairo_move_to(cr, 0.0, -r * 0.85);
            cairo_line_to(cr, r * 0.82, -r * 0.40);
            cairo_line_to(cr, r * 0.82, r * 0.45);
            cairo_line_to(cr, 0.0, r * 0.88);
            cairo_line_to(cr, -r * 0.82, r * 0.45);
            cairo_line_to(cr, -r * 0.82, -r * 0.40);
            cairo_close_path(cr);
            cairo_move_to(cr, -r * 0.82, -r * 0.40); cairo_line_to(cr, 0.0, 0.02); cairo_line_to(cr, r * 0.82, -r * 0.40);
            cairo_move_to(cr, 0.0, 0.02); cairo_line_to(cr, 0.0, r * 0.88);
            cairo_stroke(cr);
            break;
        }
        case 31: { // Shaded Cube
            bc_draw_iso_box_clean(cr, 0.0, -r * 0.38, r * 0.82, r * 0.40, r * 0.80, acc_soft, fill_med, fill_soft, primary_rgba);
            break;
        }
        case 32: { // Close X
            bc_set_rgba(cr, primary_rgba);
            double c = r * 0.58;
            cairo_move_to(cr, -c, -c); cairo_line_to(cr, c, c);
            cairo_move_to(cr, c, -c); cairo_line_to(cr, -c, c);
            cairo_stroke(cr);
            break;
        }
        case 33: { // Chevron Down
            bc_set_rgba(cr, primary_rgba);
            cairo_move_to(cr, -r * 0.52, -r * 0.22);
            cairo_line_to(cr, 0.0, r * 0.30);
            cairo_line_to(cr, r * 0.52, -r * 0.22);
            cairo_stroke(cr);
            break;
        }
        case 34: { // Chevron Right
            bc_set_rgba(cr, primary_rgba);
            cairo_move_to(cr, -r * 0.22, -r * 0.52);
            cairo_line_to(cr, r * 0.30, 0.0);
            cairo_line_to(cr, -r * 0.22, r * 0.52);
            cairo_stroke(cr);
            break;
        }
        case 35: { // AI Sparkle
            bc_set_rgba(cr, accent_rgba);
            cairo_move_to(cr, 0.0, -r * 0.90);
            cairo_curve_to(cr, r * 0.12, -r * 0.12, r * 0.12, -r * 0.12, r * 0.90, 0.0);
            cairo_curve_to(cr, r * 0.12, r * 0.12, r * 0.12, r * 0.12, 0.0, r * 0.90);
            cairo_curve_to(cr, -r * 0.12, r * 0.12, -r * 0.12, r * 0.12, -r * 0.90, 0.0);
            cairo_curve_to(cr, -r * 0.12, -r * 0.12, -r * 0.12, -r * 0.12, 0.0, -r * 0.90);
            cairo_close_path(cr);
            cairo_fill(cr);
            break;
        }
        case 36: { // Inspector / Sidebar panel
            bc_set_rgba(cr, primary_rgba);
            double c = r * 0.80;
            cairo_rectangle(cr, -c, -c * 0.82, c * 2.0, c * 1.64);
            cairo_move_to(cr, c * 0.22, -c * 0.82); cairo_line_to(cr, c * 0.22, c * 0.82);
            cairo_stroke(cr);
            break;
        }
        case 37: { // Orbit
            bc_set_rgba(cr, primary_rgba);
            cairo_new_sub_path(cr);
            cairo_arc(cr, 0.0, 0.0, r * 0.78, 0.25 * M_PI, 1.85 * M_PI);
            cairo_stroke(cr);
            cairo_move_to(cr, r * 0.72, -r * 0.62); cairo_line_to(cr, r * 0.72, -r * 0.18); cairo_line_to(cr, r * 0.28, -r * 0.25);
            cairo_stroke(cr);
            break;
        }
        case 38: { // Pan (4-way arrow)
            bc_set_rgba(cr, primary_rgba);
            cairo_move_to(cr, -r * 0.80, 0.0); cairo_line_to(cr, r * 0.80, 0.0);
            cairo_move_to(cr, 0.0, -r * 0.80); cairo_line_to(cr, 0.0, r * 0.80);
            cairo_stroke(cr);
            double a = r * 0.24, c = r * 0.80;
            cairo_move_to(cr, -a, -c + a); cairo_line_to(cr, 0, -c); cairo_line_to(cr, a, -c + a);
            cairo_move_to(cr, -a, c - a); cairo_line_to(cr, 0, c); cairo_line_to(cr, a, c - a);
            cairo_move_to(cr, -c + a, -a); cairo_line_to(cr, -c, 0); cairo_line_to(cr, -c + a, a);
            cairo_move_to(cr, c - a, -a); cairo_line_to(cr, c, 0); cairo_line_to(cr, c - a, a);
            cairo_stroke(cr);
            break;
        }
        case 39: { // Play triangle
            bc_set_rgba(cr, primary_rgba);
            cairo_move_to(cr, -r * 0.48, -r * 0.74);
            cairo_line_to(cr, r * 0.76, 0.0);
            cairo_line_to(cr, -r * 0.48, r * 0.74);
            cairo_close_path(cr);
            cairo_fill(cr);
            break;
        }
        case 40: { // Step Back
            bc_set_rgba(cr, primary_rgba);
            cairo_move_to(cr, r * 0.56, -r * 0.68);
            cairo_line_to(cr, -r * 0.56, 0.0);
            cairo_line_to(cr, r * 0.56, r * 0.68);
            cairo_close_path(cr);
            cairo_fill(cr);
            break;
        }
        case 41: { // Step Forward
            bc_set_rgba(cr, primary_rgba);
            cairo_move_to(cr, -r * 0.56, -r * 0.68);
            cairo_line_to(cr, r * 0.56, 0.0);
            cairo_line_to(cr, -r * 0.56, r * 0.68);
            cairo_close_path(cr);
            cairo_fill(cr);
            break;
        }
        case 42: { // Jump Start |<
            bc_set_rgba(cr, primary_rgba);
            cairo_set_line_width(cr, lw * 1.15);
            cairo_move_to(cr, -r * 0.68, -r * 0.68); cairo_line_to(cr, -r * 0.68, r * 0.68); cairo_stroke(cr);
            cairo_move_to(cr, r * 0.64, -r * 0.68); cairo_line_to(cr, -r * 0.36, 0.0); cairo_line_to(cr, r * 0.64, r * 0.68);
            cairo_close_path(cr); cairo_fill(cr);
            break;
        }
        case 43: { // Jump End >|
            bc_set_rgba(cr, primary_rgba);
            cairo_set_line_width(cr, lw * 1.15);
            cairo_move_to(cr, r * 0.68, -r * 0.68); cairo_line_to(cr, r * 0.68, r * 0.68); cairo_stroke(cr);
            cairo_move_to(cr, -r * 0.64, -r * 0.68); cairo_line_to(cr, r * 0.36, 0.0); cairo_line_to(cr, -r * 0.64, r * 0.68);
            cairo_close_path(cr); cairo_fill(cr);
            break;
        }
        case 44: { // Plus +
            bc_set_rgba(cr, primary_rgba);
            cairo_move_to(cr, -r * 0.62, 0.0); cairo_line_to(cr, r * 0.62, 0.0);
            cairo_move_to(cr, 0.0, -r * 0.62); cairo_line_to(cr, 0.0, r * 0.62);
            cairo_stroke(cr);
            break;
        }
        case 45: { // New Document (page + crimson plus badge)
            bc_set_rgba(cr, fill_soft);
            cairo_move_to(cr, -r * 0.72, -r * 0.88);
            cairo_line_to(cr, r * 0.28, -r * 0.88);
            cairo_line_to(cr, r * 0.68, -r * 0.46);
            cairo_line_to(cr, r * 0.68, r * 0.84);
            cairo_line_to(cr, -r * 0.72, r * 0.84);
            cairo_close_path(cr);
            cairo_fill_preserve(cr);
            bc_set_rgba(cr, primary_rgba);
            cairo_stroke(cr);
            cairo_move_to(cr, r * 0.28, -r * 0.88);
            cairo_line_to(cr, r * 0.28, -r * 0.46);
            cairo_line_to(cr, r * 0.68, -r * 0.46);
            cairo_stroke(cr);
            // Crimson circle + plus badge bottom-right
            cairo_new_sub_path(cr);
            cairo_arc(cr, r * 0.56, r * 0.56, r * 0.42, 0.0, 2.0 * M_PI);
            bc_set_rgba(cr, accent_rgba);
            cairo_fill(cr);
            bc_set_rgba(cr, 0xFFFFFFFFu);
            cairo_set_line_width(cr, lw * 1.05);
            cairo_move_to(cr, r * 0.34, r * 0.56); cairo_line_to(cr, r * 0.78, r * 0.56);
            cairo_move_to(cr, r * 0.56, r * 0.34); cairo_line_to(cr, r * 0.56, r * 0.78);
            cairo_stroke(cr);
            break;
        }
        case 46: { // Import (iso cube + downward crimson arrow)
            bc_draw_iso_box_clean(cr, 0.0, r * 0.02, r * 0.78, r * 0.38, r * 0.68, fill_soft, fill_med, fill_soft, primary_rgba);
            bc_set_rgba(cr, accent_rgba);
            cairo_set_line_width(cr, lw * 1.35);
            cairo_move_to(cr, 0.0, -r * 0.96); cairo_line_to(cr, 0.0, r * 0.02);
            cairo_move_to(cr, -r * 0.34, -r * 0.32); cairo_line_to(cr, 0.0, r * 0.04); cairo_line_to(cr, r * 0.34, -r * 0.32);
            cairo_stroke(cr);
            break;
        }
        case 47: { // Export (iso cube + upward crimson arrow)
            bc_draw_iso_box_clean(cr, 0.0, r * 0.02, r * 0.78, r * 0.38, r * 0.68, fill_soft, fill_med, fill_soft, primary_rgba);
            bc_set_rgba(cr, accent_rgba);
            cairo_set_line_width(cr, lw * 1.35);
            cairo_move_to(cr, 0.0, r * 0.02); cairo_line_to(cr, 0.0, -r * 0.96);
            cairo_move_to(cr, -r * 0.34, -r * 0.62); cairo_line_to(cr, 0.0, -r * 0.96); cairo_line_to(cr, r * 0.34, -r * 0.62);
            cairo_stroke(cr);
            break;
        }
        case 48: { // Back arrow (<)
            bc_set_rgba(cr, primary_rgba);
            cairo_move_to(cr, r * 0.32, -r * 0.58);
            cairo_line_to(cr, -r * 0.32, 0.0);
            cairo_line_to(cr, r * 0.32, r * 0.58);
            cairo_stroke(cr);
            break;
        }
        case 49: { // Sample Preview: Sample Plate (crimson plate + bored central boss + holes)
            uint32_t top_c = 0xD93848FFu, left_c = 0x8F1D2AFFu, right_c = 0xB32737FFu, edge_c = 0x240C10FFu;
            bc_draw_iso_box_clean(cr, 0.0, r * 0.14, r * 0.92, r * 0.44, r * 0.24, top_c, left_c, right_c, edge_c);
            // Two mounting holes on plate
            cairo_save(cr); cairo_translate(cr, -r * 0.48, r * 0.14); cairo_scale(cr, r * 0.14, r * 0.075);
            cairo_new_sub_path(cr); cairo_arc(cr, 0, 0, 1.0, 0, 2.0 * M_PI); cairo_restore(cr);
            bc_set_rgba(cr, 0x3D1017FFu); cairo_fill(cr);
            cairo_save(cr); cairo_translate(cr, r * 0.48, r * 0.14); cairo_scale(cr, r * 0.14, r * 0.075);
            cairo_new_sub_path(cr); cairo_arc(cr, 0, 0, 1.0, 0, 2.0 * M_PI); cairo_restore(cr);
            bc_set_rgba(cr, 0x3D1017FFu); cairo_fill(cr);
            // Central boss cylinder
            cairo_save(cr);
            bc_set_rgba(cr, right_c);
            cairo_move_to(cr, -r * 0.32, -r * 0.44); cairo_line_to(cr, -r * 0.32, r * 0.08);
            cairo_line_to(cr, r * 0.32, r * 0.08); cairo_line_to(cr, r * 0.32, -r * 0.44);
            cairo_close_path(cr); cairo_fill(cr);
            cairo_translate(cr, 0.0, r * 0.08); cairo_scale(cr, r * 0.32, r * 0.16);
            cairo_new_sub_path(cr); cairo_arc(cr, 0, 0, 1.0, 0, M_PI); cairo_restore(cr);
            bc_set_rgba(cr, right_c); cairo_fill(cr);
            // Boss top + concentric bore
            cairo_save(cr); cairo_translate(cr, 0.0, -r * 0.44); cairo_scale(cr, r * 0.32, r * 0.16);
            cairo_new_sub_path(cr); cairo_arc(cr, 0, 0, 1.0, 0, 2.0 * M_PI); cairo_restore(cr);
            bc_set_rgba(cr, 0xEC5262FFu); cairo_fill_preserve(cr); bc_set_rgba(cr, edge_c); cairo_set_line_width(cr, 1.1); cairo_stroke(cr);
            cairo_save(cr); cairo_translate(cr, 0.0, -r * 0.44); cairo_scale(cr, r * 0.17, r * 0.085);
            cairo_new_sub_path(cr); cairo_arc(cr, 0, 0, 1.0, 0, 2.0 * M_PI); cairo_restore(cr);
            bc_set_rgba(cr, 0x3D1017FFu); cairo_fill_preserve(cr); bc_set_rgba(cr, edge_c); cairo_stroke(cr);
            break;
        }
        case 50: { // Sample Preview: Bolted Flange (circular disc + hub + bolt ring)
            uint32_t top_c = 0xD93848FFu, side_c = 0x991E2CFFu, edge_c = 0x240C10FFu;
            cairo_save(cr); cairo_translate(cr, 0.0, r * 0.24); cairo_scale(cr, r * 0.88, r * 0.44);
            cairo_new_sub_path(cr); cairo_arc(cr, 0, 0, 1.0, 0, 2.0 * M_PI); cairo_restore(cr);
            bc_set_rgba(cr, side_c); cairo_fill_preserve(cr); bc_set_rgba(cr, edge_c); cairo_set_line_width(cr, 1.1); cairo_stroke(cr);
            cairo_save(cr); cairo_translate(cr, 0.0, r * 0.06); cairo_scale(cr, r * 0.88, r * 0.44);
            cairo_new_sub_path(cr); cairo_arc(cr, 0, 0, 1.0, 0, 2.0 * M_PI); cairo_restore(cr);
            bc_set_rgba(cr, top_c); cairo_fill_preserve(cr); bc_set_rgba(cr, edge_c); cairo_stroke(cr);
            // 6 bolt holes around ring
            for (int k = 0; k < 6; ++k) {
                double a = (double)k * M_PI / 3.0;
                double hx = cos(a) * r * 0.62, hy = r * 0.06 + sin(a) * r * 0.30;
                cairo_save(cr); cairo_translate(cr, hx, hy); cairo_scale(cr, r * 0.09, r * 0.048);
                cairo_new_sub_path(cr); cairo_arc(cr, 0, 0, 1.0, 0, 2.0 * M_PI); cairo_restore(cr);
                bc_set_rgba(cr, 0x3D1017FFu); cairo_fill(cr);
            }
            // Central hub
            bc_set_rgba(cr, side_c);
            cairo_rectangle(cr, -r * 0.34, -r * 0.36, r * 0.68, r * 0.42); cairo_fill(cr);
            cairo_save(cr); cairo_translate(cr, 0.0, -r * 0.36); cairo_scale(cr, r * 0.34, r * 0.17);
            cairo_new_sub_path(cr); cairo_arc(cr, 0, 0, 1.0, 0, 2.0 * M_PI); cairo_restore(cr);
            bc_set_rgba(cr, 0xEC5262FFu); cairo_fill_preserve(cr); bc_set_rgba(cr, edge_c); cairo_stroke(cr);
            cairo_save(cr); cairo_translate(cr, 0.0, -r * 0.36); cairo_scale(cr, r * 0.18, r * 0.09);
            cairo_new_sub_path(cr); cairo_arc(cr, 0, 0, 1.0, 0, 2.0 * M_PI); cairo_restore(cr);
            bc_set_rgba(cr, 0x3D1017FFu); cairo_fill(cr);
            break;
        }
        case 51: { // Sample Preview: Plastic Enclosure (shelled crimson box with hollow interior)
            uint32_t top_c = 0xE64B5BFFu, left_c = 0x8F1D2AFFu, right_c = 0xB82838FFu, cav_c = 0x4A121BFFu, edge_c = 0x240C10FFu;
            bc_draw_iso_box_clean(cr, 0.0, -r * 0.24, r * 0.88, r * 0.42, r * 0.66, top_c, left_c, right_c, edge_c);
            // Hollow inner cavity
            cairo_move_to(cr, 0.0, -r * 0.56);
            cairo_line_to(cr, r * 0.68, -r * 0.24);
            cairo_line_to(cr, 0.0, r * 0.08);
            cairo_line_to(cr, -r * 0.68, -r * 0.24);
            cairo_close_path(cr);
            bc_set_rgba(cr, cav_c); cairo_fill_preserve(cr);
            bc_set_rgba(cr, edge_c); cairo_set_line_width(cr, 1.05); cairo_stroke(cr);
            break;
        }
        case 52: { // Sample Preview: Stepped Shaft (horizontal turned multi-step crimson shaft)
            uint32_t c1 = 0xD93848FFu, c2 = 0xB32737FFu, c3 = 0xEC5262FFu, edge_c = 0x240C10FFu;
            cairo_rotate(cr, -0.35);
            bc_set_rgba(cr, c2); cairo_rectangle(cr, -r * 0.88, -r * 0.22, r * 0.55, r * 0.44); cairo_fill_preserve(cr); bc_set_rgba(cr, edge_c); cairo_set_line_width(cr, 1.1); cairo_stroke(cr);
            bc_set_rgba(cr, c1); cairo_rectangle(cr, -r * 0.34, -r * 0.38, r * 0.72, r * 0.76); cairo_fill_preserve(cr); bc_set_rgba(cr, edge_c); cairo_stroke(cr);
            bc_set_rgba(cr, c3); cairo_rectangle(cr, r * 0.38, -r * 0.24, r * 0.48, r * 0.48); cairo_fill_preserve(cr); bc_set_rgba(cr, edge_c); cairo_stroke(cr);
            break;
        }
        case 53: { // Sample Preview: L-Bracket (machined right-angle crimson bracket)
            uint32_t top_c = 0xE64B5BFFu, left_c = 0x8F1D2AFFu, right_c = 0xB82838FFu, edge_c = 0x240C10FFu;
            bc_draw_iso_box_clean(cr, r * 0.14, r * 0.20, r * 0.74, r * 0.34, r * 0.22, top_c, left_c, right_c, edge_c);
            bc_draw_iso_box_clean(cr, -r * 0.36, -r * 0.52, r * 0.26, r * 0.34, r * 0.72, top_c, left_c, right_c, edge_c);
            break;
        }
        default: {
            bc_draw_iso_box_clean(cr, 0.0, -r * 0.36, r * 0.78, r * 0.38, r * 0.74, acc_soft, fill_soft, fill_med, primary_rgba);
            break;
        }
    }
    cairo_new_path(cr);
    cairo_restore(cr);
}
