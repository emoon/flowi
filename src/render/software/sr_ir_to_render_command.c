// Software backend: neutral render IR -> internal RenderCommand list.
//
// The neutral IR (ui/render_ir.h) carries drawing intent only: colors are not premultiplied, the frame's
// global_alpha is not folded in, gradients are four per-corner colors, rounded rects are not pre-split, and
// resources are referenced by handle, never by baked pixels. This translator turns all of that into the
// software renderer's internal RenderCommand form.

#include "sr_ir_to_render_command.h"

#include <core/core.h>
#include <core/arena.h>
#include <core/math.h>
#include <core/perf_scope.h>
#include <core/simd.h>
#include "sr_command.h"
#include "sr_image_convert.h"
#include "sr_render_helpers.h"
#include "sw_glyph_cache.h"
#include <ui/font_cache.h>
#include <ui/image/image.h>
#include <ui/image/image_cache.h>
#include <ui/render_ir.h>
#include <assert.h>
#include <math.h>

// Color helpers: the IR stores raw intent; folding global_alpha and premultiplying happens here.

static inline u8 sr_fold_global_alpha(u8 a, u8 global_alpha) {
    return (global_alpha == 255) ? a : (u8)((a * global_alpha + 127) / 255);
}

// Premultiplied solid color replicated across four pixels (fills, borders, text tint).
static inline u8x16 sr_color_premul(FlColor c, u8 global_alpha) {
    u8 a = sr_fold_global_alpha(c.a, global_alpha);
    const u8 colors[16] = { c.r, c.g, c.b, a, c.r, c.g, c.b, a, c.r, c.g, c.b, a, c.r, c.g, c.b, a };
    return sr_premultiply_rgba(u8x16_load_unaligned(colors, 0));
}

// Raw (non-premultiplied) tint replicated across four pixels. The frame's global_alpha rides in
// RenderCommand.global_alpha, not in the tint.
static inline u8x16 sr_color_raw(FlColor c) {
    const u8 colors[16] = { c.r, c.g, c.b, c.a, c.r, c.g, c.b, c.a, c.r, c.g, c.b, c.a, c.r, c.g, c.b, c.a };
    return u8x16_load_unaligned(colors, 0);
}

// Straight (non-premultiplied) solid color with global_alpha folded into the alpha channel, replicated across
// four pixels. Fills and borders composite straight-over (out = rgb*a + bg*(1-a)).
static inline u8x16 sr_color_straight(FlColor c, u8 global_alpha) {
    u8 a = sr_fold_global_alpha(c.a, global_alpha);
    const u8 colors[16] = { c.r, c.g, c.b, a, c.r, c.g, c.b, a, c.r, c.g, c.b, a, c.r, c.g, c.b, a };
    return u8x16_load_unaligned(colors, 0);
}

static inline bool sr_color_eq(FlColor a, FlColor b) {
    return a.r == b.r && a.g == b.g && a.b == b.b && a.a == b.a;
}

static inline f32x4 sr_rect_to_aabb(FlRect r) {
    return f32x4_new(r.x, r.y, r.x + r.w, r.y + r.h);
}

static bool rect_is_finite(FlRect r) {
    return isfinite(r.x) && isfinite(r.y) && isfinite(r.w) && isfinite(r.h);
}

static bool rect_aabb_is_finite(FlRect r) {
    return rect_is_finite(r) && isfinite(r.x + r.w) && isfinite(r.y + r.h);
}

static bool rect_is_integer(FlRect r) {
    return floorf(r.x) == r.x && floorf(r.y) == r.y && floorf(r.w) == r.w && floorf(r.h) == r.h;
}

static bool image_has_src_rect(const FlCmdImage* im) {
    return im->src.w > 0.0f && im->src.h > 0.0f;
}

static bool image_src_rect(const FlCmdImage* im, const ImageData* src, FlRect* out) {
    *out = (FlRect) { 0.0f, 0.0f, (float)src->width, (float)src->height };
    if (!image_has_src_rect(im)) {
        return false;
    }

    float x0 = clamp(im->src.x, 0.0f, (float)src->width);
    float y0 = clamp(im->src.y, 0.0f, (float)src->height);
    float x1 = clamp(im->src.x + im->src.w, x0, (float)src->width);
    float y1 = clamp(im->src.y + im->src.h, y0, (float)src->height);
    out->x = x0;
    out->y = y0;
    out->w = x1 - x0;
    out->h = y1 - y0;
    return out->w > 0.0f && out->h > 0.0f;
}

