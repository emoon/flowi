// Slider family: log/linear value math, the shared slider_impl, value formatting, and the float/int public
// wrappers.

#include "ui.h"
#include "ui_private.h"
#include "ui_widget_internal.h"
#include "ui_variant_helpers.h"
#include "ui_tokens.h"
#include "layout.h"
#include "pixel_snap.h"
#include <flowi/ui/slider.h>
#include <core/core.h>
#include <core/math.h>
#include <core/log.h>
#include <core/sprintf.h>
#include <external/clay/clay.h>
#include <limits.h>
#include <math.h>
#include <string.h>

static inline double lerp_d(double a, double b, double t) {
    return a + (b - a) * t;
}

static inline double inv_lerp_d(double a, double b, double v) {
    return (v - a) / (b - a);
}

typedef enum SliderRangeKind {
    SliderRange_Invalid,
    SliderRange_Equal,
    SliderRange_Valid,
} SliderRangeKind;

typedef enum SliderEditKind {
    SliderEdit_None,
    SliderEdit_Normalized,
    SliderEdit_Value,
} SliderEditKind;

static SliderRangeKind slider_classify_range(double min, double max) {
    if (!isfinite(min) || !isfinite(max)) {
        return SliderRange_Invalid;
    }
    if (min > max) {
        return SliderRange_Invalid;
    }
    return max > min ? SliderRange_Valid : SliderRange_Equal;
}

static int slider_round_to_int(double value, int min, int max) {
    if (!isfinite(value)) {
        return min;
    }
    double clamped = clamp(value, (double)min, (double)max);
    return (int)llround(clamped);
}

static inline double slider_value_to_log_normalized(double value, double min, double max) {
    double log_min = log10(fmax(min, (double)UI_SLIDER_LOG_EPSILON));
    double log_max = log10(fmax(max, (double)UI_SLIDER_LOG_EPSILON));
    double log_value = log10(fmax(value, (double)UI_SLIDER_LOG_EPSILON));
    if (!(log_max > log_min)) {
        return 0.0;
    }
    return clamp(inv_lerp_d(log_min, log_max, log_value), 0.0, 1.0);
}

static inline double slider_log_normalized_to_value(double normalized, double min, double max) {
    double log_min = log10(fmax(min, (double)UI_SLIDER_LOG_EPSILON));
    double log_max = log10(fmax(max, (double)UI_SLIDER_LOG_EPSILON));
    double log_result = lerp_d(log_min, log_max, normalized);
    return pow(10.0, log_result);
}

// Per-frame slider state; linear nudges step `value` directly, other edits stage `normalized`.
typedef struct SliderModel {
    double value;
    double min;
    double max;
    double step;
    bool logarithmic;
    SliderRangeKind range_kind;
    double normalized;
    double normalized_step;
    SliderEditKind edit;
} SliderModel;

// Track / thumb geometry, each config-driven with 0 meaning "keep the default": an 8px bar with a 24px round
// thumb. A track thinner than the thumb centers vertically against it (the row's child alignment does that), so
// the row height (and with it layout and hit-testing) is the thumb size either way.
typedef struct SliderGeometry {
    float thumb_size;
    float track_height;
    // The visual layout is [filled][thumb][unfilled], all in logical pixels, so the thumb travels over
    // (logical_track_width - thumb_size) logical pixels. Derived from the track size the item carried over from
    // the previous frame.
    double usable_width;
    double scale_x;
} SliderGeometry;

static double slider_step_or_default(double cfg_step, double span) {
    if (!isfinite(cfg_step) || cfg_step <= 0.0) {
        return span * 0.01; // Default: 1% of range
    }
    return cfg_step;
}

static SliderModel slider_model_new(double value, double min, double max, FlSliderConfig cfg) {
    SliderModel m = { .value = value, .min = min, .max = max, .logarithmic = cfg.logarithmic };
    m.range_kind = slider_classify_range(min, max);
    if (m.range_kind == SliderRange_Invalid) {
        if (!isfinite(value)) {
            m.value = isfinite(min) ? min : 0.0;
        }
        return m;
    }
    if (m.range_kind == SliderRange_Equal) {
        m.value = min;
        return m;
    }

    m.value = isfinite(value) ? clamp(value, min, max) : min;
    m.normalized = m.logarithmic ? slider_value_to_log_normalized(m.value, min, max)
                                 : clamp(inv_lerp_d(min, max, m.value), 0.0, 1.0);

    double span = max - min;
    m.step = slider_step_or_default(cfg.step, span);
    m.normalized_step = m.step / span;
    return m;
}

