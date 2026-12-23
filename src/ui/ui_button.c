// Button family widgets: button, button-with-image, progress bar, link.

#include "ui.h"
#include "color_oklch.h"
#include "font_cache.h"
#include "ui_private.h"
#include "ui_widget_internal.h"
#include "ui_variant_helpers.h"
#include "ui_color_utils.h"
#include "ui_tokens.h"
#include "layout.h"
#include "image/image.h"
#include <flowi/ui/button.h>
#include <core/core.h>
#include <core/math.h>
#include <external/clay/clay.h>
#include <math.h>

// Button-with-image dimensions (large menu items).
static const int UI_BUTTON_WITH_IMAGE_WIDTH = 400;
static const int UI_BUTTON_WITH_IMAGE_HEIGHT = 100;
static const float UI_BUTTON_ACCENT_SIZE = 7.0f;
static const u16 UI_BUTTON_ACCENT_GAP = 5;

static inline FlLayoutSizingAxis get_widget_height_sizing(FlWidgetSize size) {
    switch (size) {
        case FlWidgetSize_SM:
            return sizing_fixed(FlWidgetHeight_SM);
        case FlWidgetSize_LG:
            return sizing_fixed(FlWidgetHeight_LG);
        case FlWidgetSize_MD:
        case FlWidgetSize_Default:
        default:
            return sizing_fixed(FlWidgetHeight_MD);
    }
}

static float button_clamp_positive(float value, float fallback, float max_value) {
    if (value > 0.0f && isfinite(value)) {
        return min(value, max_value);
    }
    return fallback;
}

typedef struct ButtonBox {
    FlLayoutSizing sizing;
    FlLayoutChildAlignment alignment;
    FlLayoutPadding padding;
    float radius;
    u16 border_width;
} ButtonBox;

static ButtonBox button_resolve_box(const FlButtonConfig* cfg, bool has_border) {
    const float max_u16 = 65535.0f;
    const float custom_height = button_clamp_positive(cfg->height, 0.0f, max_u16);
    const FlLayoutSizingAxis width = cfg->fill_width ? sizing_grow() : sizing_fit();
    const FlLayoutSizingAxis height
        = custom_height > 0.0f ? sizing_fixed(custom_height) : get_widget_height_sizing(cfg->widget.size);
    const u16 pad_h = (u16)button_clamp_positive(cfg->padding_h, (float)FlSpacing_MD, max_u16);
    const float default_pad_v = custom_height > 0.0f ? 0.0f : (float)FlSpacing_SM;
    const u16 pad_v = (u16)button_clamp_positive(cfg->padding_v, default_pad_v, max_u16);
    const float radius = button_clamp_positive(cfg->corner_radius, (float)FlRadius_MD, max_u16);
    const u16 border_w
        = has_border ? (u16)button_clamp_positive(cfg->border_width, (float)FlBorderWidth_Medium, max_u16) : 0;
    const FlLayoutChildAlignment align = cfg->align_left ? (FlLayoutChildAlignment)ui_align(Left, Center)
                                                         : (FlLayoutChildAlignment)ui_align(Center, Center);
    return (ButtonBox) {
        .sizing = { width, height },
        .alignment = align,
        .padding = fl_padding_hv(pad_h, pad_v),
        .radius = radius,
        .border_width = border_w,
    };
}

static const float UI_BUTTON_ANIM_EPS = 0.004f;

typedef struct ButtonInteract {
    float hot;
    float active;
} ButtonInteract;

static ButtonInteract button_interact_t(const UiWidgetState* w) {
    float hot = w->item ? w->item->state.hot_t : 0.0f;
    float active = w->item ? w->item->state.active_t : 0.0f;
    return (ButtonInteract) {
        .hot = hot > UI_BUTTON_ANIM_EPS ? hot : 0.0f,
        .active = active > UI_BUTTON_ANIM_EPS ? active : 0.0f,
    };
}

static FlColor button_scale_alpha(FlColor c, float t) {
    int scaled = (int)lroundf((float)c.a * t);
    u8 a = (u8)min(max(scaled, 0), 255);
    return ui_color_with_alpha(c, a);
}

static FlWidgetColors button_disabled_colors(const FlButtonConfig* cfg, const FlThemeColors* theme) {
    FlWidgetColors out = { .text = theme->interactive.disabled };
    if (cfg->widget.color.a > 0) {
        out.bg = cfg->widget.color;
    } else if (cfg->widget.variant == FlWidgetVariant_Outline) {
        out.bg = theme->surface.base;
    } else if (cfg->widget.variant != FlWidgetVariant_Ghost) {
        out.bg = theme->surface.elevated;
    }
    if (cfg->border_color.a > 0) {
        out.border = cfg->border_color;
    } else if (cfg->widget.variant == FlWidgetVariant_Outline) {
        out.border = theme->border.default_color;
    }
    return out;
}

