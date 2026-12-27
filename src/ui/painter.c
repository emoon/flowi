// Each painter call draws inside the open layout element's immediate-mode scope: it records the
// neutral render-command IR (ui/render_ir.h) into that element's paint span in the painter's own per-frame
// arena. The first call in a scope lazily attaches the span to the element's Clay CUSTOM marker;
// fl_clay_to_render_ir then splices the span into the frame IR at the element's z.
//
// Colors are raw, geometry is intent, and resources are referenced by handle/buffer; the backend bakes all of
// that on ingest.
//
// All public coordinates use element-local logical (authoring) space and are scaled to actual pixels here, at
// emit time, so span records are in pixel space (the same space Clay output lands in); the splice adds the
// element's resolved rect origin.

#include "painter.h"

#include <core/arena.h>
#include <core/math.h>
#include <flowi/ui/painter.h>
#include "font_cache.h"
#include "image/image.h"
#include "image/image_registry.h"
#include "pixel_snap.h"
#include "render_ir.h"
#include "render_ir_build.h"
#include "text_spans.h"
#include "ui_private.h"

#include <math.h>

// Maximum nesting of painting scopes (one per open layout element on the path to the painter call). Deeper
// nesting still balances (push/pop track true depth) but does not record.

#define PAINTER_MAX_SCOPE_DEPTH 64

// Arena reserved size for painter IR (virtual address space, commits on demand)
#define PAINTER_ARENA_INITIAL_SIZE (1024 * 1024 * 1024)

typedef struct PaintScope {
    void** custom_slot; // &element->config.custom.customData; the span pointer is written here on first paint
    FlPaintSpan* span;  // nullptr until the first painter call in this scope
    FlEffect effect;    // this scope's current effect; zeroed (kind None) = none. Dies with the scope.
} PaintScope;

struct Painter {
    FlArena* arena;       // Painter's own arena, reset each frame; holds the element-local IR byte stream
    FlArena* state_arena; // Per-frame state: transient glyph layout and span/segment bookkeeping
    FlFontCache* font_cache;
    float ui_scale;   // Absolute vertical scale; set by the app via ui_set_scale
    float ui_scale_x; // Absolute horizontal scale: ui_scale * pixel_aspect
    float text_scale;
    float pixel_aspect;

    PaintScope scope_stack[PAINTER_MAX_SCOPE_DEPTH];
    u32 scope_depth;
};

static inline float scale(const Painter* p, float v) {
    return v * p->ui_scale;
}

static inline float scale_x(const Painter* p, float v) {
    return v * p->ui_scale_x;
}

static inline float scale_radius(const Painter* p, float r) {
    return r * min(p->ui_scale_x, p->ui_scale);
}

Painter* painter_create(FlArena* persistent_arena) {
    Painter* p = arena_alloc_zero(persistent_arena, Painter);
    p->arena = arena_new(.reserved_size = PAINTER_ARENA_INITIAL_SIZE);
    p->ui_scale = 1.0f;
    p->ui_scale_x = 1.0f;
    p->text_scale = 1.0f;
    p->pixel_aspect = 1.0f;
    return p;
}

void painter_destroy(Painter* p) {
    fl_arena_destroy(p->arena);
    p->arena = nullptr;
}

void painter_set_scale(Painter* p, float ui_scale, float text_scale, float pixel_aspect) {
    p->ui_scale = ui_scale_or_one(ui_scale);
    p->pixel_aspect = ui_scale_or_one(pixel_aspect);
    float scale_x = p->ui_scale * p->pixel_aspect;
    if (!isfinite(scale_x) || !(scale_x > 0.0f)) {
        p->pixel_aspect = 1.0f;
        scale_x = p->ui_scale;
    }
    p->ui_scale_x = scale_x;
    p->text_scale = ui_scale_or_one(text_scale);
}

void painter_begin_frame(Painter* p, PainterFrame frame) {
    // Spans from the previous frame are dropped with the arena.
    fl_arena_rewind(p->arena);

    p->font_cache = frame.font_cache;
    painter_set_scale(p, frame.ui_scale, frame.text_scale, frame.pixel_aspect);
    p->state_arena = frame.state_arena;
    p->scope_depth = 0;
}

// Painting scopes. push/pop bracket each layout element; record* funnels every primitive into the innermost
// scope's span, lazily creating it (and attaching the CUSTOM marker) on first use.