static void slider_model_set_min_step(SliderModel* m, double min_step) {
    if (m->range_kind != SliderRange_Valid) {
        return;
    }
    if (m->step < min_step) {
        m->step = min_step;
        m->normalized_step = m->step / (m->max - m->min);
    }
}

static void slider_model_set_normalized(SliderModel* m, double normalized) {
    if (m->range_kind != SliderRange_Valid || !isfinite(normalized)) {
        return;
    }
    m->normalized = clamp(normalized, 0.0, 1.0);
    m->edit = SliderEdit_Normalized;
}

static void slider_model_commit(SliderModel* m) {
    if (m->edit != SliderEdit_Normalized || m->range_kind != SliderRange_Valid) {
        return;
    }
    if (m->normalized <= 0.0) {
        m->value = m->min;
        return;
    }
    if (m->normalized >= 1.0) {
        m->value = m->max;
        return;
    }

    double new_value;
    if (m->logarithmic) {
        new_value = slider_log_normalized_to_value(m->normalized, m->min, m->max);
    } else {
        new_value = lerp_d(m->min, m->max, m->normalized);
    }
    m->value = isfinite(new_value) ? clamp(new_value, m->min, m->max) : m->min;
}

static bool slider_can_nudge(const SliderModel* m, double step_multiplier) {
    return m->range_kind == SliderRange_Valid && isfinite(step_multiplier) && step_multiplier != 0.0;
}

static void slider_model_nudge(SliderModel* m, double step_multiplier) {
    if (!slider_can_nudge(m, step_multiplier)) {
        return;
    }
    if (m->logarithmic) {
        slider_model_set_normalized(m, m->normalized + m->normalized_step * step_multiplier);
        return;
    }
    if (m->edit == SliderEdit_Normalized) {
        slider_model_commit(m);
    }

    double next = m->value + m->step * step_multiplier;
    if (!isfinite(next)) {
        next = step_multiplier > 0.0 ? m->max : m->min;
    }
    m->value = clamp(next, m->min, m->max);
    m->normalized = clamp(inv_lerp_d(m->min, m->max, m->value), 0.0, 1.0);
    m->edit = SliderEdit_Value;
}

static SliderGeometry slider_geometry(const FlUiCtx* ctx, FlSliderConfig cfg, const ItemState* item) {
    double scale_x = (double)ui_scale_x(ctx);
    SliderGeometry g = {
        .thumb_size = cfg.thumb_size > 0.0f ? cfg.thumb_size : UI_SLIDER_THUMB_WIDTH,
        .track_height = cfg.track_height > 0.0f ? cfg.track_height : UI_SLIDER_TRACK_HEIGHT,
        .scale_x = scale_x,
    };
    g.usable_width = (double)item->state.size.x / scale_x - (double)g.thumb_size;
    return g;
}

static bool slider_jump_requested(FlSignal signal) {
    return signal.dragging || (signal.clicked && signal.hovered);
}

// Drag, or click-on-track to jump. A thumb as wide as its own row leaves no travel span to map over.
static void slider_apply_pointer(SliderModel* m, FlSignal signal, const ItemState* item, SliderGeometry g) {
    if (!slider_jump_requested(signal) || g.usable_width <= 0.0) {
        return;
    }

    // Mouse position relative to the track in logical px, offset by half a thumb, i.e. where the thumb center
    // would be.
    double mouse_x_logical = ((double)g_ui_ctx->input_state.mouse.x - (double)ITEM_LEFT(item)) / g.scale_x;
    double mouse_x_relative = mouse_x_logical - ((double)g.thumb_size / 2.0);
    slider_model_set_normalized(m, mouse_x_relative / g.usable_width);
}

static void slider_apply_wheel(SliderModel* m, FlSignal signal) {
    if (signal.wheel_delta.y != 0.0f) {
        slider_model_nudge(m, (signal.wheel_delta.y > 0.0f) ? 1.0 : -1.0);
    }
}