static inline float sr_clamp_radius(float radius, float max_radius) {
    if (!isfinite(radius) || !isfinite(max_radius)) {
        return 0.0f;
    }
    return fminf(fmaxf(radius, 0.0f), fmaxf(max_radius, 0.0f));
}

static inline RenderCommand* sr_alloc_command(const SrIrRequest* req) {
    return arena_alloc_zero(req->commands_arena, RenderCommand);
}

// FillRect: solid (four equal corners) or gradient (four differing). Gradient setup is deferred to
// sr_command_setup; rounded corners are clamped and split here.

static bool fill_corners_are_solid(const FlColor corner[4]) {
    return sr_color_eq(corner[0], corner[1]) && sr_color_eq(corner[0], corner[2]) && sr_color_eq(corner[0], corner[3]);
}

static void set_solid_fill(const SrIrRequest* req, RenderCommand* cmd, FlColor color) {
    cmd->mask = RenderMask_DrawQuad;
    if (sr_fold_global_alpha(color.a, req->global_alpha) < 255) {
        cmd->mask |= RenderMask_BlendWithBackground;
    }
    cmd->corner_colors = sr_color_straight(color, req->global_alpha);
}

// Four corners packed as straight RGBA in [TL,TR,BL,BR] order.
static void set_gradient_fill(const SrIrRequest* req, RenderCommand* cmd, const FlColor corner[4]) {
    u8 packed[16];
    bool translucent = false;
    for (int i = 0; i < 4; ++i) {
        u8 alpha = sr_fold_global_alpha(corner[i].a, req->global_alpha);
        packed[i * 4 + 0] = corner[i].r;
        packed[i * 4 + 1] = corner[i].g;
        packed[i * 4 + 2] = corner[i].b;
        packed[i * 4 + 3] = alpha;
        translucent |= alpha < 255;
    }
    cmd->corner_colors = u8x16_load_unaligned(packed, 0);
    cmd->mask = RenderMask_DrawQuad | RenderMask_ColorGradient;
    if (translucent) {
        cmd->mask |= RenderMask_BlendWithBackground;
    }
}

static void emit_fill_rect(const SrIrRequest* req, const FlCmdFillRect* fr) {
    if (!rect_aabb_is_finite(fr->rect)) {
        return;
    }

    RenderCommand cmd = { 0 };
    cmd.aabb = sr_rect_to_aabb(fr->rect);

    if (fill_corners_are_solid(fr->corner)) {
        set_solid_fill(req, &cmd, fr->corner[0]);
    } else {
        set_gradient_fill(req, &cmd, fr->corner);
    }

    // Clamp corner radii to half the smaller dimension.
    float max_radius = fminf(fr->rect.w, fr->rect.h) * 0.5f;
    f32x4 corners = f32x4_new(sr_clamp_radius(fr->radius.tl, max_radius), sr_clamp_radius(fr->radius.tr, max_radius),
                              sr_clamp_radius(fr->radius.bl, max_radius), sr_clamp_radius(fr->radius.br, max_radius));
    sr_command_split_rounded(req->commands_arena, &cmd, corners);
}

// Border: per-side widths plus an outer corner radius, emitted as corner and edge quads.

// The color and mask shared by every quad of one border.
typedef struct BorderStyle {
    u8x16 color;
    RenderMask base_mask;
} BorderStyle;

typedef struct BorderCorner {
    float x, y;
    float outer_radius, inner_radius;
    RenderCorner corner;
} BorderCorner;

typedef struct BorderEdge {
    float x0, y0, x1, y1;
} BorderEdge;