static FlColor button_lerp_if(FlColor a, FlColor b, float t) {
    return t > 0.0f ? color_lerp_oklab(a, b, t) : a;
}

static FlWidgetColors button_selected_colors(const FlButtonConfig* cfg, const UiWidgetState* w) {
    const FlThemeColors* theme = &w->theme;
    ButtonInteract t = button_interact_t(w);
    FlColor hovered = t.hot > 0.0f ? color_lighten_perceptual(theme->surface.selected, UI_HOVER_LIGHTEN_AMOUNT * t.hot)
                                   : theme->surface.selected;
    FlColor bg = button_lerp_if(hovered, theme->interactive.press, t.active);
    FlColor text = cfg->widget.text_color.a > 0 ? cfg->widget.text_color : theme->text.primary;
    FlColor border = ui_apply_focus_border(theme->border.focus, w->item, theme);
    return (FlWidgetColors) { .bg = bg, .text = text, .border = border };
}

static FlWidgetColors button_ghost_colors(const FlButtonConfig* cfg, const UiWidgetState* w) {
    const FlThemeColors* theme = &w->theme;
    ButtonInteract t = button_interact_t(w);
    const float fill_t = max(t.hot, t.active);
    FlColor bg = { 0 };
    FlColor border = cfg->border_color;
    if (fill_t > 0.0f) {
        FlColor tint = color_lerp_oklab(theme->interactive.hover, theme->interactive.press, t.active);
        bg = button_scale_alpha(tint, fill_t);
        border = border.a > 0 ? color_lerp_oklab(border, theme->border.focus, fill_t)
                              : button_scale_alpha(theme->border.focus, fill_t);
    }
    border = ui_apply_focus_border(border, w->item, theme);
    FlColor text = cfg->widget.text_color.a > 0 ? cfg->widget.text_color : theme->text.secondary;
    return (FlWidgetColors) { .bg = bg, .text = text, .border = border };
}

static FlColor button_resolve_bg(const FlButtonConfig* cfg, const UiWidgetState* w, ButtonInteract t) {
    const FlThemeColors* theme = &w->theme;
    FlColor base = cfg->widget.color.a > 0 ? cfg->widget.color : ui_get_variant_bg(cfg->widget.variant, theme);
    const u32 slots = cfg->widget.theme_override ? cfg->widget.theme_override->slots : 0;
    if ((slots & (FlThemeSlot_InteractiveHover | FlThemeSlot_InteractivePress)) == 0) {
        return ui_apply_state_color(base, w->item);
    }
    FlColor out = base;
    if (t.hot > 0.0f && (slots & FlThemeSlot_InteractiveHover)) {
        out = color_lerp_oklab(out, theme->interactive.hover, t.hot);
    }
    if (t.active > 0.0f && (slots & FlThemeSlot_InteractivePress)) {
        out = color_lerp_oklab(out, theme->interactive.press, t.active);
    }
    return out;
}

static FlWidgetColors button_enabled_colors(const FlButtonConfig* cfg, const UiWidgetState* w) {
    if (cfg->selected) {
        return button_selected_colors(cfg, w);
    }
    if (cfg->widget.variant == FlWidgetVariant_Ghost && cfg->widget.color.a == 0) {
        return button_ghost_colors(cfg, w);
    }
    const FlThemeColors* theme = &w->theme;
    ButtonInteract t = button_interact_t(w);
    FlColor bg = button_resolve_bg(cfg, w, t);
    FlColor text
        = cfg->widget.text_color.a > 0 ? cfg->widget.text_color : ui_get_variant_text(cfg->widget.variant, theme);
    FlColor border_base
        = cfg->border_color.a > 0 ? cfg->border_color : ui_get_variant_border(cfg->widget.variant, theme);
    if (cfg->border_color.a > 0) {
        float interact_t = max(t.hot, t.active);
        if (interact_t > 0.0f) {
            border_base = color_lerp_oklab(border_base, theme->border.focus, interact_t);
        }
    }
    FlColor border = ui_apply_focus_border(border_base, w->item, theme);
    return (FlWidgetColors) { .bg = bg, .text = text, .border = border };
}

static void button_release_disabled_focus(const UiWidgetState* w) {
    u32 clay_id = ui_layout_id_to_clay_id(w->id);
    if (g_ui_ctx->focused_id == clay_id) {
        g_ui_ctx->focused_id = 0;
    }
    if (w->item) {
        w->item->state.focused = false;
        w->item->state.focused_t = 0.0f;
    }
}