void painter_scope_push(Painter* p, void** custom_slot) {
    if (p->scope_depth < PAINTER_MAX_SCOPE_DEPTH) {
        // Zeroed effect: a scope starts with none, so an outer element's effect never reaches this one.
        p->scope_stack[p->scope_depth] = (PaintScope) { .custom_slot = custom_slot, .span = nullptr };
    }
    p->scope_depth++; // count past the cap so pop stays balanced; over-cap scopes do not record
}

void painter_scope_pop(Painter* p) {
    if (p->scope_depth > 0) {
        p->scope_depth--;
    }
}

u32 painter_scope_depth(const Painter* p) {
    return p->scope_depth;
}

// Effect state. It lives in the innermost scope's slot, so it dies when that element's scope pops (and with
// every scope at begin_frame) and reaches no sibling, child, or later frame.

// The innermost scope, or nullptr when none is open or nesting is past the cap (such scopes do not record).
static const PaintScope* painter_top_scope(const Painter* p) {
    if (p->scope_depth == 0 || p->scope_depth > PAINTER_MAX_SCOPE_DEPTH) {
        return nullptr;
    }
    return &p->scope_stack[p->scope_depth - 1];
}

// The same scope for the callers that write to it; the slot lives in the non-const painter.
static PaintScope* painter_top_scope_mut(Painter* p) {
    return (PaintScope*)painter_top_scope(p);
}

void fl_painter_set_effect(FlEffect effect) {
    PaintScope* scope = painter_top_scope_mut(g_ui_ctx->painter);
    if (scope != nullptr) {
        scope->effect = effect;
    }
}

// The effect the next primitive carries, or nullptr when there is none (the builders take nullptr for "no effect").
static const FlEffect* painter_current_effect(const Painter* p) {
    const PaintScope* scope = painter_top_scope(p);
    if (scope == nullptr || scope->effect.kind == FlEffectKind_None) {
        return nullptr;
    }
    return &scope->effect;
}

// The innermost scope's span, lazily created and attached to its element's CUSTOM marker. Returns nullptr when
// there is no recordable scope (none open, or nesting past the cap), in which case the primitive no-ops.
static FlPaintSpan* painter_active_span(Painter* p) {
    PaintScope* s = painter_top_scope_mut(p);
    if (s == nullptr) {
        return nullptr;
    }
    if (s->span == nullptr) {
        s->span = arena_alloc_zero(p->state_arena, FlPaintSpan);
        if (s->custom_slot != nullptr) {
            *s->custom_slot = s->span; // attach the marker exactly once, on first paint
        }
    }
    return s->span;
}

// Begin recording one primitive: returns the active span (nullptr means skip the primitive)
// and 8-aligns the arena so the upcoming record starts exactly at *out_start (the byte_size walk requires
// record-aligned starts).
static FlPaintSpan* painter_record_begin(Painter* p, void** out_start) {
    FlPaintSpan* span = painter_active_span(p);
    if (span == nullptr) {
        return nullptr;
    }
    fl_arena_align(p->arena, 8);
    *out_start = fl_arena_current_pos(p->arena);
    return span;
}

// Finish recording: register [start, current) with the span, coalescing with the previous segment when the new
// record is contiguous.
static void painter_record_end(Painter* p, FlPaintSpan* span, void* start) {
    // A record's actual allocation can be a few bytes short of its 8-rounded byte_size, so align to 8 here to
    // span whole records, matching the byte_size walk the splice uses.
    fl_arena_align(p->arena, 8);
    u8* end = (u8*)fl_arena_current_pos(p->arena);
    u32 size = (u32)(end - (u8*)start);
    if (size == 0) {
        return;
    }
    if (span->last != nullptr && (const u8*)span->last->ir + span->last->size == (const u8*)start) {
        span->last->size += size;
        return;
    }
    FlPaintSegment* seg = arena_alloc(p->state_arena, FlPaintSegment);
    seg->ir = start;
    seg->size = size;
    seg->next = nullptr;
    if (span->last != nullptr) {
        span->last->next = seg;
    } else {
        span->first = seg;
    }
    span->last = seg;
}

// Text drawing. Glyphs are laid out here via the shared font cache and emitted as a positioned text run; the
// backend re-resolves each glyph id and rasterizes it.