static void add_border_corner(const SrIrRequest* req, const BorderStyle* style, const BorderCorner* c) {
    if (c->outer_radius <= 0) {
        return;
    }
    RenderCommand* cmd = sr_alloc_command(req);
    cmd->aabb = f32x4_new(c->x, c->y, c->x + c->outer_radius, c->y + c->outer_radius);
    cmd->corner_colors = style->color;
    cmd->mask = style->base_mask | RenderMask_Border | RenderMask_Corners | render_mask_corner(c->corner);
    cmd->radius = c->outer_radius;
    cmd->inner_radius = c->inner_radius;
    cmd->global_alpha = req->global_alpha;
}

static void add_border_edge(const SrIrRequest* req, const BorderStyle* style, const BorderEdge* e) {
    if (!isfinite(e->x0) || !isfinite(e->y0) || !isfinite(e->x1) || !isfinite(e->y1)) {
        return;
    }
    if (e->x1 <= e->x0 || e->y1 <= e->y0) {
        return;
    }
    RenderCommand* cmd = sr_alloc_command(req);
    cmd->aabb = f32x4_new(e->x0, e->y0, e->x1, e->y1);
    cmd->corner_colors = style->color;
    cmd->mask = style->base_mask;
    cmd->global_alpha = req->global_alpha;
}

static bool border_widths_valid(const FlCmdBorder* b) {
    return isfinite(b->w_l) && isfinite(b->w_r) && isfinite(b->w_t) && isfinite(b->w_b) && b->w_l >= 0.0f
           && b->w_r >= 0.0f && b->w_t >= 0.0f && b->w_b >= 0.0f;
}

static bool border_has_no_width(const FlCmdBorder* b) {
    return b->w_l == 0 && b->w_r == 0 && b->w_t == 0 && b->w_b == 0;
}

static float border_inner_radius(float radius, float width_a, float width_b) {
    return fmaxf(0.0f, radius - fmaxf(width_a, width_b));
}

// Rounded corners: outer_radius = corner_radius, inner_radius = corner_radius - border_width.
static void add_border_corners(const SrIrRequest* req, const BorderStyle* style, const FlCmdBorder* b,
                               FlCornerRadius r) {
    float right = b->rect.x + b->rect.w;
    float bottom = b->rect.y + b->rect.h;

    add_border_corner(req, style,
                      &(BorderCorner) {
                          .x = b->rect.x,
                          .y = b->rect.y,
                          .outer_radius = r.tl,
                          .inner_radius = border_inner_radius(r.tl, b->w_l, b->w_t),
                          .corner = RenderCorner_TopLeft,
                      });
    add_border_corner(req, style,
                      &(BorderCorner) {
                          .x = right - r.tr,
                          .y = b->rect.y,
                          .outer_radius = r.tr,
                          .inner_radius = border_inner_radius(r.tr, b->w_r, b->w_t),
                          .corner = RenderCorner_TopRight,
                      });
    add_border_corner(req, style,
                      &(BorderCorner) {
                          .x = b->rect.x,
                          .y = bottom - r.bl,
                          .outer_radius = r.bl,
                          .inner_radius = border_inner_radius(r.bl, b->w_l, b->w_b),
                          .corner = RenderCorner_BottomLeft,
                      });
    add_border_corner(req, style,
                      &(BorderCorner) {
                          .x = right - r.br,
                          .y = bottom - r.br,
                          .outer_radius = r.br,
                          .inner_radius = border_inner_radius(r.br, b->w_r, b->w_b),
                          .corner = RenderCorner_BottomRight,
                      });
}