// Each pair consumes the nav flags it acts on to prevent spatial navigation; the perpendicular pair passes
// through for focus navigation.
static double slider_nav_vertical(FlNavFrame* nav) {
    if (nav->nav_up) {
        nav->nav_up = false;
        return 1.0;
    }
    if (nav->nav_down) {
        nav->nav_down = false;
        return -1.0;
    }
    return 0.0;
}

static double slider_nav_horizontal(FlNavFrame* nav) {
    if (nav->nav_left) {
        nav->nav_left = false;
        return -1.0;
    }
    if (nav->nav_right) {
        nav->nav_right = false;
        return 1.0;
    }
    return 0.0;
}

// vertical: up/down adjust the value and left/right navigate away; horizontal is the mirror image.
static void slider_apply_keys(SliderModel* m, FlUiCtx* self, bool vertical) {
    if (self->input_state.keyboard.keys[FlKey_Home]) {
        slider_model_set_normalized(m, 0.0);
        return;
    }
    if (self->input_state.keyboard.keys[FlKey_End]) {
        slider_model_set_normalized(m, 1.0);
        return;
    }

    double step_mult = vertical ? slider_nav_vertical(&self->nav_frame) : slider_nav_horizontal(&self->nav_frame);
    bool fast_mode = self->input_state.keyboard.modifiers & (1 << 0); // Shift
    if (fast_mode) {
        step_mult *= 10.0;
    }
    if (step_mult != 0.0) {
        slider_model_nudge(m, step_mult);
    }
}

static bool slider_analog_needs_reseed(const SliderModel* m, const ItemState* item) {
    int current_int = slider_round_to_int(m->value, INT_MIN, INT_MAX);
    bool mapping_changed
        = item->analog_log != m->logarithmic || item->analog_min != m->min || item->analog_max != m->max;
    return !item->analog_active || m->edit != SliderEdit_None || current_int != item->analog_last_int
           || mapping_changed;
}

static void slider_seed_int_analog(const SliderModel* m, ItemState* item) {
    item->analog_pos = m->logarithmic ? m->normalized : m->value;
    item->analog_min = m->min;
    item->analog_max = m->max;
    item->analog_log = m->logarithmic;
    item->analog_active = true;
}

static void slider_advance_int_linear(SliderModel* m, ItemState* item, double step_mult) {
    double next = item->analog_pos + m->step * step_mult;
    if (!isfinite(next)) {
        next = step_mult > 0.0 ? m->max : m->min;
    }
    item->analog_pos = clamp(next, m->min, m->max);
    m->value = item->analog_pos;
    m->normalized = clamp(inv_lerp_d(m->min, m->max, m->value), 0.0, 1.0);
    m->edit = SliderEdit_Value;
}

static void slider_apply_int_analog(SliderModel* m, ItemState* item, double step_mult) {
    if (!slider_can_nudge(m, step_mult)) {
        return;
    }
    if (m->edit == SliderEdit_Normalized) {
        slider_model_commit(m);
    }
    if (slider_analog_needs_reseed(m, item)) {
        slider_seed_int_analog(m, item);
    }
    if (m->logarithmic) {
        item->analog_pos = clamp(item->analog_pos + m->normalized_step * step_mult, 0.0, 1.0);
        slider_model_set_normalized(m, item->analog_pos);
        return;
    }
    slider_advance_int_linear(m, item, step_mult);
}

static void slider_clear_axis_nav(FlNavFrame* nav, bool vertical) {
    if (vertical) {
        nav->nav_up = false;
        nav->nav_down = false;
    } else {
        nav->nav_left = false;
        nav->nav_right = false;
    }
}

static double slider_positive_dt(float dt) {
    return (isfinite(dt) && dt > 0.0f) ? (double)dt : 0.0;
}

// Analog stick only; the D-pad is already handled by the nav keys.
static void slider_apply_gamepad(SliderModel* m, FlUiCtx* self, ItemState* item, bool vertical, bool is_int) {
    const GamepadState* gamepad = &self->input_state.gamepads[0];
    if (!gamepad->connected) {
        item->analog_active = false;
        return;
    }

    // Stick up = positive = increase value, so the Y axis is inverted.
    double axis = vertical ? -gamepad->axes[FlGamepadAxis_Left_Y] : gamepad->axes[FlGamepadAxis_Left_X];
    if (!(fabs(axis) > gamepad->dead_zone)) {
        item->analog_active = false;
        return;
    }

    slider_clear_axis_nav(&self->nav_frame, vertical);
    double step_mult = axis * (double)UI_SLIDER_ANALOG_SENSITIVITY * slider_positive_dt(self->delta_time);
    if (is_int) {
        slider_apply_int_analog(m, item, step_mult);
        return;
    }
    item->analog_active = false;
    slider_model_nudge(m, step_mult);
}