void fl_painter_text(float x, float y, FlString text, FlFontId font, FlColor color) {
    FlUiCtx* self = g_ui_ctx;
    Painter* p = self->painter;
    if (string_is_empty(text) || p->font_cache == nullptr) {
        return;
    }
    font = ui_resolve_font_id(self, font);

    // A font handle carries its authored size, so the type scale is multiplied in here with the same
    // 8px downscale floor and safe u16 saturation used by laid-out text.
    u16 font_size = ui_scale_font_px(font_cache_get_size(p->font_cache, font), p->text_scale);

    GlyphList glyph_list = font_cache_get_glyph_list(p->font_cache, font, font_size);
    if (glyph_list.count == 0) {
        return;
    }

    void* start;
    FlPaintSpan* span = painter_record_begin(p, &start);
    if (span == nullptr) {
        return;
    }

    float cursor_x = scale_x(p, x);
    float baseline_y = scale(p, y) + (float)glyph_list.ascender / 64.0f;

    // 1:1 scale: the painter draws at the reference-scaled size directly, no separate display zoom.
    ir_text_layout(p->arena, p->font_cache, font, font_cache_whole_px_to_q4(font_size), 1.0f, color, text, cursor_x,
                   baseline_y, 0.0f);
    painter_record_end(p, span, start);
}

// Styled text: the fractional-size (quarter-px quantized) painter draw. Shares the size quantizer, glyph
// positions, and the n−1 letter-spacing rule with font_cache_measure_text, so a measured run matches what gets
// drawn. Positions carry ui_scale (chrome); the size and spacing carry text_scale (type).

// One styled line ready to draw: shaped (tabs laid out) with its pen origin and baseline in pixels.
typedef struct StyledLine {
    FlShapedRun shaped;
    TextRunStyle style;
    TextPlacement at;
    float line_height;
} StyledLine;

// Resolves the size, shapes the line and places it, or returns false when there is nothing to draw: no text, no
// font cache, or a font that is still loading or failed. The font check is the metrics gate every measurement entry
// point applies, so a frame never lands where measure reports real metrics but the draw is skipped.
static bool painter_prepare_line(const Painter* p, float x, float y, FlString text, FlTextStyle style,
                                 StyledLine* out) {
    if (string_is_empty(text) || p->font_cache == nullptr) {
        return false;
    }
    if (!font_cache_metrics_ready(p->font_cache, style.font_id)) {
        return false;
    }

    // 0 = the font's default size, resolved inside the font layer. style.font_size is authored, so the type
    // scale is multiplied in there too; everything below works in the resulting physical size.
    float size_px = font_cache_resolve_size_px(p->font_cache, style.font_id, style.font_size, p->text_scale);
    u16 size_q4 = font_cache_quantize_size_q4(size_px);
    if (size_q4 == 0) {
        return false;
    }

    // Top-left anchored like painter_text: the baseline sits one ascent below y, at the styled size. Letter spacing
    // is authored px; it scales with text_scale * pixel_aspect.
    FlFontMetrics vm = font_cache_get_font_vmetrics(p->font_cache, style.font_id, size_px);
    *out = (StyledLine) {
        .shaped = font_cache_shape_line(p->font_cache, style.font_id, size_q4, (TabbedLine) { text, style.tab_width }),
        .style = { .font = style.font_id, .size_q4 = size_q4, .scale = 1.0f },
        .at = { .cursor_x = scale_x(p, x),
                .baseline_y = scale(p, y) + vm.ascent,
                .letter_spacing = ui_scale_letter_spacing(style.letter_spacing, p->text_scale, p->pixel_aspect) },
        .line_height = vm.line_height,
    };
    return true;
}

void fl_painter_text_styled(float x, float y, FlString text, FlTextStyle style, FlColor color) {
    FlUiCtx* self = g_ui_ctx;
    Painter* p = self->painter;
    style.font_id = ui_resolve_font_id(self, style.font_id);
    StyledLine line;
    if (!painter_prepare_line(p, x, y, text, style, &line)) {
        return;
    }
    void* start;
    FlPaintSpan* span = painter_record_begin(p, &start);
    if (span == nullptr) {
        return;
    }
    line.style.color = color;
    ir_text_layout_shaped(p->arena, line.shaped, line.style, line.at);
    painter_record_end(p, span, start);
}