// b->stroke is ignored: every border is drawn solid.
static void emit_border(const SrIrRequest* req, const FlCmdBorder* b) {
    if (!rect_aabb_is_finite(b->rect)) {
        return;
    }
    if (!border_widths_valid(b) || border_has_no_width(b)) {
        return;
    }

    BorderStyle style = { .color = sr_color_straight(b->color, req->global_alpha), .base_mask = RenderMask_DrawQuad };
    if (sr_fold_global_alpha(b->color.a, req->global_alpha) < 255) {
        style.base_mask |= RenderMask_BlendWithBackground;
    }

    float x = b->rect.x;
    float y = b->rect.y;
    float width = b->rect.w;
    float height = b->rect.h;

    // Clamp corner radii to half of element dimensions.
    float max_radius = fminf(width, height) * 0.5f;
    float r_tl = sr_clamp_radius(b->radius.tl, max_radius);
    float r_tr = sr_clamp_radius(b->radius.tr, max_radius);
    float r_bl = sr_clamp_radius(b->radius.bl, max_radius);
    float r_br = sr_clamp_radius(b->radius.br, max_radius);
    add_border_corners(req, &style, b, (FlCornerRadius) { r_tl, r_tr, r_bl, r_br });

    add_border_edge(req, &style, &(BorderEdge) { .x0 = x + r_tl, .y0 = y, .x1 = x + width - r_tr, .y1 = y + b->w_t });
    add_border_edge(
        req, &style,
        &(BorderEdge) { .x0 = x + r_bl, .y0 = y + height - b->w_b, .x1 = x + width - r_br, .y1 = y + height });
    add_border_edge(req, &style, &(BorderEdge) { .x0 = x, .y0 = y + r_tl, .x1 = x + b->w_l, .y1 = y + height - r_bl });
    add_border_edge(
        req, &style,
        &(BorderEdge) { .x0 = x + width - b->w_r, .y0 = y + r_tr, .x1 = x + width, .y1 = y + height - r_br });
}

// TextRun: look up each pre-positioned glyph by its index in the run's font and emit it.

static void emit_text_run(const SrIrRequest* req, const FlCmdTextRun* tr, size_t body_size) {
    if (req->glyph_cache == nullptr) {
        return;
    }
    size_t max_glyphs = (body_size - sizeof(FlCmdTextRun)) / sizeof(FlGlyph);
    if ((size_t)tr->glyph_count > max_glyphs) {
        return;
    }
    const FlGlyph* glyphs = (const FlGlyph*)(tr + 1);
    u8x16 color = sr_color_premul(tr->color, req->global_alpha);
    // Glyphs are blitted 1:1, so only run->scale == 1.0 is honored. The run's size is a quarter-px key, rounded
    // to whole pixels for rasterization.
    u16 size_px = font_cache_q4_to_whole_px(tr->size);
    for (u32 i = 0; i < tr->glyph_count; ++i) {
        const Glyph* glyph = sw_glyph_cache_get(req->glyph_cache, tr->font, size_px, glyphs[i].glyph_index);
        sr_emit_glyph(req->commands_arena, glyph, (GlyphPen) { .cursor_x = glyphs[i].x, .baseline_y = glyphs[i].y },
                      (GlyphStyle) { .text_color = color, .global_alpha = req->global_alpha });
    }
}

// Image: color mode (static handle or dynamic RGBA buffer) and alpha-coverage mode (bitmap glyphs / alpha-only
// dynamic images). Source resolution and format conversion happen here, never in the IR.

static bool image_dst_valid(FlRect dst) {
    if (!isfinite(dst.x) || !isfinite(dst.y) || !isfinite(dst.w) || !isfinite(dst.h)) {
        return false;
    }
    return dst.w >= 1.0f && dst.h > 0.0f && dst.w <= 32768.0f && dst.h <= 32768.0f;
}

static bool resolve_dynamic_stride(const FlCmdImage* im, u32 bpp, u32* out_stride) {
    if (im->source.kind != FlImageKind_Dynamic || im->source.dynamic.pixels == nullptr) {
        return false;
    }
    u32 w = im->source.dynamic.w;
    u32 h = im->source.dynamic.h;
    if (w == 0 || h == 0) {
        return false;
    }
    if (h > (u32)INT32_MAX) {
        return false;
    }
    u64 min_stride = (u64)w * (u64)bpp;
    if (min_stride > (u64)INT32_MAX) {
        return false;
    }
    u32 stride = im->source.dynamic.stride == 0 ? (u32)min_stride : im->source.dynamic.stride;
    if ((u64)stride < min_stride || stride > (u32)INT32_MAX / h) {
        return false;
    }
    *out_stride = stride;
    return true;
}

// Copies an alpha-coverage buffer tightly into state_arena with 8 trailing zero guard bytes.
static const u8* copy_alpha_coverage_guarded(FlArena* state_arena, const u8* src, u32 w, u32 h, u32 stride) {
    u64 total = (u64)w * (u64)h;
    if (total > (u64)INT32_MAX - 8u) {
        return nullptr;
    }
    u8* dst = arena_alloc_array(state_arena, u8, (size_t)total + 8u);
    for_count(y, h) {
        memcpy(dst + (size_t)y * w, src + (size_t)y * stride, w);
    }
    memset(dst + total, 0, 8u);
    return dst;
}

