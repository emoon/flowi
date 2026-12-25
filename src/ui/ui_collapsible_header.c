// Disclosure header widget: clickable full-width row with chevron icon (or drawn fallback) and label.

#include "ui.h"
#include "color_oklch.h"
#include "image/image.h"
#include "layout.h"
#include "painter.h"
#include "ui_color_utils.h"
#include "ui_private.h"
#include "ui_tokens.h"
#include "ui_variant_helpers.h"
#include "ui_widget_internal.h"
#include <core/core.h>
#include <core/math.h>
#include <flowi/ui/collapsible_header.h>
#include <math.h>

static const float UI_HEADER_ICON_SIZE = 16.0f;
static const float UI_HEADER_ANIM_EPS = 0.004f;

static float header_clamp_positive(float value, float fallback, float max_value) {
    if (value > 0.0f && isfinite(value)) {
        return min(value, max_value);
    }
    return fallback;
}

static FlLayoutSizingAxis header_size_height(FlWidgetSize size) {
    switch (size) {
        case FlWidgetSize_MD:
            return sizing_fixed(FlWidgetHeight_MD);
        case FlWidgetSize_LG:
            return sizing_fixed(FlWidgetHeight_LG);
        case FlWidgetSize_SM:
        case FlWidgetSize_Default:
        default:
            return sizing_fixed(FlWidgetHeight_SM);
    }
}

typedef struct HeaderBox {
    FlLayoutSizing sizing;
    FlLayoutPadding padding;
    u16 gap;
    float icon_size;
    float radius;
    u16 border_width;
} HeaderBox;

static HeaderBox header_resolve_box(const FlCollapsibleHeaderConfig* cfg, bool has_border) {
    const float max_u16 = 65535.0f;
    const float custom_height = header_clamp_positive(cfg->height, 0.0f, max_u16);
    const FlLayoutSizingAxis height
        = custom_height > 0.0f ? sizing_fixed(custom_height) : header_size_height(cfg->widget.size);
    const u16 pad_h = (u16)header_clamp_positive(cfg->padding_h, (float)FlSpacing_SM, max_u16);
    const float default_pad_v = custom_height > 0.0f ? 0.0f : (float)FlSpacing_XS;
    const u16 pad_v = (u16)header_clamp_positive(cfg->padding_v, default_pad_v, max_u16);
    const u16 gap = (u16)header_clamp_positive(cfg->gap, (float)FlSpacing_SM, max_u16);
    const float icon_size = header_clamp_positive(cfg->icon_size, UI_HEADER_ICON_SIZE, max_u16);
    const float radius = header_clamp_positive(cfg->corner_radius, (float)FlRadius_SM, max_u16);
    return (HeaderBox) {
        .sizing = { sizing_grow(0), height },
        .padding = fl_padding_hv(pad_h, pad_v),
        .gap = gap,
        .icon_size = icon_size,
        .radius = radius,
        .border_width = has_border ? (u16)FlBorderWidth_Medium : 0,
    };
}

static FlColor header_scale_alpha(FlColor c, float t) {
    int scaled = (int)lroundf((float)c.a * t);
    u8 a = (u8)min(max(scaled, 0), 255);
    return ui_color_with_alpha(c, a);
}

static float header_anim_t(const ItemState* item, bool active) {
    if (item == nullptr) {
        return 0.0f;
    }
    const float value = active ? item->state.active_t : item->state.hot_t;
    return value > UI_HEADER_ANIM_EPS ? value : 0.0f;
}

static FlWidgetColors header_ghost_colors(const FlCollapsibleHeaderConfig* cfg, const UiWidgetState* w) {
    const FlThemeColors* theme = &w->theme;
    const float hot = header_anim_t(w->item, false);
    const float active = header_anim_t(w->item, true);
    const float fill_t = max(hot, active);

    FlColor bg = UI_HIT_TEST_FILL(1);
    if (fill_t > 0.0f) {
        FlColor tint = color_lerp_oklab(theme->interactive.hover, theme->interactive.press, active);
        bg = ui_hit_testable(header_scale_alpha(tint, fill_t), 1);
    }

    FlColor border = ui_apply_focus_border((FlColor) { 0, 0, 0, 0 }, w->item, theme);
    FlColor text = cfg->widget.text_color.a > 0 ? cfg->widget.text_color : theme->text.primary;
    return (FlWidgetColors) { .bg = bg, .text = text, .border = border };
}