// The one fill-rect record writer: logical-space geometry and radii are scaled to pixels here, so every rectangle
// entry point (single or batched) emits the same bytes. The caller owns the span bracket.
static void painter_emit_fill_rect(Painter* p, FlRect rect, const FlRectConfig* config, const FlEffect* effect) {
    // Radii are lengths, so they scale like the geometry; the backend clamps each to half the smaller
    // dimension (pill shapes).
    FlCornerRadius radius = config->radius;
    FlCornerRadius scaled = { .tl = scale_radius(p, radius.tl),
                              .tr = scale_radius(p, radius.tr),
                              .bl = scale_radius(p, radius.bl),
                              .br = scale_radius(p, radius.br) };
    FlRect scaled_rect
        = { .x = scale_x(p, rect.x), .y = scale(p, rect.y), .w = scale_x(p, rect.w), .h = scale(p, rect.h) };
    ir_fill_rect(p->arena, scaled_rect, scaled, config->corner, effect);
}

void fl_painter_rect_styled(float x, float y, float w, float h, FlRectConfig config) {
    Painter* p = g_ui_ctx->painter;
    void* start;
    FlPaintSpan* span = painter_record_begin(p, &start);
    if (span == nullptr) {
        return;
    }
    painter_emit_fill_rect(p, (FlRect) { .x = x, .y = y, .w = w, .h = h }, &config, painter_current_effect(p));
    painter_record_end(p, span, start);
}

void fl_painter_rect(float x, float y, float w, float h, FlColor color) {
    fl_painter_rect_styled(x, y, w, h, (FlRectConfig) { .corner = { color, color, color, color } });
}

void fl_painter_rects(const FlColoredRect* rects, uint32_t rects_size) {
    if (rects == nullptr || rects_size == 0) {
        return;
    }
    Painter* p = g_ui_ctx->painter;
    void* start;
    FlPaintSpan* span = painter_record_begin(p, &start);
    if (span == nullptr) {
        return;
    }
    const FlEffect* effect = painter_current_effect(p);
    for (u32 i = 0; i < rects_size; i++) {
        const FlColoredRect* r = &rects[i];
        const FlRectConfig config = { .corner = { r->color, r->color, r->color, r->color } };
        painter_emit_fill_rect(p, (FlRect) { .x = r->x, .y = r->y, .w = r->w, .h = r->h }, &config, effect);
    }
    painter_record_end(p, span, start);
}

// The fill behind one span: from where its first glyph starts to where the next span starts, over the full line
// height. Letter spacing is counted up to the glyph that ends the slice, with none after the last glyph of the line.
static void painter_emit_span_fill(Painter* p, const StyledLine* line, const TextSpanSlice* slice, float y) {
    const u32 last = line->shaped.count - 1;
    const float inv_x = 1.0f / p->ui_scale_x;
    const float inv_y = 1.0f / p->ui_scale;
    const float spacing = line->at.letter_spacing;
    const float left = (float)slice->x_start / 64.0f + (float)slice->first_glyph * spacing;
    const float right
        = (float)slice->x_end / 64.0f
          + (float)(slice->first_glyph + slice->glyph_count < last ? slice->first_glyph + slice->glyph_count : last)
                * spacing;
    const FlRect rect = {
        .x = (line->at.cursor_x + left) * inv_x, .y = y, .w = (right - left) * inv_x, .h = line->line_height * inv_y
    };
    const FlRectConfig config = { .corner = { slice->bg, slice->bg, slice->bg, slice->bg } };
    painter_emit_fill_rect(p, rect, &config, painter_current_effect(p));
}

static void painter_emit_span_text(Painter* p, const StyledLine* line, const TextSpanSlice* slice) {
    const FlShapedRun part = { .glyphs = line->shaped.glyphs + slice->first_glyph,
                               .count = slice->glyph_count,
                               .width = slice->x_end - slice->x_start };
    TextRunStyle style = line->style;
    style.color = slice->color;
    TextPlacement at = line->at;
    at.first_index = slice->first_glyph;
    ir_text_layout_shaped(p->arena, part, style, at);
}

void fl_painter_text_spans(float x, float y, FlString text, FlTextStyle style, const FlTextSpan* spans,
                           uint32_t spans_size) {
    FlUiCtx* self = g_ui_ctx;
    Painter* p = self->painter;
    style.font_id = ui_resolve_font_id(self, style.font_id);
    StyledLine line;
    if (!painter_prepare_line(p, x, y, text, style, &line)) {
        return;
    }
    const u32 span_count = spans != nullptr ? spans_size : 0;
    const TextSpanSlices slices
        = text_span_slices(p->state_arena, (SpannedLine) { text, line.shaped }, spans, span_count);
    void* start;
    FlPaintSpan* span = painter_record_begin(p, &start);
    if (span == nullptr) {
        return;
    }
    for_count(i, slices.count) {
        if (slices.slices[i].bg.a != 0) {
            painter_emit_span_fill(p, &line, &slices.slices[i], y);
        }
    }
    for_count(i, slices.count) {
        painter_emit_span_text(p, &line, &slices.slices[i]);
    }
    painter_record_end(p, span, start);
}