// A single-channel mask colorized by the tint, the grayscale RenderText path. The source is always a dynamic
// neutral buffer.
static void emit_alpha_coverage_image(const SrIrRequest* req, const FlCmdImage* im) {
    u32 cov_stride = 0;
    if (!resolve_dynamic_stride(im, 1u, &cov_stride)) {
        return;
    }
    u32 w = im->source.dynamic.w;
    u32 h = im->source.dynamic.h;
    const u8* guarded
        = copy_alpha_coverage_guarded(req->state_arena, (const u8*)im->source.dynamic.pixels, w, h, cov_stride);
    if (guarded == nullptr) {
        return;
    }
    RenderCommand* cmd = sr_alloc_command(req);
    cmd->mask = RenderMask_DrawQuad | RenderMask_Text;
    cmd->global_alpha = req->global_alpha;
    FlRect dst = im->dst;
    dst.w = min(dst.w, (f32)w);
    dst.h = min(dst.h, (f32)h);
    cmd->render_text.aabb = sr_rect_to_aabb(dst);
    cmd->render_text.color = sr_color_premul(im->tint, req->global_alpha);
    cmd->render_text.data_r = guarded;
    cmd->render_text.data_g = nullptr; // nullptr signals grayscale mode
    cmd->render_text.data_b = nullptr;
    cmd->render_text.stride = (int)w;
}

// Resolve a static handle to a planar ImageData the texture sampler can read. Null when the image is not ready or
// cannot be converted.
static ImageData* resolve_static_image(const SrIrRequest* req, const FlCmdImage* im) {
    ImageData* src = image_cache_get_data((ImageHandle)im->source.handle);
    if (src == nullptr || !sr_image_needs_conversion(src)) {
        return src;
    }
    // RGBA keeps its alpha plane for blending; XRGB drops the unused X byte.
    bool keep_alpha = (src->format == FlImageFormat_RGBA);
    return sr_convert_to_planar(src, keep_alpha, req->state_arena);
}

// Dynamic neutral RGBA buffer: deinterleave to 3-plane RGB.
static ImageData* resolve_dynamic_image(const SrIrRequest* req, const FlCmdImage* im) {
    u32 dyn_stride = 0;
    if (!resolve_dynamic_stride(im, 4u, &dyn_stride)) {
        return nullptr;
    }
    if ((u64)(im->source.dynamic.w + 1u) * (u64)(im->source.dynamic.h + 1u) > (u64)INT32_MAX / 4u) {
        return nullptr;
    }
    ImageData wrap = { 0 };
    wrap.data = (u8*)im->source.dynamic.pixels;
    wrap.width = (int)im->source.dynamic.w;
    wrap.height = (int)im->source.dynamic.h;
    wrap.padded_width = wrap.width;
    wrap.padded_height = wrap.height;
    wrap.stride = (int)dyn_stride;
    wrap.channels = 4;
    wrap.format = FlImageFormat_RGBA;
    return sr_convert_to_planar(&wrap, false, req->state_arena);
}

// Where the image lands: the source rectangle to sample and whether it is drawn at 1:1.
typedef struct ImagePlacement {
    bool has_src_rect;
    FlRect src_rect;
    bool same_size;
} ImagePlacement;

