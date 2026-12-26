// Widget prologue and the shared widget-flag constant. The seam it exposes lives in ui_widget_internal.h.

#include "ui.h"
#include "painter.h"
#include "ui_private.h"
#include "ui_widget_internal.h"
#include "ui_variant_helpers.h"
#include <core/core.h>
#include <core/math.h>
#include <math.h>

const FlItemFlags STANDARD_WIDGET_FLAGS = FlItemFlags_clickable | FlItemFlags_focusable | FlItemFlags_hot_animation
                                          | FlItemFlags_active_animation | FlItemFlags_focus_animation;

// Widget prologue: resolve the id, dispatch the shared interaction behaviour, look up the persisted item-state, and
// resolve the theme (override merged in). ui_widget_prepare adds the state-dependent variant colours.
//   - Variant-coloured widgets (button, button-with-image, dropdown): ui_widget_prepare, read state.colors.
//   - Custom-coloured widgets (checkbox, switch, slider, link, pill/chip): ui_widget_begin, fill from
//     state.item + state.theme.
// Two-pass selection widgets (radio group, tab bar) resolve the selection before any item lays out, so they split
// behaviour and colour passes and use neither.

UiWidgetState ui_widget_begin(FlString label, FlWidgetConfig cfg, FlItemFlags flags) {
    UiWidgetState w = { 0 };
    w.id = resolve_widget_id(label, cfg.id_override, cfg.id_index);
    w.signal = ui_item_behavior(w.id, flags, cfg);
    w.item = get_item_state(w.id);

    // The theme is copied by value into the result; scratch is local.
    FlThemeColors scratch;
    const FlThemeColors* theme = ui_resolve_widget_theme(g_ui_ctx, cfg.theme_override, &scratch);
    w.theme = *theme;
    return w;
}

UiWidgetState ui_widget_prepare(FlString label, FlWidgetConfig cfg, FlItemFlags flags, FlWidgetVariant variant,
                                bool animate_text) {
    UiWidgetState w = ui_widget_begin(label, cfg, flags);
    w.colors = fl_resolve_widget_colors(variant, cfg.color, cfg.text_color, w.item, &w.theme, animate_text);
    return w;
}

typedef struct ChevronGeom {
    float left;
    float top;
    float depth;
    float axis_room;
    FlColor color;
} ChevronGeom;

static void fill_down_chevron(const ChevronGeom* g, int n, FlColoredRect* bars) {
    for_count(i, n) {
        const float step = (float)i;
        const float span = fminf((g->depth - step) * 2.0f, fmaxf(0.0f, g->axis_room - step));
        bars[i] = (FlColoredRect) { .x = g->left + step, .y = g->top + step, .w = span, .h = 1.0f, .color = g->color };
    }
}

static void fill_horizontal_chevron(const ChevronGeom* g, int n, bool right, FlColoredRect* bars) {
    for_count(i, n) {
        const float step = (float)i;
        const float span = fminf((g->depth - step) * 2.0f, fmaxf(0.0f, g->axis_room - step));
        const float x = right ? (g->left + step) : (g->left + g->depth - 1.0f - step);
        bars[i] = (FlColoredRect) { .x = x, .y = g->top + step, .w = 1.0f, .h = span, .color = g->color };
    }
}

void ui_draw_stepped_chevron(UiChevronDir dir, float box_w, float box_h, int steps, FlColor color) {
    const int n = clamp(steps, 1, 8);
    const float depth = (float)n;
    const bool down = dir == UiChevronDir_Down;
    ChevronGeom g = {
        .left = fmaxf(0.0f, down ? floorf(box_w * 0.5f) - depth : floorf((box_w - depth) * 0.5f)),
        .top = fmaxf(0.0f, down ? floorf((box_h - depth) * 0.5f) : floorf(box_h * 0.5f) - depth),
        .depth = depth,
        .color = color,
    };
    g.axis_room = fmaxf(0.0f, down ? (box_w - g.left) : (box_h - g.top));

    FlColoredRect bars[8];
    if (down) {
        fill_down_chevron(&g, n, bars);
    } else {
        fill_horizontal_chevron(&g, n, dir == UiChevronDir_Right, bars);
    }
    painter_rects(g_ui_ctx->painter, bars, (u32)n);
}