void fl_painter_rect_rounded(float x, float y, float w, float h, float radius, FlColor color) {
    fl_painter_rect_styled(
        x, y, w, h,
        (FlRectConfig) { .radius = { radius, radius, radius, radius }, .corner = { color, color, color, color } });
}

// A dash pattern is a pair of lengths along the stroke, so it scales like the geometry.
static FlStrokeStyle painter_scale_dash(const Painter* p, FlStrokeStyle dash) {
    return (FlStrokeStyle) { .dash_len = scale(p, dash.dash_len), .gap_len = scale(p, dash.gap_len) };
}

static void record_rect_stroke(Painter* p, FlRect rect, float radius, FlStroke stroke) {
    // The band cannot be wider than half the rect; past that the outline is the filled rect. Clamping here
    // keeps every backend inside the rect, whatever it does with an over-wide band itself.
    const float width = min(stroke.width, min(rect.w, rect.h) * 0.5f);
    if (!(width > 0.0f)) {
        return; // also rejects an empty or negative rect, and a NaN width
    }
    void* start;
    FlPaintSpan* span = painter_record_begin(p, &start);
    if (span == nullptr) {
        return;
    }
    const float r = scale_radius(p, radius);
    const float wx = scale_x(p, width);
    const float wy = scale(p, width);
    const FlCmdBorder band = {
        .rect = { .x = scale_x(p, rect.x), .y = scale(p, rect.y), .w = scale_x(p, rect.w), .h = scale(p, rect.h) },
        .w_l = wx,
        .w_r = wx,
        .w_t = wy,
        .w_b = wy,
        .radius = { .tl = r, .tr = r, .bl = r, .br = r },
        .color = stroke.color,
        .stroke = painter_scale_dash(p, stroke.dash),
    };
    ir_border_cmd(p->arena, &band, painter_current_effect(p));
    painter_record_end(p, span, start);
}

void fl_painter_rect_stroke(float x, float y, float w, float h, FlStroke stroke) {
    record_rect_stroke(g_ui_ctx->painter, (FlRect) { .x = x, .y = y, .w = w, .h = h }, 0.0f, stroke);
}

void fl_painter_rect_rounded_stroke(float x, float y, float w, float h, float radius, FlStroke stroke) {
    record_rect_stroke(g_ui_ctx->painter, (FlRect) { .x = x, .y = y, .w = w, .h = h }, radius, stroke);
}

void fl_painter_gradient_rect(float x, float y, float w, float h, FlCornerColors colors) {
    // The IR's gradient is a fill rect with per-corner colors, ordered TL, TR, BL, BR.
    fl_painter_rect_styled(
        x, y, w, h,
        (FlRectConfig) { .corner = { colors.top_left, colors.top_right, colors.bottom_left, colors.bottom_right } });
}

// 1px lines (separators, grid, rulers). One logical pixel thick, scaled and snapped to a whole device pixel
// (never thinner than 1) here; the line's position is snapped later at the splice, where the absolute device
// coordinate (element origin + scaled local) is known. Emitted as a core fill rect tagged FL_SNAP_DEVICE_PX.

static inline float device_hairline(float ui_scale) {
    float t = roundf(ui_scale); // ui_scale is always > 0
    return t < 1.0f ? 1.0f : t;
}

// Records one snapped fill rect given in pixel space.
static void painter_record_snapped_rect(Painter* p, FlRect rect, FlColor color) {
    void* start;
    FlPaintSpan* span = painter_record_begin(p, &start);
    if (span == nullptr) {
        return;
    }
    ir_fill_rect_snapped(p->arena, rect, color, painter_current_effect(p));
    painter_record_end(p, span, start);
}

void fl_painter_hline(float x, float y, float length, FlColor color) {
    Painter* p = g_ui_ctx->painter;
    painter_record_snapped_rect(
        p,
        (FlRect) { .x = scale_x(p, x), .y = scale(p, y), .w = scale_x(p, length), .h = device_hairline(p->ui_scale) },
        color);
}