// False when the image has to be dropped (non-finite or out-of-bounds source rectangle).
static bool image_placement(const FlCmdImage* im, const ImageData* src, ImagePlacement* out) {
    if (!rect_is_finite(im->src)) {
        return false;
    }
    out->has_src_rect = image_src_rect(im, src, &out->src_rect);
    if (image_has_src_rect(im) && !out->has_src_rect) {
        return false;
    }

    if (out->has_src_rect) {
        // Sub-rect same-size blitting reads consecutive texels from (src.x, src.y), so require an integer
        // source rect whose size matches the rasterized destination span; fractional or resized sub-rects use
        // the clamped scaled sampler.
        float rx0 = floorf(im->dst.x + 0.5f);
        float rx1 = floorf(im->dst.x + im->dst.w + 0.5f);
        float ry0 = floorf(im->dst.y + 0.5f);
        float ry1 = floorf(im->dst.y + im->dst.h + 0.5f);
        out->same_size
            = rect_is_integer(out->src_rect) && (rx1 - rx0) == out->src_rect.w && (ry1 - ry0) == out->src_rect.h;
    } else {
        const float epsilon = 0.5f;
        bool width_matches = fabsf(im->dst.w - out->src_rect.w) < epsilon;
        bool height_matches = fabsf(im->dst.h - out->src_rect.h) < epsilon;
        out->same_size = width_matches && height_matches;
    }
    return true;
}

static void emit_image(const SrIrRequest* req, const FlCmdImage* im) {
    if (!image_dst_valid(im->dst)) {
        return;
    }
    if (im->mode == FlImageMode_AlphaCoverage) {
        emit_alpha_coverage_image(req, im);
        return;
    }

    ImageData* src = nullptr;
    if (im->source.kind == FlImageKind_Static) {
        src = resolve_static_image(req, im);
    } else if (im->source.kind == FlImageKind_Dynamic) {
        src = resolve_dynamic_image(req, im);
    }
    if (src == nullptr) {
        return;
    }

    ImagePlacement place;
    if (!image_placement(im, src, &place)) {
        return;
    }

    RenderCommand* cmd = sr_alloc_command(req);
    cmd->mask = RenderMask_DrawQuad | RenderMask_BlendWithBackground; // images always blend (may carry alpha)
    cmd->global_alpha = req->global_alpha;
    cmd->image = src;
    cmd->aabb = sr_rect_to_aabb(im->dst);
    cmd->corner_colors = sr_color_raw(im->tint); // raw tint; white = no tint
    if (place.has_src_rect) {
        cmd->image_src_x = place.src_rect.x;
        cmd->image_src_y = place.src_rect.y;
        cmd->image_src_w = place.src_rect.w;
        cmd->image_src_h = place.src_rect.h;
    }

    cmd->mask |= place.same_size ? RenderMask_TextureSameSize : RenderMask_TextureScaled;
}

static void emit_clip_push(const SrIrRequest* req, const FlCmdClipPush* clip) {
    RenderCommand* cmd = sr_alloc_command(req);
    cmd->mask = RenderMask_ClipRectBegin;
    FlRect rect = rect_aabb_is_finite(clip->rect) ? clip->rect : (FlRect) { 0.0f, 0.0f, 0.0f, 0.0f };
    cmd->aabb = sr_rect_to_aabb(rect);
}

static void emit_clip_pop(const SrIrRequest* req) {
    RenderCommand* cmd = sr_alloc_command(req);
    cmd->mask = RenderMask_ClipRectEnd;
}

static void emit_ir_command(const SrIrRequest* req, const FlCmdHeader* header, size_t body_size) {
    switch ((FlCmdKind)header->kind) {
        case FlCmd_FillRect:
            if (body_size >= sizeof(FlCmdFillRect)) {
                emit_fill_rect(req, (const FlCmdFillRect*)(header + 1));
            }
            break;
        case FlCmd_Border:
            if (body_size >= sizeof(FlCmdBorder)) {
                emit_border(req, (const FlCmdBorder*)(header + 1));
            }
            break;
        case FlCmd_TextRun:
            if (body_size >= sizeof(FlCmdTextRun)) {
                emit_text_run(req, (const FlCmdTextRun*)(header + 1), body_size);
            }
            break;
        case FlCmd_Image:
            if (body_size >= sizeof(FlCmdImage)) {
                emit_image(req, (const FlCmdImage*)(header + 1));
            }
            break;
        case FlCmd_ClipPush:
            if (body_size >= sizeof(FlCmdClipPush)) {
                emit_clip_push(req, (const FlCmdClipPush*)(header + 1));
            }
            break;
        case FlCmd_ClipPop:
            emit_clip_pop(req);
            break;
        default:
            break; // optional-tier kinds: a SW backend may ignore them
    }
}

