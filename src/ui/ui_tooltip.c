#include "ui_tooltip.h"
#include <math.h>
#include "font_cache.h"
#include "layout.h"
#include "localization.h"
#include "pixel_snap.h"
#include "ui.h"
#include "ui_private.h"
#include "ui_tokens.h"

// Seconds the pointer must dwell over the anchor before an element-anchored tooltip shows.
#define UI_TOOLTIP_DEFAULT_DELAY 0.5f
// Floating offset below an element anchor's bottom-left.
#define UI_TOOLTIP_ELEMENT_OFFSET_Y 4.0f
// Floating offset from a cursor or point anchor in logical pixels.
#define UI_TOOLTIP_CURSOR_OFFSET_X 12.0f
#define UI_TOOLTIP_CURSOR_OFFSET_Y 16.0f
// Fallback dimensions in logical pixels when text measurement returns zero.
#define UI_TOOLTIP_FALLBACK_WIDTH 160.0f
#define UI_TOOLTIP_FALLBACK_HEIGHT 36.0f

typedef struct TooltipAxis {
    float cursor;
    float viewport;
    float offset;
    float size;
} TooltipAxis;

typedef struct TooltipAxisPos {
    float pos;
    bool flip;
} TooltipAxisPos;

typedef struct TooltipCardBounds {
    FlVec2 max_size;
    bool clip_x;
    bool clip_y;
} TooltipCardBounds;

static float sanitize_finite(float v) {
    return isfinite(v) ? v : 0.0f;
}

static FlVec2 sanitize_vec2(FlVec2 v) {
    return (FlVec2) { sanitize_finite(v.x), sanitize_finite(v.y) };
}

static float tooltip_clamp_axis(float raw_pos, float size, float viewport, bool flip) {
    if (viewport <= 0.0f) {
        return raw_pos;
    }
    float lo = flip ? size : 0.0f;
    float hi = flip ? viewport : viewport - size;
    return fminf(fmaxf(raw_pos, lo), hi);
}

static bool tooltip_should_flip(TooltipAxis axis) {
    bool fits_after = axis.viewport <= 0.0f || axis.cursor + axis.offset + axis.size <= axis.viewport;
    bool fits_before = axis.cursor - axis.offset - axis.size >= 0.0f;
    return !fits_after && (fits_before || axis.cursor > axis.viewport - axis.cursor);
}

static TooltipAxisPos tooltip_resolve_axis(TooltipAxis axis) {
    if (axis.viewport > 0.0f && axis.size > axis.viewport) {
        return (TooltipAxisPos) { .pos = 0.0f, .flip = false };
    }
    bool flip = tooltip_should_flip(axis);
    float raw_pos = flip ? axis.cursor - axis.offset : axis.cursor + axis.offset;
    return (TooltipAxisPos) { .pos = tooltip_clamp_axis(raw_pos, axis.size, axis.viewport, flip), .flip = flip };
}

static FlTextStyle tooltip_physical_text_style(const FlUiCtx* ctx) {
    FlFontId font_id = ctx->active_font;
    float text_scale = ctx->text_scale > 0.0f ? ctx->text_scale : 1.0f;
    u16 authored = font_cache_get_size(ctx->shared->font_cache, font_id);
    u16 phys_size = font_cache_quantize_size(ui_scale_font_px(authored, text_scale));
    return (FlTextStyle) { .font_id = font_id, .font_size = (float)phys_size };
}

static void tooltip_accumulate_line(const FlUiCtx* ctx, FlString line, FlTextStyle style, float* max_w, float* line_h) {
    FlTextMetrics m = font_cache_measure_text(ctx->shared->font_cache, line, style);
    if (isfinite(m.width)) {
        *max_w = fmaxf(*max_w, m.width);
    }
    if (isfinite(m.height)) {
        *line_h = fmaxf(*line_h, m.height);
    }
}