void fl_painter_vline(float x, float y, float length, FlColor color) {
    Painter* p = g_ui_ctx->painter;
    painter_record_snapped_rect(
        p,
        (FlRect) { .x = scale_x(p, x), .y = scale(p, y), .w = device_hairline(p->ui_scale_x), .h = scale(p, length) },
        color);
}

// A logical length scaled to pixels, or the fallback pixel length when it is not positive.
static float painter_extent_x_or(const Painter* p, float length, float fallback_px) {
    return length > 0.0f ? scale_x(p, length) : fallback_px * p->pixel_aspect;
}

static float painter_extent_or(const Painter* p, float length, float fallback_px) {
    return length > 0.0f ? scale(p, length) : fallback_px;
}

bool fl_painter_image(FlPainterImage draw) {
    Painter* p = g_ui_ctx->painter;

    // Readiness and native size come from the core image registry: ready == the active backend
    // realized the handle.
    int native_w = 0;
    int native_h = 0;
    if (!image_registry_is_ready((ImageHandle)draw.image, &native_w, &native_h)) {
        return false;
    }

    void* start;
    FlPaintSpan* span = painter_record_begin(p, &start);
    if (span == nullptr) {
        return false;
    }

    // A non-positive dimension falls back to the image's native pixel size.
    FlRect dst = { .x = scale_x(p, draw.x),
                   .y = scale(p, draw.y),
                   .w = painter_extent_x_or(p, draw.w, (float)native_w),
                   .h = painter_extent_or(p, draw.h, (float)native_h) };

    FlImageSource source = { .kind = FlImageKind_Static };
    source.handle = draw.image;
    ir_image(p->arena, source, FlImageMode_Color, dst, (FlRect) { 0 }, draw.color, draw.filter,
             painter_current_effect(p));
    painter_record_end(p, span, start);
    return true;
}

static bool clamp_source_rect(FlRect want, float img_w, float img_h, FlRect* out) {
    float x0 = clamp(want.x, 0.0f, img_w);
    float y0 = clamp(want.y, 0.0f, img_h);
    float x1 = clamp(want.x + want.w, x0, img_w);
    float y1 = clamp(want.y + want.h, y0, img_h);
    *out = (FlRect) { .x = x0, .y = y0, .w = x1 - x0, .h = y1 - y0 };
    return out->w > 0.0f && out->h > 0.0f;
}

// The part of the requested source rect that lies inside a ready image, in image pixels. False when the image
// is not ready or nothing of the rect is left.
static bool painter_ready_source(FlImageHandle image, FlRect want, FlRect* out) {
    int native_w = 0;
    int native_h = 0;
    if (!image_registry_is_ready((ImageHandle)image, &native_w, &native_h)) {
        return false;
    }
    return clamp_source_rect(want, (float)native_w, (float)native_h, out);
}

bool fl_painter_image_sub(FlImageSub sub) {
    if (sub.sw <= 0.0f || sub.sh <= 0.0f) {
        return false;
    }

    FlRect src;
    if (!painter_ready_source(sub.image, (FlRect) { .x = sub.sx, .y = sub.sy, .w = sub.sw, .h = sub.sh }, &src)) {
        return false;
    }

    Painter* p = g_ui_ctx->painter;
    FlRect dst = { .x = scale_x(p, sub.dx),
                   .y = scale(p, sub.dy),
                   .w = painter_extent_x_or(p, sub.dw, src.w),
                   .h = painter_extent_or(p, sub.dh, src.h) };
    if (dst.w <= 0.0f || dst.h <= 0.0f) {
        return false;
    }

    void* start;
    FlPaintSpan* span = painter_record_begin(p, &start);
    if (span == nullptr) {
        return false;
    }

    FlImageSource source = { .kind = FlImageKind_Static };
    source.handle = sub.image;
    ir_image(p->arena, source, FlImageMode_Color, dst, src, sub.color, sub.filter, painter_current_effect(p));
    painter_record_end(p, span, start);
    return true;
}

static bool rect_fields_finite(float x, float y, float w, float h) {
    return isfinite(x) && isfinite(y) && isfinite(w) && isfinite(h);
}

static bool dynamic_image_stride_valid(const FlDynamicImage* image) {
    if (image->width <= 0 || image->height <= 0) {
        return false;
    }
    if (image->user_stride < 0) {
        return false;
    }
    u64 bpp = image->is_alpha_only ? 1u : 4u;
    u64 min_stride = (u64)image->width * bpp;
    if (min_stride > (u64)INT32_MAX) {
        return false;
    }
    return image->user_stride == 0 || (u64)image->user_stride >= min_stride;
}