FlSignal fl_button_styled_impl(FlString label, FlButtonConfig cfg) {
    FlItemFlags flags = cfg.disabled ? (FlItemFlags)0 : STANDARD_WIDGET_FLAGS;
    UiWidgetState w = ui_widget_begin(label, cfg.widget, flags);
    if (cfg.disabled) {
        button_release_disabled_focus(&w);
    }
    FlWidgetColors colors = cfg.disabled ? button_disabled_colors(&cfg, &w.theme) : button_enabled_colors(&cfg, &w);
    ButtonBox box = button_resolve_box(&cfg, colors.border.a > 0);
    FlColor accent = cfg.disabled ? w.theme.interactive.disabled : cfg.accent_color;

    ui_layout_area_id(
        w.id, .sizing = box.sizing, .direction = LayoutDirection_LeftToRight, .child_alignment = box.alignment,
        .padding = box.padding, .child_gap = cfg.accent_color.a > 0 ? UI_BUTTON_ACCENT_GAP : 0,
        .radius = corner_radius(box.radius), .color = colors.bg, .border = fl_border(colors.border, box.border_width)) {
        if (cfg.accent_color.a > 0) {
            ui_layout_area(.sizing = { sizing_fixed(UI_BUTTON_ACCENT_SIZE), sizing_fixed(UI_BUTTON_ACCENT_SIZE) },
                           .radius = corner_radius(1.0f), .color = accent) {}
        }
        ui_text_styled_impl(label,
                            (FlTextConfig) { .color = colors.text, .valign = FlTextVAlign_Center, .no_wrap = true });
    }

    return w.signal;
}

FlSignal ui_button_impl(FlString string, FlWidgetConfig cfg) {
    UiWidgetState w = ui_widget_prepare(string, cfg, STANDARD_WIDGET_FLAGS, cfg.variant, /*animate_text=*/false);
    FlSignal signal = w.signal;
    FlColor bg_color = w.colors.bg;
    FlColor text_color = w.colors.text;
    FlColor border_color = w.colors.border;
    FlLayoutId button_id = w.id;

    float radius = FlRadius_MD;
    FlLayoutSizingAxis height = get_widget_height_sizing(cfg.size);

    ui_layout_area_id(button_id, .sizing = { sizing_fit(), height }, .direction = LayoutDirection_TopToBottom,
                      .child_alignment = ui_align(Center, Center), .padding = fl_padding_hv(FlSpacing_MD, FlSpacing_SM),
                      .radius = corner_radius(radius), .color = bg_color,
                      .border = fl_border(border_color, FlBorderWidth_Medium)) {
        ui_text_styled_impl(string, (FlTextConfig) { .color = text_color, .valign = FlTextVAlign_Center });
    }

    return signal;
}

// clang-format off
FlSignal ui_button_with_image_impl(FlString text, ImageHandle image, FlWidgetConfig cfg) {
    FlWidgetVariant variant = cfg.variant != 0 ? cfg.variant : FlWidgetVariant_Ghost;

    UiWidgetState w = ui_widget_prepare(text, cfg, STANDARD_WIDGET_FLAGS, variant, /*animate_text=*/true);
    FlSignal signal = w.signal;
    FlColor bg_color = w.colors.bg;
    FlColor text_color = w.colors.text;
    FlColor border_color = w.colors.border;
    FlLayoutId button_id = w.id;

    ui_layout_area_id(button_id,
          .sizing = { sizing_fixed(UI_BUTTON_WITH_IMAGE_WIDTH), sizing_fixed(UI_BUTTON_WITH_IMAGE_HEIGHT) },
          .child_gap = FlSpacing_MD,
          .child_alignment = ui_align(Left, Center),
          .padding = fl_padding_hv(FlSpacing_XL, FlSpacing_SM),
          .radius = corner_radius(FlRadius_MD),
          .color = bg_color,
          .direction = LayoutDirection_LeftToRight,
          .border = fl_border(border_color, FlBorderWidth_Medium))
    {
        ui_image(image, .color = text_color);
        ui_text_styled_impl(text, (FlTextConfig) { .line_height = 34, .color = text_color });
    }

    return signal;
}
// clang-format on

// Determinate progress bar: a track that grows to fill its width, with a fill rect sized to a caller-owned
// fraction of the track. It only paints: there is no id, behavior pass or animation.