// Returns the exact unpadded byte size of a core-tier record when it fits in remaining, or 0 for optional-tier
// or malformed records.
static size_t ir_core_unpadded_size(const FlCmdHeader* header, size_t remaining) {
    size_t effect_bytes = (header->flags & FL_HAS_EFFECT) != 0 ? sizeof(FlEffect) : 0u;
    switch ((FlCmdKind)header->kind) {
        case FlCmd_FillRect:
            return sizeof(FlCmdHeader) + sizeof(FlCmdFillRect) + effect_bytes;
        case FlCmd_Border:
            return sizeof(FlCmdHeader) + sizeof(FlCmdBorder) + effect_bytes;
        case FlCmd_Image:
            return sizeof(FlCmdHeader) + sizeof(FlCmdImage) + effect_bytes;
        case FlCmd_ClipPush:
            return sizeof(FlCmdHeader) + sizeof(FlCmdClipPush) + effect_bytes;
        case FlCmd_ClipPop:
            return sizeof(FlCmdHeader) + effect_bytes;
        case FlCmd_TextRun: {
            size_t base = sizeof(FlCmdHeader) + sizeof(FlCmdTextRun);
            if (remaining < base) {
                return 0u;
            }
            const FlCmdTextRun* tr = (const FlCmdTextRun*)(header + 1);
            if ((size_t)tr->glyph_count > (remaining - base) / sizeof(FlGlyph)) {
                return 0u;
            }
            return base + (size_t)tr->glyph_count * sizeof(FlGlyph) + effect_bytes;
        }
        default:
            return 0u;
    }
}

static bool ir_tail_pad_valid(const FlCmdHeader* header, size_t remaining) {
    if ((size_t)header->byte_size - remaining >= 8u) {
        return false;
    }
    size_t unpadded = ir_core_unpadded_size(header, remaining);
    if (unpadded == 0u) {
        return header->kind > FlCmd_ClipPop;
    }
    return remaining == unpadded && header->byte_size == ((unpadded + 7u) & ~7u);
}

bool sr_ir_next_record(const u8* p, const u8* end, size_t* out_body_size, size_t* out_step) {
    if (((uintptr_t)p & 7u) != 0) {
        return false;
    }
    size_t remaining = (size_t)(end - p);
    if (remaining < sizeof(FlCmdHeader)) {
        return false;
    }
    const FlCmdHeader* header = (const FlCmdHeader*)p;
    if (header->byte_size < sizeof(FlCmdHeader) || (header->byte_size & 7u) != 0) {
        return false;
    }
    // Accept up to 7 bytes of unallocated 8-byte alignment tail on the final record.
    if (header->byte_size > remaining) {
        if (!ir_tail_pad_valid(header, remaining)) {
            return false;
        }
        *out_body_size = remaining - sizeof(FlCmdHeader);
        *out_step = remaining;
        return true;
    }
    *out_body_size = (size_t)header->byte_size - sizeof(FlCmdHeader);
    *out_step = (size_t)header->byte_size;
    return true;
}

UiRenderCommandsArray sr_ir_to_render_commands(const SrIrRequest* req) {
    perf_scope_function();

    FlArena* commands_arena = req->commands_arena;

    // Align first: arena_pos_type returns an aligned position that may be past the current one, which would
    // trip arena_count's bounds assertion.
    fl_arena_align(commands_arena, _Alignof(RenderCommand));
    RenderCommand* start = arena_pos_type(commands_arena, RenderCommand);

    if (req->ir_commands == nullptr || req->ir_bytes == 0) {
        return (UiRenderCommandsArray) { .commands = start, .count = 0 };
    }

    const u8* p = (const u8*)req->ir_commands;
    const u8* end = p + req->ir_bytes;
    size_t body_size = 0;
    size_t step = 0;
    while (p < end && sr_ir_next_record(p, end, &body_size, &step)) {
        emit_ir_command(req, (const FlCmdHeader*)p, body_size);
        p += step;
    }

    int count = arena_count(commands_arena, start, RenderCommand);

    for_count(i, count) {
        sr_command_setup(req->state_arena, &start[i]);
    }

    return (UiRenderCommandsArray) { .commands = start, .count = count };
}