static bool dynamic_image_drawable(const FlPainterDynamicImage* draw) {
    const FlDynamicImage* image = draw->image;
    if (image == nullptr || image->user_buffer == nullptr) {
        return false;
    }
    if (!rect_fields_finite(draw->x, draw->y, draw->w, draw->h)) {
        return false;
    }
    if (!rect_fields_finite(draw->src_rect.x, draw->src_rect.y, draw->src_rect.w, draw->src_rect.h)) {
        return false;
    }
    return dynamic_image_stride_valid(image);
}

static bool dynamic_image_resolve_rects(const Painter* p, const FlPainterDynamicImage* draw, FlRect* out_src,
                                        FlRect* out_dst) {
    const FlDynamicImage* image = draw->image;
    FlRect src = { 0 };
    float fallback_w = (float)image->width;
    float fallback_h = (float)image->height;
    if (draw->src_rect.w > 0.0f && draw->src_rect.h > 0.0f) {
        FlRect want = { .x = draw->src_rect.x, .y = draw->src_rect.y, .w = draw->src_rect.w, .h = draw->src_rect.h };
        if (!clamp_source_rect(want, fallback_w, fallback_h, &src)) {
            return false;
        }
        fallback_w = src.w;
        fallback_h = src.h;
    }

    FlRect dst = { .x = scale_x(p, draw->x),
                   .y = scale(p, draw->y),
                   .w = painter_extent_x_or(p, draw->w, fallback_w),
                   .h = painter_extent_or(p, draw->h, fallback_h) };
    if (!rect_fields_finite(dst.x, dst.y, dst.w, dst.h)) {
        return false;
    }

    *out_src = src;
    *out_dst = dst;
    return true;
}

static void record_dynamic_image(Painter* p, FlPainterDynamicImage draw) {
    if (!dynamic_image_drawable(&draw)) {
        return;
    }

    FlRect src;
    FlRect dst;
    if (!dynamic_image_resolve_rects(p, &draw, &src, &dst)) {
        return;
    }

    void* start;
    FlPaintSpan* span = painter_record_begin(p, &start);
    if (span == nullptr) {
        return;
    }

    const FlDynamicImage* image = draw.image;
    FlImageSource source = { .kind = FlImageKind_Dynamic };
    source.dynamic.pixels = image->user_buffer;
    source.dynamic.w = (u32)image->width;
    source.dynamic.h = (u32)image->height;
    source.dynamic.stride = (u32)image->user_stride;
    source.dynamic.alpha_only = image->is_alpha_only;

    FlImageMode mode = image->is_alpha_only ? FlImageMode_AlphaCoverage : FlImageMode_Color;
    FlCmdHeader* header
        = ir_image(p->arena, source, mode, dst, src, draw.color, draw.filter, painter_current_effect(p));
    if (draw.fill_container) {
        header->flags |= FL_IMAGE_FILL_ELEMENT;
    }
    painter_record_end(p, span, start);
}

void painter_dynamic_image_alpha(Painter* p, FlPainterDynamicImage draw) {
    if (draw.image == nullptr || !draw.image->is_alpha_only) {
        return;
    }
    record_dynamic_image(p, draw);
}

void fl_painter_dynamic_image(FlPainterDynamicImage draw) {
    if (draw.image == nullptr || draw.image->is_alpha_only) {
        return;
    }
    record_dynamic_image(g_ui_ctx->painter, draw);
}

// Shape drawing (optional-tier IR). Scalar geometry is scaled up front; the trailing arrays (polyline points,
// bars) are scaled while being written directly into the record the builder reserved. Angles and per-point
// intensity are unitless and pass through unscaled.

void fl_painter_polyline(const FlPolyPoint* points, uint32_t points_size, FlPolylineStyle style) {
    if (points == nullptr || points_size == 0) {
        return;
    }
    Painter* p = g_ui_ctx->painter;
    void* start;
    FlPaintSpan* span = painter_record_begin(p, &start);
    if (span == nullptr) {
        return;
    }

    FlPolyPoint* dst = ir_polyline(p->arena, style.stroke.color, style.fill_color, scale(p, style.stroke.width),
                                   scale(p, style.baseline_y), style.flags, points_size, painter_current_effect(p));
    for (u32 i = 0; i < points_size; i++) {
        dst[i].x = scale_x(p, points[i].x);
        dst[i].y = scale(p, points[i].y);
        dst[i].intensity = points[i].intensity;
    }
    painter_record_end(p, span, start);
}