static FlWidgetColors header_resolve_colors(const FlCollapsibleHeaderConfig* cfg, const UiWidgetState* w) {
    FlWidgetVariant variant = cfg->widget.variant != 0 ? cfg->widget.variant : FlWidgetVariant_Ghost;
    if (variant == FlWidgetVariant_Ghost && cfg->widget.color.a == 0) {
        return header_ghost_colors(cfg, w);
    }
    FlColor text_override = cfg->widget.text_color;
    if (variant == FlWidgetVariant_Ghost && text_override.a == 0) {
        text_override = w->theme.text.primary;
    }
    FlWidgetColors colors = fl_resolve_widget_colors(variant, cfg->widget.color, text_override, w->item, &w->theme,
                                                     /*animate_text=*/false);
    colors.bg = ui_hit_testable(colors.bg, 1);
    return colors;
}

static void header_draw_fallback_chevron(bool expanded, float box_size, FlColor color) {
    const int steps = clamp((int)floorf(box_size * 0.25f), 1, 8);
    const float length = (float)steps;
    const float half_len = floorf(length * 0.5f);
    const float left = fmaxf(0.0f, floorf(box_size * 0.5f) - (expanded ? length : half_len));
    const float top = fmaxf(0.0f, floorf(box_size * 0.5f) - (expanded ? half_len : length));
    FlColoredRect bars[8];
    for_count(i, steps) {
        float step = (float)i;
        float span = min((length - step) * 2.0f, fmaxf(0.0f, box_size - (expanded ? left : top) - step));
        bars[i] = (FlColoredRect) {
            .x = left + step,
            .y = top + step,
            .w = expanded ? span : 1.0f,
            .h = expanded ? 1.0f : span,
            .color = color,
        };
    }
    painter_rects(g_ui_ctx->painter, bars, (u32)steps);
}

static void header_draw_chevron(bool expanded, float icon_size, FlColor color) {
    const FlIcon icon = expanded ? FlIcon_ChevronDown : FlIcon_ChevronRight;
    const ImageHandle handle = g_ui_ctx->shared->icons[icon];
    const bool ready = image_get_status(image_get_data(handle)) == ImageStatus_Ready;

    ui_layout_area(.sizing = { sizing_fixed(icon_size), sizing_fixed(icon_size) },
                   .child_alignment = ui_align(Center, Center)) {
        if (ready) {
            ui_image(handle, .color = color, .fill_container = true);
        } else {
            header_draw_fallback_chevron(expanded, icon_size, color);
        }
    }
}

static void header_draw_label(FlString label, u16 font_size, FlColor color) {
    if (label.length == 0) {
        return;
    }
    ui_text_styled_impl(
        label,
        (FlTextConfig) { .font_size = font_size, .color = color, .valign = FlTextVAlign_Center, .no_wrap = true });
}

FlSignal fl_collapsible_header_impl(FlString label, bool expanded, FlCollapsibleHeaderConfig cfg) {
    UiWidgetState w = ui_widget_begin(label, cfg.widget, STANDARD_WIDGET_FLAGS);
    FlWidgetColors colors = header_resolve_colors(&cfg, &w);
    HeaderBox box = header_resolve_box(&cfg, colors.border.a > 0);
    FlColor icon_color = cfg.icon_color.a > 0 ? cfg.icon_color : colors.text;
    const bool display_expanded = w.signal.clicked ? !expanded : expanded;

    ui_layout_area_id(w.id, .sizing = box.sizing, .direction = LayoutDirection_LeftToRight,
                      .child_alignment = ui_align(Left, Center), .padding = box.padding, .child_gap = box.gap,
                      .radius = corner_radius(box.radius), .color = colors.bg,
                      .border = fl_border(colors.border, box.border_width)) {
        header_draw_chevron(display_expanded, box.icon_size, icon_color);
        header_draw_label(label, cfg.font_size, colors.text);
    }

    return w.signal;
}