void ui_progress_bar_impl(float fraction, FlProgressConfig cfg) {
    FlUiCtx* self = g_ui_ctx;

    if (fraction < 0.0f) {
        fraction = 0.0f;
    } else if (fraction > 1.0f) {
        fraction = 1.0f;
    }

    FlThemeColors theme_scratch;
    const FlThemeColors* theme = ui_resolve_widget_theme(self, cfg.widget.theme_override, &theme_scratch);

    const float track_height = 8.0f; // matches the slider track height

    FlColor track_color = theme->surface.elevated;
    FlColor fill_color = cfg.widget.color.a > 0 ? cfg.widget.color : theme->interactive.base;

    ui_layout_area(.sizing = { sizing_grow(0), sizing_fixed(track_height) }, .radius = corner_radius(FlRadius_Full),
                   .color = track_color) {
        // sizing_percent is 0..1. A zero fraction emits no fill rect, so an empty bar is the bare track.
        if (fraction > 0.0f) {
            ui_layout_area(.sizing = { sizing_percent(fraction), sizing_fixed(track_height) },
                           .radius = corner_radius(FlRadius_Full), .color = fill_color) {}
        }
    }
}

static FlColor link_color_with_focus(const ItemState* item, FlColor base) {
    if (!item || item->state.focused_t <= 0.0f) {
        return base;
    }
    FlColor white = { 255, 255, 255, 255 };
    return ui_color_lerp(base, white, item->state.focused_t);
}

static FlColor link_background_color(const ItemState* item, FlColor base) {
    FlColor bg_color = UI_HIT_TEST_FILL(2);
    if (!item || item->state.focused_t <= 0.0f) {
        return bg_color;
    }
    FlColor focus_bg = { (u8)(base.r / 4), (u8)(base.g / 4), (u8)(base.b / 4), 220 };
    return ui_color_lerp(bg_color, focus_bg, item->state.focused_t);
}

static FlColor link_border_color(const ItemState* item, FlColor base) {
    FlColor border_color = { 0, 0, 0, 0 };
    if (!item || item->state.focused_t <= 0.0f) {
        return border_color;
    }
    return ui_color_lerp(border_color, base, item->state.focused_t);
}

static bool link_is_hovered_unfocused(const ItemState* item) {
    if (!item) {
        return false;
    }
    return item->state.hot_t > 0.0f && item->state.focused_t < 0.5f;
}

// Brighten on hover, but not while focused (the focused text is already white).
static FlColor link_color_with_hover(const ItemState* item, FlColor link_color) {
    if (!link_is_hovered_unfocused(item)) {
        return link_color;
    }
    FlColor hover_color = { (u8)min(link_color.r + 40, 255), (u8)min(link_color.g + 40, 255),
                            (u8)min(link_color.b + 40, 255), link_color.a };
    return ui_color_lerp(link_color, hover_color, item->state.hot_t);
}

// The underline fades in with hover/focus and is invisible at rest.
static FlColor link_underline_color(const ItemState* item, FlColor link_color) {
    FlColor underline_color = link_color;
    if (!item) {
        underline_color.a = 0;
        return underline_color;
    }
    float interact_t = max(item->state.focused_t, item->state.hot_t);
    underline_color.a = (u8)(link_color.a * interact_t);
    return underline_color;
}

FlSignal ui_link_impl(FlString text, FlLinkConfig cfg) {
    FlUiCtx* self = g_ui_ctx;

    // Link is custom-coloured (it derives its own colours below).
    UiWidgetState w = ui_widget_begin(text, cfg.widget, STANDARD_WIDGET_FLAGS);
    FlLayoutId layout_id = w.id;
    FlSignal signal = w.signal;
    ItemState* item = w.item;
    const FlThemeColors* theme = &w.theme;

    FlColor base_link_color = cfg.widget.text_color.a > 0 ? cfg.widget.text_color : theme->interactive.base;
    FlColor link_color = link_color_with_focus(item, base_link_color);
    FlColor bg_color = link_background_color(item, base_link_color);
    FlColor border_color = link_border_color(item, base_link_color);
    link_color = link_color_with_hover(item, link_color);

    u16 font_size
        = cfg.font_size > 0 ? cfg.font_size : font_cache_get_size(self->shared->font_cache, self->active_font);

    float underline_height = font_size >= 28 ? 2.0f : 1.0f;

    FlColor underline_color = link_underline_color(item, link_color);

    float padding = 4.0f;

    // clang-format off
    ui_layout_area_id(layout_id,
        .sizing = { sizing_fit(0), sizing_fit(0) },
        .direction = LayoutDirection_TopToBottom,
        .padding = padding_all((u16)padding),
        .radius = corner_radius(FlRadius_SM),
        .color = bg_color,
        .border = fl_border(border_color, FlBorderWidth_Thin))
    {
        ui_text_styled_impl(text, (FlTextConfig){
            .font_size = font_size,
            .color = link_color,
            .valign = FlTextVAlign_Center,
            .no_wrap = true
        });

        ui_layout_area(
            .sizing = { sizing_grow(0), sizing_fixed(underline_height) },
            .color = underline_color) {}
    }
    // clang-format on

    return signal;
}