void fl_painter_line(float x0, float y0, float x1, float y1, FlStroke stroke) {
    if (x0 == x1 && y0 == y1) {
        // A zero-length segment has no direction for the backend to stroke, so draw what its two round caps
        // add up to: a dot of the stroke width.
        fl_painter_circle(x0, y0, stroke.width * 0.5f, stroke.color);
        return;
    }
    const FlPolyPoint points[2] = { { .x = x0, .y = y0, .intensity = 1.0f }, { .x = x1, .y = y1, .intensity = 1.0f } };
    fl_painter_polyline(points, 2, (FlPolylineStyle) { .stroke = stroke });
}

void fl_painter_arc(float cx, float cy, float radius, float start_angle, float sweep, FlStroke stroke) {
    Painter* p = g_ui_ctx->painter;
    void* start;
    FlPaintSpan* span = painter_record_begin(p, &start);
    if (span == nullptr) {
        return;
    }
    // Angles are unitless (radians); only the lengths scale.
    const u32 flags = stroke.cap == FlStrokeCap_Round ? FL_IR_ARC_ROUND_CAPS : 0u;
    ir_arc(p->arena, scale_x(p, cx), scale(p, cy), scale(p, radius), scale(p, stroke.width), start_angle, sweep,
           stroke.color, flags, painter_current_effect(p));
    painter_record_end(p, span, start);
}

// The fill an outline-only shape carries: fully transparent, so only the ring is drawn. The GPU backend also
// reads a transparent fill as "hollow" when it casts the shape's shadow or glow.
static const FlColor k_no_fill = { 0 };

void fl_painter_circle_bordered(float cx, float cy, float radius, FlColor color, FlStroke border) {
    Painter* p = g_ui_ctx->painter;
    void* start;
    FlPaintSpan* span = painter_record_begin(p, &start);
    if (span == nullptr) {
        return;
    }
    ir_circle_stroked(p->arena, scale_x(p, cx), scale(p, cy), scale(p, radius), color, border.color,
                      scale(p, border.width), painter_scale_dash(p, border.dash), painter_current_effect(p));
    painter_record_end(p, span, start);
}

void fl_painter_circle(float cx, float cy, float radius, FlColor color) {
    fl_painter_circle_bordered(cx, cy, radius, color, (FlStroke) { 0 });
}

void fl_painter_circle_stroke(float cx, float cy, float radius, FlStroke stroke) {
    fl_painter_circle_bordered(cx, cy, radius, k_no_fill, stroke);
}

void fl_painter_diamond_bordered(float cx, float cy, float rx, float ry, FlColor color, FlStroke border) {
    Painter* p = g_ui_ctx->painter;
    void* start;
    FlPaintSpan* span = painter_record_begin(p, &start);
    if (span == nullptr) {
        return;
    }
    ir_diamond(p->arena, scale_x(p, cx), scale(p, cy), scale_x(p, rx), scale(p, ry), color, border.color,
               scale(p, border.width), painter_current_effect(p));
    painter_record_end(p, span, start);
}

void fl_painter_diamond(float cx, float cy, float rx, float ry, FlColor color) {
    fl_painter_diamond_bordered(cx, cy, rx, ry, color, (FlStroke) { 0 });
}

void fl_painter_diamond_stroke(float cx, float cy, float rx, float ry, FlStroke stroke) {
    fl_painter_diamond_bordered(cx, cy, rx, ry, k_no_fill, stroke);
}

void fl_painter_bars(float baseline_y, const FlBar* bars, uint32_t bars_size, FlColor color) {
    if (bars == nullptr || bars_size == 0) {
        return;
    }
    Painter* p = g_ui_ctx->painter;
    void* start;
    FlPaintSpan* span = painter_record_begin(p, &start);
    if (span == nullptr) {
        return;
    }

    FlBar* dst = ir_bars(p->arena, scale(p, baseline_y), color, bars_size, painter_current_effect(p));
    for (u32 i = 0; i < bars_size; i++) {
        dst[i].x = scale_x(p, bars[i].x);
        dst[i].w = scale_x(p, bars[i].w);
        dst[i].h = scale(p, bars[i].h);
    }
    painter_record_end(p, span, start);
}