static void slider_apply_focused_input(SliderModel* m, FlUiCtx* self, ItemState* item, bool vertical, bool is_int) {
    slider_apply_keys(m, self, vertical);
    slider_apply_gamepad(m, self, item, vertical, is_int);
}

static void slider_header(FlString label, FlString value_str, FlColor text_color) {
    ui_layout_area(.sizing = { sizing_grow(0), sizing_fit() }, .direction = LayoutDirection_LeftToRight,
                   .child_alignment = ui_align(Left, Center)) {
        if (label.length > 0) {
            fl_text_styled(label, (FlTextConfig) { .valign = FlTextVAlign_Center, .color = text_color });
        }

        // Spacer
        ui_layout_area(.sizing = { sizing_grow(), sizing_fit() }) {}

        fl_text_styled(value_str, (FlTextConfig) { .valign = FlTextVAlign_Center, .color = text_color });
    }
}

static float slider_span(double usable_width, double fraction) {
    double width = usable_width * fraction;
    return width < 0.0 ? 0.0f : (float)width;
}

static void slider_track(const UiWidgetState* w, SliderGeometry g, double normalized) {
    FlColor track_unfilled = w->theme.surface.elevated;
    FlColor fill_color = ui_apply_state_color(w->theme.text.primary, w->item);
    FlColor thumb_color = ui_apply_state_color(w->theme.text.primary, w->item);

    float filled_width = slider_span(g.usable_width, normalized);
    float unfilled_width = slider_span(g.usable_width, 1.0 - normalized);

    ui_layout_area_id(w->id, .sizing = { sizing_grow(200, 1000), sizing_fixed(g.thumb_size) },
                      .direction = LayoutDirection_LeftToRight, .child_alignment = ui_align(Left, Center),
                      .color = UI_HIT_TEST_FILL(1)) {
        ui_layout_area(.sizing = { sizing_fixed(filled_width), sizing_fixed(g.track_height) },
                       .radius = fl_corner_radius_left(FlRadius_Full), .color = fill_color) {}

        ui_layout_area(.sizing = { sizing_fixed(g.thumb_size), sizing_fixed(g.thumb_size) },
                       .radius = corner_radius(FlRadius_Full), .color = thumb_color) {}

        ui_layout_area(.sizing = { sizing_fixed(unfilled_width), sizing_fixed(g.track_height) },
                       .radius = fl_corner_radius_right(FlRadius_Full), .color = track_unfilled) {}
    }
}

// Shared slider body. is_int only governs how the display value is formatted: int sliders apply the format
// string to the rounded integer (see ui_slider_format_value).
static FlSignal slider_impl(FlString label, SliderModel* m, FlSliderConfig cfg, bool is_int) {
    FlUiCtx* self = g_ui_ctx;

    // Slider is custom-coloured (track fill / thumb below).
    FlItemFlags flags = FlItemFlags_clickable | FlItemFlags_draggable | FlItemFlags_focusable
                        | FlItemFlags_scroll_target | FlItemFlags_hot_animation | FlItemFlags_active_animation
                        | FlItemFlags_focus_animation;
    UiWidgetState w = ui_widget_begin(label, cfg.widget, flags);
    SliderGeometry geometry = slider_geometry(self, cfg, w.item);

    slider_apply_pointer(m, w.signal, w.item, geometry);
    slider_apply_wheel(m, w.signal);
    if (w.signal.focused) {
        slider_apply_focused_input(m, self, w.item, cfg.vertical, is_int);
    } else {
        w.item->analog_active = false;
    }
    slider_model_commit(m);
    if (is_int && w.item->analog_active) {
        w.item->analog_last_int = slider_round_to_int(m->value, INT_MIN, INT_MAX);
    }

    FlString value_str = ui_slider_format_value(self->render_frame_allocator, cfg.format, m->value, is_int);
    FlColor text_color = cfg.widget.text_color.a > 0 ? cfg.widget.text_color : w.theme.text.primary;

    ui_layout_area(.sizing = { sizing_grow(0), sizing_fixed(FlWidgetHeight_LG) },
                   .direction = LayoutDirection_TopToBottom, .child_gap = FlSpacing_SM) {
        slider_header(label, value_str, text_color);
        slider_track(&w, geometry, m->normalized);
    }

    return w.signal;
}