static FlVec2 tooltip_measure_card(const FlUiCtx* ctx, FlString text) {
    FlTextStyle style = tooltip_physical_text_style(ctx);
    float scale_y = ctx->ui_scale > 0.0f ? ctx->ui_scale : 1.0f;
    float scale_x = scale_y * ctx->pixel_aspect;
    float max_w = 0.0f;
    float line_h = 0.0f;
    u64 line_count = 1;
    u64 line_start = 0;

    for_count(i, text.length) {
        if (text.data[i] != '\n') {
            continue;
        }
        FlString line = { .data = text.data + line_start, .length = i - line_start, .is_static = 0 };
        tooltip_accumulate_line(ctx, line, style, &max_w, &line_h);
        line_count++;
        line_start = i + 1;
    }
    FlString tail = { .data = text.data + line_start, .length = text.length - line_start, .is_static = 0 };
    tooltip_accumulate_line(ctx, tail, style, &max_w, &line_h);

    float pad_x = (2.0f * (float)ui_scale_and_snap_u16((float)FlSpacing_SM, scale_x)) / scale_x;
    float pad_y = (2.0f * (float)ui_scale_and_snap_u16((float)FlSpacing_XS, scale_y)) / scale_y;
    float width = max_w > 0.0f ? (max_w / scale_x) + pad_x : UI_TOOLTIP_FALLBACK_WIDTH;
    float height = line_h > 0.0f ? ((line_h / scale_y) * (float)line_count) + pad_y : UI_TOOLTIP_FALLBACK_HEIGHT;
    return (FlVec2) { width, height };
}

static FlFloatingAttachPoint tooltip_attach_point(bool flip_x, bool flip_y) {
    static const FlFloatingAttachPoint k_table[2][2] = {
        { FlFloatingAttachPoint_LeftTop, FlFloatingAttachPoint_LeftBottom },
        { FlFloatingAttachPoint_RightTop, FlFloatingAttachPoint_RightBottom },
    };
    return k_table[flip_x ? 1 : 0][flip_y ? 1 : 0];
}

static FlLayoutSizing tooltip_fit_sizing(FlVec2 max_size) {
    FlLayoutSizingAxis w = max_size.x > 0.0f ? sizing_fit(0.0f, max_size.x) : sizing_fit();
    FlLayoutSizingAxis h = max_size.y > 0.0f ? sizing_fit(0.0f, max_size.y) : sizing_fit();
    return (FlLayoutSizing) { w, h };
}

static void tooltip_emit_card(const FlThemeColors* theme, FlString text, TooltipCardBounds bounds) {
    FlLayoutSizing sizing = tooltip_fit_sizing(bounds.max_size);
    FlLayoutClip clip = { .horizontal = bounds.clip_x, .vertical = bounds.clip_y };
    FlOverflow overflow = bounds.clip_x ? FlOverflow_Elide : FlOverflow_Clip;
    ui_layout_area(.sizing = sizing, .direction = LayoutDirection_TopToBottom,
                   .padding = fl_padding_hv(FlSpacing_SM, FlSpacing_XS), .color = theme->surface.overlay,
                   .radius = corner_radius(FlRadius_SM),
                   .border = fl_border(theme->border.default_color, FlBorderWidth_Thin), .clip = clip) {
        ui_text_styled_impl(text,
                            (FlTextConfig) { .color = theme->text.primary, .no_wrap = true, .overflow = overflow });
    }
}

static void tooltip_emit_element(FlUiCtx* ctx, FlLayoutId anchor_id, FlString text, FlTooltipConfig cfg) {
    FlElementState anchor = ui_get_element_state(anchor_id);
    if (!anchor.found || !anchor.hot) {
        return;
    }

    float delay = cfg.delay > 0.0f ? cfg.delay : UI_TOOLTIP_DEFAULT_DELAY;
    if (ctx->input_state.mouse.stationary_timer < delay) {
        return;
    }

    u32 anchor_clay_id = ui_layout_id_to_clay_id(anchor_id);
    FlLayoutId tip_id = { .name = anchor_id.name, .id = (int)anchor_clay_id };
    FlVec2 offset = sanitize_vec2(cfg.offset);
    if (offset.x == 0.0f && offset.y == 0.0f) {
        offset.y = UI_TOOLTIP_ELEMENT_OFFSET_Y;
    }
    i16 z_index = cfg.z_index != 0 ? cfg.z_index : UI_Z_OVERLAY;
    const FlThemeColors* theme = ui_get_theme_colors(ctx);

    ui_floating_area_id(tip_id, .attach_to = FlFloatingAttachTo_Element, .parent_id = anchor_clay_id,
                        .pointer_capture = FlFloatingPointerCapture_Passthrough, .z_index = z_index, .offset = offset,
                        .element_attach = FlFloatingAttachPoint_LeftTop,
                        .parent_attach = FlFloatingAttachPoint_LeftBottom) {
        tooltip_emit_card(theme, text, (TooltipCardBounds) { 0 });
    }
}