#define UI_SLIDER_FORMAT_MAX_LEN 128u

static bool slider_scan_bounded_number(const char** cursor) {
    const char* p = *cursor;
    u32 value = 0;
    while (*p >= '0' && *p <= '9') {
        value = value * 10u + (u32)(*p - '0');
        if (value > 512u) {
            return false;
        }
        p++;
    }
    *cursor = p;
    return true;
}

static bool slider_scan_precision(const char** cursor) {
    const char* p = *cursor;
    if (*p != '.') {
        return true;
    }
    p++;
    if (!slider_scan_bounded_number(&p)) {
        return false;
    }
    *cursor = p;
    return true;
}

static bool slider_scan_conversion(const char** cursor, bool is_int) {
    const char* p = *cursor;
    // Match stb_sprintf's flag grammar: '0' terminates flag parsing, '#' is float-only, and 'F' is unsupported.
    p += strspn(p, is_int ? "-+ " : "-+# ");
    p += (*p == '0');
    if (!slider_scan_bounded_number(&p)) {
        return false;
    }
    if (!slider_scan_precision(&p)) {
        return false;
    }
    const char* allowed = is_int ? "di" : "eEfgG";
    if (*p == '\0') {
        return false;
    }
    if (strchr(allowed, *p) == nullptr) {
        return false;
    }
    *cursor = p + 1;
    return true;
}

static bool slider_format_has_valid_bounds(const char* format) {
    if (format == nullptr) {
        return false;
    }
    if (format[0] == '\0') {
        return false;
    }
    return strnlen(format, UI_SLIDER_FORMAT_MAX_LEN + 1) <= UI_SLIDER_FORMAT_MAX_LEN;
}

static bool slider_consume_percent(const char** cursor, bool is_int, bool* found) {
    const char* p = *cursor + 1;
    if (*p == '%') {
        *cursor = p + 1;
        return true;
    }
    if (*found) {
        return false;
    }
    if (!slider_scan_conversion(&p, is_int)) {
        return false;
    }
    *found = true;
    *cursor = p;
    return true;
}

bool ui_slider_format_is_valid(const char* format, bool is_int) {
    if (!slider_format_has_valid_bounds(format)) {
        return false;
    }
    const char* p = format;
    bool found = false;
    while (*p != '\0') {
        if (*p != '%') {
            p++;
            continue;
        }
        if (!slider_consume_percent(&p, is_int, &found)) {
            return false;
        }
    }
    return found;
}

FlString ui_slider_format_value(FlArena* arena, const char* format, double value, bool is_int) {
    const char* fallback = is_int ? "%d" : "%.2f";
    const char* safe_fmt = ui_slider_format_is_valid(format, is_int) ? format : fallback;
    if (is_int) {
        return fl_sprintf_arena(arena, safe_fmt, slider_round_to_int(value, INT_MIN, INT_MAX));
    }
    return fl_sprintf_arena(arena, safe_fmt, value);
}

FlSignal fl_slider_float_impl(FlString label, float* value, float min, float max, FlSliderConfig cfg) {
    SliderModel m = slider_model_new((double)(*value), (double)min, (double)max, cfg);
    FlSignal signal = slider_impl(label, &m, cfg, false);
    if (m.range_kind != SliderRange_Invalid || !isfinite(*value)) {
        *value = (float)m.value;
    }
    return signal;
}

FlSignal fl_slider_int_impl(FlString label, int32_t* value, int32_t min, int32_t max, FlSliderConfig cfg) {
    SliderModel m = slider_model_new((double)(*value), (double)min, (double)max, cfg);
    slider_model_set_min_step(&m, 1.0);
    FlSignal signal = slider_impl(label, &m, cfg, true);
    if (m.range_kind != SliderRange_Invalid) {
        *value = slider_round_to_int(m.value, min, max);
    }
    return signal;
}