typedef struct TooltipPlacement {
    FlVec2 pos;
    FlFloatingAttachPoint attach;
    TooltipCardBounds bounds;
} TooltipPlacement;

static FlVec2 tooltip_point_offset(FlVec2 raw) {
    FlVec2 offset = sanitize_vec2(raw);
    if (offset.x == 0.0f && offset.y == 0.0f) {
        return (FlVec2) { UI_TOOLTIP_CURSOR_OFFSET_X, UI_TOOLTIP_CURSOR_OFFSET_Y };
    }
    return offset;
}

static TooltipPlacement tooltip_resolve_placement(const FlUiCtx* ctx, FlString resolved, FlTooltipConfig cfg) {
    FlVec2 anchor_pos = cfg.anchor == FlTooltipAnchor_Cursor ? ui_mouse_window_position() : cfg.point;
    anchor_pos = sanitize_vec2(anchor_pos);
    FlVec2 viewport = sanitize_vec2(ui_viewport_size());
    FlVec2 offset = tooltip_point_offset(cfg.offset);
    FlVec2 size = tooltip_measure_card(ctx, resolved);

    TooltipAxisPos x = tooltip_resolve_axis((TooltipAxis) { anchor_pos.x, viewport.x, offset.x, size.x });
    TooltipAxisPos y = tooltip_resolve_axis((TooltipAxis) { anchor_pos.y, viewport.y, offset.y, size.y });
    return (TooltipPlacement) {
        .pos = { x.pos, y.pos },
        .attach = tooltip_attach_point(x.flip, y.flip),
        .bounds = {
            .max_size = viewport,
            .clip_x = viewport.x > 0.0f && size.x > viewport.x,
            .clip_y = viewport.y > 0.0f && size.y > viewport.y,
        },
    };
}

static void tooltip_emit_point(FlUiCtx* ctx, FlLayoutId anchor_id, FlString text, FlTooltipConfig cfg) {
    if (cfg.delay > 0.0f && ctx->input_state.mouse.stationary_timer < cfg.delay) {
        return;
    }
    FlString resolved = localization_resolve(ctx->shared->localization, text);
    if (resolved.length == 0 || resolved.data == nullptr) {
        return;
    }

    TooltipPlacement place = tooltip_resolve_placement(ctx, resolved, cfg);
    FlLayoutId tip_id
        = anchor_id.name.length > 0 ? anchor_id : (FlLayoutId) { .name = FL_S("fl_tooltip"), .id = anchor_id.id };
    i16 z_index = cfg.z_index != 0 ? cfg.z_index : UI_Z_OVERLAY;
    const FlThemeColors* theme = ui_get_theme_colors(ctx);

    ui_floating_area_id(
        tip_id, .attach_to = FlFloatingAttachTo_Root, .pointer_capture = FlFloatingPointerCapture_Passthrough,
        .z_index = z_index, .offset = place.pos, .element_attach = place.attach,
        .parent_attach = FlFloatingAttachPoint_LeftTop, .sizing = tooltip_fit_sizing(place.bounds.max_size)) {
        tooltip_emit_card(theme, text, place.bounds);
    }
}

void ui_tooltip_impl(FlLayoutId anchor_id, FlString text, FlTooltipConfig cfg) {
    if (text.length == 0 || text.data == nullptr) {
        return;
    }
    FlUiCtx* ctx = g_ui_ctx;
    if (cfg.anchor == FlTooltipAnchor_Point || cfg.anchor == FlTooltipAnchor_Cursor) {
        tooltip_emit_point(ctx, anchor_id, text, cfg);
    } else {
        tooltip_emit_element(ctx, anchor_id, text, cfg);
    }
}
