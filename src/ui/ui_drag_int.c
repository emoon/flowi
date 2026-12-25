// DragInt widget: Blender-style integer scrub field with hidden-cursor drag, Shift scaling, hover steppers,
// keyboard Up/Down stepping, range fill bar, and click-to-edit inline TextInput with Escape revert.

#include "ui.h"
#include "input_actions.h"
#include "layout.h"
#include "painter.h"
#include "ui_color_utils.h"
#include "ui_private.h"
#include "ui_text_input.h"
#include "ui_tokens.h"
#include "ui_variant_helpers.h"
#include "ui_widget_internal.h"
#include <core/core.h>
#include <core/math.h>
#include <core/sprintf.h>
#include <core/string.h>
#include <flowi/ui/cursor.h>
#include <flowi/ui/drag_int.h>
#include <limits.h>
#include <math.h>

#define UI_DRAG_INT_FORMAT_MAX_LEN 128u

static const float UI_DRAG_INT_DEFAULT_SPEED = 1.0f;
static const float UI_DRAG_INT_DEFAULT_SHIFT_SCALE = 0.1f;
static const float UI_DRAG_INT_MIN_STEPPER_W = 14.0f;
static const float UI_DRAG_INT_MAX_STEPPER_W = 22.0f;
static const float UI_DRAG_INT_MIN_WIDTH_FOR_STEPPERS = 36.0f;
static const u32 UI_DRAG_INT_EDIT_MAX_LEN = 16u;
static const i64 UI_DRAG_INT_KEY_SHIFT_MULT = 10;

typedef struct DragIntRange {
    i32 min_val;
    i32 max_val;
    i64 step;
    double speed;
    double shift_scale;
    bool valid;
    bool nonempty;
} DragIntRange;

typedef struct DragIntBox {
    FlLayoutSizing sizing;
    float width;
    float height;
    float radius;
    u16 border_width;
    float stepper_width;
    bool show_steppers;
} DragIntBox;

typedef struct DragIntContext {
    FlUiCtx* ui;
    FlString label;
    i32* value;
    i32 incoming_value;
    DragIntRange range;
    FlDragIntConfig cfg;
    FlLayoutId body_id;
    u32 body_clay_id;
    DragIntBox box;
    FlThemeColors theme;
} DragIntContext;

typedef struct DragIntSignals {
    FlSignal body;
    FlSignal dec;
    FlSignal inc;
    FlLayoutId dec_id;
    FlLayoutId inc_id;
} DragIntSignals;

static float drag_int_positive_or(float value, float fallback, float max_value) {
    if (value > 0.0f && isfinite(value)) {
        return min(value, max_value);
    }
    return fallback;
}

static double drag_int_positive_double_or(float value, float fallback) {
    if (value > 0.0f && isfinite(value)) {
        return (double)value;
    }
    return (double)fallback;
}

static float drag_int_size_height(FlWidgetSize size) {
    if (size == FlWidgetSize_MD) {
        return (float)FlWidgetHeight_MD;
    }
    if (size == FlWidgetSize_LG) {
        return (float)FlWidgetHeight_LG;
    }
    return (float)FlWidgetHeight_SM;
}

static DragIntRange drag_int_resolve_range(i32 min_val, i32 max_val, const FlDragIntConfig* cfg) {
    return (DragIntRange) {
        .min_val = min_val,
        .max_val = max_val,
        .step = cfg->step > 0 ? (i64)cfg->step : 1,
        .speed = drag_int_positive_double_or(cfg->speed, UI_DRAG_INT_DEFAULT_SPEED),
        .shift_scale = drag_int_positive_double_or(cfg->shift_scale, UI_DRAG_INT_DEFAULT_SHIFT_SCALE),
        .valid = min_val <= max_val,
        .nonempty = min_val < max_val,
    };
}

static float drag_int_resolve_stepper_width(float width, float height) {
    const float raw = clamp(floorf(height * 0.6f), UI_DRAG_INT_MIN_STEPPER_W, UI_DRAG_INT_MAX_STEPPER_W);
    if (width > 0.0f && width < raw * 3.0f) {
        return floorf(width / 3.0f);
    }
    return raw;
}

static DragIntBox drag_int_resolve_box(const FlDragIntConfig* cfg) {
    const float max_u16 = 65535.0f;
    const float width = drag_int_positive_or(cfg->width, 0.0f, max_u16);
    const float height = drag_int_positive_or(cfg->height, drag_int_size_height(cfg->widget.size), max_u16);
    const float radius = drag_int_positive_or(cfg->corner_radius, (float)FlRadius_SM, max_u16);
    const u16 border_width = (u16)drag_int_positive_or(cfg->border_width, (float)FlBorderWidth_Medium, max_u16);
    const bool narrow = width > 0.0f && width < UI_DRAG_INT_MIN_WIDTH_FOR_STEPPERS;
    const FlLayoutSizingAxis width_axis = width > 0.0f ? sizing_fixed(width) : sizing_grow(0);

    return (DragIntBox) {
        .sizing = { width_axis, sizing_fixed(height) },
        .width = width,
        .height = height,
        .radius = radius,
        .border_width = border_width,
        .stepper_width = drag_int_resolve_stepper_width(width, height),
        .show_steppers = !cfg->hide_steppers && !narrow,
    };
}

static i32 drag_int_clamp_only(i32 value, const DragIntRange* range) {
    return range->valid ? clamp(value, range->min_val, range->max_val) : value;
}

static i32 drag_int_clamp_i64(i64 value, const DragIntRange* range) {
    if (value <= (i64)range->min_val) {
        return range->min_val;
    }
    if (value >= (i64)range->max_val) {
        return range->max_val;
    }
    return (i32)value;
}

static i32 drag_int_clamp_and_snap(i64 raw, const DragIntRange* range) {
    if (raw <= (i64)range->min_val) {
        return range->min_val;
    }
    if (raw >= (i64)range->max_val) {
        return range->max_val;
    }
    if (range->step <= 1) {
        return (i32)raw;
    }

    const i64 half = range->step / 2;
    const i64 q = raw >= 0 ? (raw + half) / range->step : -((-raw + half) / range->step);
    return drag_int_clamp_i64(q * range->step, range);
}

static i64 drag_int_floor_div(i64 a, i64 b) {
    return a >= 0 ? a / b : -((-a + b - 1) / b);
}

static i64 drag_int_ceil_div(i64 a, i64 b) {
    return a >= 0 ? (a + b - 1) / b : a / b;
}

static i32 drag_int_step_grid(i32 prev, i64 step_count, const DragIntRange* range) {
    const i64 step = range->step;
    const i64 q = step_count > 0 ? drag_int_ceil_div((i64)prev + 1, step) + (step_count - 1)
                                 : drag_int_floor_div((i64)prev - 1, step) + (step_count + 1);
    return drag_int_clamp_i64(q * step, range);
}

static bool drag_int_parse_value(FlString text, const DragIntRange* range, bool snap, i32* out_value) {
    if (!range->valid) {
        return false;
    }
    const StringParseResultI64 parsed = fl_string_parse_i64(text);
    if (parsed.status == StringParseStatus_Success) {
        *out_value = snap ? drag_int_clamp_and_snap(parsed.value, range) : drag_int_clamp_i64(parsed.value, range);
        return true;
    }
    if (parsed.status == StringParseStatus_Overflow) {
        *out_value = range->max_val;
        return true;
    }
    if (parsed.status == StringParseStatus_Underflow) {
        *out_value = range->min_val;
        return true;
    }
    return false;
}

static bool drag_int_format_copy_cstr(FlString format, char out[UI_DRAG_INT_FORMAT_MAX_LEN + 1]) {
    if (format.data == nullptr || format.length == 0) {
        return false;
    }
    if (format.length > UI_DRAG_INT_FORMAT_MAX_LEN) {
        return false;
    }
    for_count(i, format.length) {
        if (format.data[i] == '\0') {
            return false;
        }
        out[i] = format.data[i];
    }
    out[format.length] = '\0';
    return true;
}

static char* drag_int_find_conversion(char* fmt) {
    for (char* p = fmt; *p != '\0'; p++) {
        if (*p != '%') {
            continue;
        }
        if (p[1] == '%') {
            p++;
            continue;
        }
        return p + 1;
    }
    return nullptr;
}

static void drag_int_strip_plus_flag(char* fmt) {
    char* dst = drag_int_find_conversion(fmt);
    if (dst == nullptr) {
        return;
    }
    const char* src = dst;
    while (*src != '\0' && strchr("-+ ", *src) != nullptr) {
        if (*src != '+') {
            *dst++ = *src;
        }
        src++;
    }
    if (dst != src) {
        memmove(dst, src, strlen(src) + 1);
    }
}

FlString ui_drag_int_format_value(FlArena* arena, FlString format, i32 value) {
    char fmt_buf[UI_DRAG_INT_FORMAT_MAX_LEN + 1];
    char* cfmt = drag_int_format_copy_cstr(format, fmt_buf) ? fmt_buf : nullptr;
    if (value == 0 && ui_slider_format_is_valid(cfmt, true)) {
        drag_int_strip_plus_flag(cfmt);
    }
    return ui_slider_format_value(arena, cfmt, (double)value, true);
}

static void drag_int_clear_edit_state(UiDragIntState* di) {
    di->edit_widget_id = 0;
    di->edit_had_focus = false;
    di->edit_dirty = false;
}

static void drag_int_release_hidden_capture(FlUiCtx* ctx, bool schedule_warp) {
    UiDragIntState* di = &ctx->drag_int;
    if (di->drag_widget_id == 0) {
        return;
    }
    const u32 owner_id = di->drag_widget_id;
    di->drag_widget_id = 0;
    di->drag_accum = 0.0;

    ui_hidden_drag_end(ctx, schedule_warp);
    if (ctx->active_id == owner_id) {
        ctx->active_id = 0;
    }
}

static bool drag_int_stale_or_unfocused(const FlUiCtx* ctx, u64 last_frame) {
    return last_frame != ctx->frame_counter || !ctx->input_state.window_focused;
}

void ui_drag_int_end_frame(FlUiCtx* ctx) {
    UiDragIntState* di = &ctx->drag_int;
    if (di->press_widget_id != 0 && drag_int_stale_or_unfocused(ctx, di->press_frame)) {
        di->press_widget_id = 0;
    }
    if (di->drag_widget_id != 0 && drag_int_stale_or_unfocused(ctx, di->drag_last_frame)) {
        drag_int_release_hidden_capture(ctx, /*schedule_warp=*/true);
    }
    if (di->edit_widget_id != 0 && di->edit_last_frame != ctx->frame_counter) {
        drag_int_clear_edit_state(di);
    }
}

void ui_drag_int_teardown(FlUiCtx* ctx) {
    drag_int_release_hidden_capture(ctx, /*schedule_warp=*/false);
    UiDragIntState* di = &ctx->drag_int;
    di->press_widget_id = 0;
    drag_int_clear_edit_state(di);
    if (di->edit_input != nullptr) {
        ui_text_input_destroy(di->edit_input);
        di->edit_input = nullptr;
    }
}

static bool drag_int_shift_held(const FlUiCtx* ctx) {
    return (ctx->input_state.keyboard.modifiers & FlKeyModifier_Shift) != 0;
}

static bool drag_int_cancel_pressed(FlUiCtx* ctx) {
    return ui_key_pressed(FlKey_Escape) || ui_action_pressed(ctx, FlAction_Cancel);
}

static bool drag_int_mouse_released(const FlUiCtx* ctx) {
    return ctx->mouse_released_this_frame || !ctx->input_state.mouse.buttons[FlMouseButton_Left];
}

static float drag_int_raw_dx_logical(const FlUiCtx* ctx) {
    return ui_to_logical(ctx, ctx->input_state.mouse.raw_delta_x_cached, 0.0f).x;
}

static bool drag_int_can_scrub_dx(const DragIntRange* range, float dx) {
    return range->nonempty && isfinite(dx) && dx != 0.0f;
}

static double drag_int_scaled_delta(const DragIntContext* d, float dx) {
    const double mult = drag_int_shift_held(d->ui) ? d->range.shift_scale : 1.0;
    return (double)dx * d->range.speed * mult;
}

static void drag_int_apply_drag_delta(const DragIntContext* d, UiDragIntState* di, float dx) {
    if (!drag_int_can_scrub_dx(&d->range, dx)) {
        return;
    }
    const double min_delta = (double)d->range.min_val - (double)di->drag_start_value;
    const double max_delta = (double)d->range.max_val - (double)di->drag_start_value;
    di->drag_accum = clamp(di->drag_accum + drag_int_scaled_delta(d, dx), min_delta, max_delta);

    const i64 candidate = (i64)di->drag_start_value + (i64)llround(di->drag_accum);
    *d->value = drag_int_clamp_and_snap(candidate, &d->range);
}

static float drag_int_read_motion_dx(const FlUiCtx* ctx) {
    const float raw_dx = ui_mouse_drag_delta().x;
    if (raw_dx != 0.0f) {
        return ui_to_logical(ctx, raw_dx, 0.0f).x;
    }
    return ui_mouse_delta().x;
}

static void drag_int_start_drag(const DragIntContext* d, UiDragIntState* di, float initial_dx) {
    di->press_widget_id = 0;
    di->drag_widget_id = d->body_clay_id;
    di->drag_start_value = *d->value;
    di->drag_accum = 0.0;
    di->drag_last_frame = d->ui->frame_counter;

    ui_hidden_drag_begin(d->ui, 1.0f, di->press_mouse_pos);
    drag_int_apply_drag_delta(d, di, initial_dx);
}

static void drag_int_commit_flick(const DragIntContext* d, UiDragIntState* di, float dx, FlDragIntResult* res) {
    di->press_widget_id = 0;
    if (drag_int_can_scrub_dx(&d->range, dx)) {
        const double min_delta = (double)d->range.min_val - (double)*d->value;
        const double max_delta = (double)d->range.max_val - (double)*d->value;
        const double clamped_delta = clamp(drag_int_scaled_delta(d, dx), min_delta, max_delta);
        const i64 candidate = (i64)*d->value + (i64)llround(clamped_delta);
        *d->value = drag_int_clamp_and_snap(candidate, &d->range);
    }
    res->committed = true;
}

static void drag_int_begin_edit(const DragIntContext* d, UiDragIntState* di) {
    if (di->edit_input == nullptr) {
        di->edit_input = ui_text_input_create(64);
    }
    const FlString initial = fl_sprintf_arena(d->ui->render_frame_allocator, "%d", *d->value);
    ui_text_input_set_text(di->edit_input, initial);
    ui_text_input_request_focus(di->edit_input, /*select_all=*/true);

    di->edit_widget_id = d->body_clay_id;
    di->edit_had_focus = false;
    di->edit_dirty = false;
    di->edit_start_value = *d->value;
    di->edit_last_frame = d->ui->frame_counter;
}

static bool drag_int_edit_was_modified(const DragIntContext* d, const UiDragIntState* di, FlString text) {
    if (di->edit_dirty) {
        return true;
    }
    const FlString initial = fl_sprintf_arena(d->ui->render_frame_allocator, "%d", di->edit_start_value);
    return !fl_string_equals(text, initial);
}

static void drag_int_commit_edit_text(const DragIntContext* d, UiDragIntState* di, bool force_commit,
                                      FlDragIntResult* res) {
    const FlString text = ui_text_input_get_text(di->edit_input);
    if (!force_commit && !drag_int_edit_was_modified(d, di, text)) {
        *d->value = drag_int_clamp_only(di->edit_start_value, &d->range);
        return;
    }
    i32 parsed = di->edit_start_value;
    if (drag_int_parse_value(text, &d->range, /*snap=*/true, &parsed)) {
        *d->value = parsed;
        res->committed = true;
    } else {
        *d->value = drag_int_clamp_only(di->edit_start_value, &d->range);
        res->cancelled = true;
    }
}

static bool drag_int_edit_blurred(const UiDragIntState* di, const FlUiCtx* ctx, FlSignal ti_sig, u32 edit_clay_id) {
    if (di->edit_had_focus && !ti_sig.focused) {
        return true;
    }
    if (ctx->mouse_pressed_this_frame && !ti_sig.hovered) {
        return di->edit_had_focus;
    }
    return !ti_sig.focused && ctx->focused_id != edit_clay_id;
}

static void drag_int_handoff_focus_to_body(const DragIntContext* d) {
    FlUiCtx* ctx = d->ui;
    if (d->cfg.widget.focusable == FlFocusable_No) {
        ctx->focused_id = 0;
        return;
    }
    if (ctx->focus_order != nullptr && ctx->focus_order_count < ctx->focus_order_capacity) {
        ctx->focus_order[ctx->focus_order_count++] = d->body_clay_id;
    }
    ctx->focused_id = d->body_clay_id;
}

static void drag_int_clear_item_capture(FlUiCtx* ui, u32 clay_id) {
    if (ui->hot_id == clay_id) {
        ui->hot_id = 0;
    }
    if (ui->active_id == clay_id) {
        ui->active_id = 0;
    }
    if (ui->focused_id == clay_id) {
        ui->focused_id = 0;
    }
    ItemState* item = hashmap_get(&ui->shared->item_state, clay_id);
    if (item != nullptr) {
        item->state.focused = false;
        item->state.focused_t = 0.0f;
    }
}

static void drag_int_cancel_edit(const DragIntContext* d, UiDragIntState* di, u32 edit_clay_id, FlDragIntResult* res) {
    *d->value = drag_int_clamp_only(di->edit_start_value, &d->range);
    drag_int_clear_item_capture(d->ui, edit_clay_id);
    di->edit_input->was_focused_last_frame = false;
    di->edit_input->snapshot.valid = false;
    di->edit_input->last_synced.valid = false;
    res->signal.focused = false;
    res->signal.text_changed = false;
    res->signal.cancelled = true;
    res->cancelled = true;
    drag_int_clear_edit_state(di);
}

static bool drag_int_edit_cancelled(FlUiCtx* ui, FlSignal ti_sig) {
    return ti_sig.cancelled || drag_int_cancel_pressed(ui);
}

static void drag_int_blur_edit(const DragIntContext* d, UiDragIntState* di, u32 edit_clay_id, FlDragIntResult* res) {
    if (d->ui->focused_id == edit_clay_id) {
        d->ui->focused_id = 0;
    }
    drag_int_commit_edit_text(d, di, /*force_commit=*/false, res);
    drag_int_clear_edit_state(di);
}

static void drag_int_finish_edit(const DragIntContext* d, UiDragIntState* di, FlSignal ti_sig, u32 edit_clay_id,
                                 FlDragIntResult* res) {
    res->signal = ti_sig;
    di->edit_had_focus = di->edit_had_focus || ti_sig.focused;
    di->edit_dirty = di->edit_dirty || ti_sig.text_changed;

    if (drag_int_edit_cancelled(d->ui, ti_sig)) {
        drag_int_cancel_edit(d, di, edit_clay_id, res);
        return;
    }
    if (ti_sig.submitted) {
        drag_int_commit_edit_text(d, di, /*force_commit=*/true, res);
        drag_int_clear_edit_state(di);
        drag_int_handoff_focus_to_body(d);
        return;
    }
    if (drag_int_edit_blurred(di, d->ui, ti_sig, edit_clay_id)) {
        drag_int_blur_edit(d, di, edit_clay_id, res);
        return;
    }

    res->editing = true;
    if (ti_sig.hovered) {
        fl_cursor_set((FlCursor) { .shape = FlCursorShape_Text });
    }
}

static FlLayoutId drag_int_edit_id(u32 body_clay_id) {
    return (FlLayoutId) { .name = FL_S("drag_int_edit"), .id = (i32)ui_item_id_seed(body_clay_id, 3u) };
}

static i64 drag_int_read_arrow_step(FlUiCtx* ctx) {
    const i64 mult = drag_int_shift_held(ctx) ? UI_DRAG_INT_KEY_SHIFT_MULT : 1;
    const bool step_up = fl_nav_up_pressed() || ui_key_pressed(FlKey_Up);
    const bool step_down = fl_nav_down_pressed() || ui_key_pressed(FlKey_Down);
    fl_consume_nav_up();
    fl_consume_nav_down();
    if (step_up) {
        return mult;
    }
    return step_down ? -mult : 0;
}

static bool drag_int_edit_can_step(const DragIntContext* d, u32 edit_clay_id) {
    if (!d->range.nonempty || d->ui->focused_id != edit_clay_id) {
        return false;
    }
    if (drag_int_cancel_pressed(d->ui)) {
        return false;
    }
    return !ui_key_pressed(FlKey_Enter) && !ui_key_pressed(FlKey_Kp_Enter);
}

static void drag_int_step_edit_draft(const DragIntContext* d, UiDragIntState* di, u32 edit_clay_id,
                                     const FlTextInputConfig* ti_cfg) {
    if (!drag_int_edit_can_step(d, edit_clay_id)) {
        return;
    }
    const i64 step_count = drag_int_read_arrow_step(d->ui);
    if (step_count == 0) {
        return;
    }
    if (d->ui->text_input_this_frame.length > 0) {
        if (ui_text_input_paste(di->edit_input, ti_cfg, d->ui->text_input_this_frame)) {
            di->edit_dirty = true;
        }
        d->ui->text_input_this_frame = (FlString) { 0 };
    }
    const FlString cur = ui_text_input_get_text(di->edit_input);
    i32 base = drag_int_clamp_only(*d->value, &d->range);
    drag_int_parse_value(cur, &d->range, /*snap=*/false, &base);
    const i32 next = drag_int_step_grid(base, step_count, &d->range);
    const FlString text = fl_sprintf_arena(d->ui->render_frame_allocator, "%d", next);
    if (!fl_string_equals(cur, text)) {
        ui_text_input_set_text(di->edit_input, text);
        di->edit_dirty = true;
    }
}

static FlDragIntResult drag_int_run_edit(const DragIntContext* d, UiDragIntState* di, bool just_entered) {
    FlDragIntResult res = { 0 };
    di->edit_last_frame = d->ui->frame_counter;
    ui_track_element(d->body_id);

    const FlLayoutId edit_id = drag_int_edit_id(d->body_clay_id);
    const u32 edit_clay_id = ui_layout_id_to_clay_id(edit_id);
    const FlTextInputConfig ti_cfg = {
        .max_length = UI_DRAG_INT_EDIT_MAX_LEN,
        .allowed_chars = FL_S("0123456789+-"),
        .borderless = true,
        .revert_on_cancel = true,
        .widget = { .id_index = edit_id.id },
    };
    if (!just_entered) {
        drag_int_step_edit_draft(d, di, edit_clay_id, &ti_cfg);
    }
    const FlColor bg = ui_hit_testable(d->theme.surface.elevated, 1);
    FlSignal ti_sig = { 0 };

    ui_layout_area_id(d->body_id, .sizing = d->box.sizing, .direction = LayoutDirection_LeftToRight,
                      .child_alignment = ui_align(Left, Center), .padding = fl_padding_hv(FlSpacing_SM, 0),
                      .radius = corner_radius(d->box.radius), .color = bg,
                      .border = fl_border(d->theme.border.focus, d->box.border_width)) {
        ti_sig = ui_text_input(edit_id.name, di->edit_input, ti_cfg);
    }

    if (just_entered) {
        res.signal = ti_sig;
        res.signal.submitted = false;
        res.signal.cancelled = false;
        res.editing = true;
        res.changed = *d->value != d->incoming_value;
        return res;
    }

    drag_int_finish_edit(d, di, ti_sig, edit_clay_id, &res);
    res.changed = *d->value != d->incoming_value;
    return res;
}

static bool drag_int_crossed_threshold(const DragIntContext* d, UiDragIntState* di, float* out_dx) {
    const FlUiCtx* ctx = d->ui;
    const FlVec2 delta = ui_to_logical(ctx, ctx->input_state.mouse.x - di->press_mouse_pos.x,
                                       ctx->input_state.mouse.y - di->press_mouse_pos.y);
    const float dist_sqr = delta.x * delta.x + delta.y * delta.y;
    const float thresh_sqr = UI_MOUSE_DRAG_THRESHOLD * UI_MOUSE_DRAG_THRESHOLD;

    di->press_raw_dx += drag_int_raw_dx_logical(ctx);
    if (fabsf(di->press_raw_dx) > UI_MOUSE_DRAG_THRESHOLD) {
        *out_dx = di->press_raw_dx;
        return true;
    }
    if (dist_sqr > thresh_sqr) {
        *out_dx = delta.x;
        return true;
    }
    return false;
}

static void drag_int_record_press(const DragIntContext* d, UiDragIntState* di, FlSignal body_sig) {
    if (!body_sig.pressed || d->body_clay_id == 0) {
        return;
    }
    const FlUiCtx* ctx = d->ui;
    di->press_widget_id = d->body_clay_id;
    di->press_mouse_pos = (FlVec2) { ctx->input_state.mouse.x, ctx->input_state.mouse.y };
    di->press_raw_dx = 0.0f;
    di->press_frame = ctx->frame_counter;
}

static bool drag_int_can_enter_edit(const DragIntContext* d) {
    return !d->cfg.no_inline_edit && d->range.valid;
}

static void drag_int_finish_press_release(const DragIntContext* d, UiDragIntState* di, bool hovered, bool* out_edit) {
    di->press_widget_id = 0;
    if (hovered && drag_int_can_enter_edit(d)) {
        *out_edit = true;
    }
}

static bool drag_int_update_press(const DragIntContext* d, UiDragIntState* di, FlSignal body_sig, FlDragIntResult* res,
                                  bool* out_edit) {
    if (!d->ui->input_state.window_focused) {
        di->press_widget_id = di->press_widget_id == d->body_clay_id ? 0 : di->press_widget_id;
        return false;
    }
    drag_int_record_press(d, di, body_sig);
    if (di->press_widget_id == 0 || di->press_widget_id != d->body_clay_id) {
        return false;
    }
    di->press_frame = d->ui->frame_counter;

    const bool released = drag_int_mouse_released(d->ui);
    float initial_dx = 0.0f;
    if (drag_int_crossed_threshold(d, di, &initial_dx)) {
        if (released) {
            drag_int_commit_flick(d, di, initial_dx, res);
        } else {
            drag_int_start_drag(d, di, initial_dx);
        }
        return true;
    }
    if (released) {
        drag_int_finish_press_release(d, di, body_sig.hovered, out_edit);
    }
    return false;
}

static void drag_int_update_active_drag(const DragIntContext* d, UiDragIntState* di, FlDragIntResult* res) {
    FlUiCtx* ctx = d->ui;
    di->drag_last_frame = ctx->frame_counter;

    if (drag_int_cancel_pressed(ctx)) {
        *d->value = drag_int_clamp_only(di->drag_start_value, &d->range);
        drag_int_release_hidden_capture(ctx, /*schedule_warp=*/true);
        res->cancelled = true;
        return;
    }

    if (!ctx->input_state.window_focused) {
        drag_int_release_hidden_capture(ctx, /*schedule_warp=*/true);
        res->committed = true;
        return;
    }

    drag_int_apply_drag_delta(d, di, drag_int_read_motion_dx(ctx));

    if (drag_int_mouse_released(ctx)) {
        drag_int_release_hidden_capture(ctx, /*schedule_warp=*/true);
        res->committed = true;
        res->signal.released = true;
    }
}

static void drag_int_set_value(const DragIntContext* d, i32 next, FlDragIntResult* res) {
    if (next != *d->value) {
        *d->value = next;
        res->committed = true;
    }
}

static void drag_int_apply_step(const DragIntContext* d, i64 step_count, FlDragIntResult* res) {
    if (!d->range.nonempty || step_count == 0) {
        return;
    }
    drag_int_set_value(d, drag_int_step_grid(*d->value, step_count, &d->range), res);
}

static void drag_int_apply_keyboard(const DragIntContext* d, FlSignal body_sig, FlDragIntResult* res, bool* out_edit) {
    if (!body_sig.focused || !d->range.valid) {
        return;
    }
    if (body_sig.activated && !d->cfg.no_inline_edit) {
        *out_edit = true;
        return;
    }
    if (ui_key_pressed(FlKey_Home)) {
        drag_int_set_value(d, d->range.min_val, res);
        return;
    }
    if (ui_key_pressed(FlKey_End)) {
        drag_int_set_value(d, d->range.max_val, res);
        return;
    }
    drag_int_apply_step(d, drag_int_read_arrow_step(d->ui), res);
}

static FlVec2 drag_int_logical_size(const DragIntContext* d, const ItemState* item) {
    if (item != nullptr && item->state.found) {
        return ui_to_logical(d->ui, item->state.size.x, item->state.size.y);
    }
    return (FlVec2) { d->box.width, d->box.height };
}

static double drag_int_fill_fraction(const DragIntContext* d) {
    if (!d->cfg.show_fill || !d->range.nonempty) {
        return 0.0;
    }
    const double span = (double)d->range.max_val - (double)d->range.min_val;
    return clamp(((double)*d->value - (double)d->range.min_val) / span, 0.0, 1.0);
}

static void drag_int_draw_fill(const DragIntContext* d, const ItemState* item) {
    const double frac = drag_int_fill_fraction(d);
    if (frac <= 0.0) {
        return;
    }

    const FlVec2 size = drag_int_logical_size(d, item);
    const float inset = (float)d->box.border_width;
    const float inner_w = fmaxf(0.0f, size.x - inset * 2.0f);
    const float inner_h = fmaxf(0.0f, size.y - inset * 2.0f);
    const float fill_w = (float)((double)inner_w * frac);
    if (fill_w <= 0.0f || inner_h <= 0.0f) {
        return;
    }

    const FlColor base_fill = d->cfg.fill_color.a > 0 ? d->cfg.fill_color : d->theme.surface.selected;
    const FlColor fill_color = d->cfg.disabled ? ui_color_with_alpha(base_fill, (u8)(base_fill.a / 3)) : base_fill;
    const float inner_r = fmaxf(d->box.radius - inset, 0.0f);
    painter_rect_rounded(d->ui->painter, (FlRect) { inset, inset, fill_w, inner_h }, inner_r, fill_color);
}

static void drag_int_draw_arrow(bool right, float box_w, float box_h, FlColor color) {
    const float side = min(box_w, box_h);
    const int steps = clamp((int)floorf(side * 0.2f), 2, 5);
    const float depth = (float)steps;
    const float left = fmaxf(0.0f, floorf((box_w - depth) * 0.5f));
    const float top = fmaxf(0.0f, floorf(box_h * 0.5f) - depth);

    FlColoredRect bars[5];
    for_count(i, steps) {
        const float offset = (float)i;
        const float col_x = right ? (left + offset) : (left + depth - 1.0f - offset);
        const float span = (depth - offset) * 2.0f;
        bars[i] = (FlColoredRect) {
            .x = col_x,
            .y = top + offset,
            .w = 1.0f,
            .h = span,
            .color = color,
        };
    }
    painter_rects(g_ui_ctx->painter, bars, (u32)steps);
}

static void drag_int_draw_stepper(const DragIntContext* d, FlLayoutId id, bool right, bool visible, FlSignal sig) {
    FlColor bg = UI_HIT_TEST_FILL(1);
    if (visible && sig.hovered) {
        bg = ui_hit_testable(d->theme.interactive.hover, 1);
    }
    const float inner_r = max(d->box.radius - (float)d->box.border_width, 0.0f);
    const FlCornerRadius radius = right ? fl_corner_radius_right(inner_r) : fl_corner_radius_left(inner_r);
    ui_layout_area_id(id, .sizing = { sizing_fixed(d->box.stepper_width), sizing_grow() },
                      .child_alignment = ui_align(Center, Center), .radius = radius, .color = bg) {
        if (visible) {
            const FlColor arrow_color = sig.hovered ? d->theme.text.primary : d->theme.text.secondary;
            drag_int_draw_arrow(right, d->box.stepper_width, d->box.height - (float)d->box.border_width * 2.0f,
                                arrow_color);
        }
    }
}

static FlColor drag_int_resolve_text_color(const DragIntContext* d, FlColor fallback) {
    if (d->cfg.disabled) {
        return d->theme.interactive.disabled;
    }
    return d->cfg.widget.text_color.a > 0 ? d->cfg.widget.text_color : fallback;
}

static void drag_int_draw_content(const DragIntContext* d, FlColor text_color) {
    const FlString value_str = ui_drag_int_format_value(d->ui->render_frame_allocator, d->cfg.format, *d->value);
    const FlLayoutAlignmentX align_x = d->label.length > 0 ? LayoutAlignmentX_Left : LayoutAlignmentX_Center;
    const u16 pad_h = d->box.show_steppers ? (u16)FlSpacing_XS : (u16)FlSpacing_SM;
    const FlColor label_color = drag_int_resolve_text_color(d, d->theme.text.secondary);

    ui_layout_area(.sizing = { sizing_grow(0), sizing_grow() }, .direction = LayoutDirection_LeftToRight,
                   .child_alignment = { .x = align_x, .y = LayoutAlignmentY_Center },
                   .padding = fl_padding_hv(pad_h, 0), .child_gap = FlSpacing_XS) {
        if (d->label.length > 0) {
            ui_text_styled_impl(d->label, (FlTextConfig) { .font_size = d->cfg.font_size,
                                                           .color = label_color,
                                                           .valign = FlTextVAlign_Center,
                                                           .no_wrap = true });
            ui_layout_area(.sizing = { sizing_grow(0), sizing_fit() }) {}
        }
        ui_text_styled_impl(value_str, (FlTextConfig) { .font_size = d->cfg.font_size,
                                                        .color = text_color,
                                                        .valign = FlTextVAlign_Center,
                                                        .no_wrap = true });
    }
}

static void drag_int_update_cursor(const DragIntSignals* sigs, bool dragging) {
    if (dragging || sigs->body.hovered) {
        fl_cursor_set((FlCursor) { .shape = FlCursorShape_ResizeH });
    } else if (sigs->dec.hovered || sigs->inc.hovered) {
        fl_cursor_set((FlCursor) { .shape = FlCursorShape_Hand });
    }
}

static DragIntContext drag_int_init_ctx(FlString label, i32* value, i32 min_val, i32 max_val, FlDragIntConfig cfg) {
    FlUiCtx* ui = g_ui_ctx;
    const FlLayoutId body_id = resolve_widget_id(label, cfg.widget.id_override, cfg.widget.id_index);
    FlThemeColors scratch;
    const FlThemeColors* theme = ui_resolve_widget_theme(ui, cfg.widget.theme_override, &scratch);

    return (DragIntContext) {
        .ui = ui,
        .label = label,
        .value = value,
        .incoming_value = *value,
        .range = drag_int_resolve_range(min_val, max_val, &cfg),
        .cfg = cfg,
        .body_id = body_id,
        .body_clay_id = ui_layout_id_to_clay_id(body_id),
        .box = drag_int_resolve_box(&cfg),
        .theme = *theme,
    };
}

static FlLayoutId drag_int_stepper_id(u32 body_clay_id, bool right) {
    return (FlLayoutId) {
        .name = right ? FL_S("drag_int_inc") : FL_S("drag_int_dec"),
        .id = (i32)ui_item_id_seed(body_clay_id, right ? 2u : 1u),
    };
}

static FlSignal drag_int_stepper_behavior(const DragIntContext* d, FlLayoutId id) {
    const FlItemFlags flags = FlItemFlags_clickable | FlItemFlags_hot_animation | FlItemFlags_active_animation;
    const FlWidgetConfig child_cfg = { .focusable = FlFocusable_No };
    return d->box.show_steppers ? ui_item_behavior(id, flags, child_cfg) : (FlSignal) { 0 };
}

static DragIntSignals drag_int_poll_signals(const DragIntContext* d) {
    const FlLayoutId dec_id = drag_int_stepper_id(d->body_clay_id, /*right=*/false);
    const FlLayoutId inc_id = drag_int_stepper_id(d->body_clay_id, /*right=*/true);
    return (DragIntSignals) {
        .body = ui_item_behavior(d->body_id, STANDARD_WIDGET_FLAGS, d->cfg.widget),
        .dec = drag_int_stepper_behavior(d, dec_id),
        .inc = drag_int_stepper_behavior(d, inc_id),
        .dec_id = dec_id,
        .inc_id = inc_id,
    };
}

static bool drag_int_owns_id(u32 stored_id, u32 clay_id) {
    return stored_id != 0 && stored_id == clay_id;
}

static void drag_int_dispatch_idle(const DragIntContext* d, const DragIntSignals* sigs, FlDragIntResult* res,
                                   bool* out_edit) {
    if (sigs->dec.clicked) {
        drag_int_apply_step(d, -1, res);
    } else if (sigs->inc.clicked) {
        drag_int_apply_step(d, 1, res);
    } else {
        drag_int_apply_keyboard(d, sigs->body, res, out_edit);
    }
}

static FlColor drag_int_resolve_border(const DragIntContext* d, const ItemState* item, bool is_dragging) {
    if (d->cfg.disabled) {
        return d->theme.border.default_color;
    }
    if (is_dragging) {
        return d->theme.border.focus;
    }
    return ui_apply_focus_border(d->theme.border.default_color, item, &d->theme);
}

static void drag_int_render_body(const DragIntContext* d, const DragIntSignals* sigs, bool is_dragging,
                                 bool any_hovered) {
    ItemState* item = hashmap_get(&d->ui->shared->item_state, d->body_clay_id);
    const FlColor base_bg = d->cfg.widget.color.a > 0 ? d->cfg.widget.color : d->theme.surface.elevated;
    const FlColor bg = ui_hit_testable(d->cfg.disabled ? base_bg : ui_apply_state_color(base_bg, item), 1);
    const FlColor border = drag_int_resolve_border(d, item, is_dragging);
    const FlColor text_color = drag_int_resolve_text_color(d, d->theme.text.primary);
    const bool show_chrome = (any_hovered || sigs->body.focused) && !is_dragging;

    ui_layout_area_id(d->body_id, .sizing = d->box.sizing, .direction = LayoutDirection_LeftToRight,
                      .child_alignment = ui_align(Left, Center), .padding = padding_all(d->box.border_width),
                      .radius = corner_radius(d->box.radius), .color = bg,
                      .border = fl_border(border, d->box.border_width)) {
        drag_int_draw_fill(d, item);
        if (d->box.show_steppers) {
            drag_int_draw_stepper(d, sigs->dec_id, /*right=*/false, show_chrome, sigs->dec);
        }
        drag_int_draw_content(d, text_color);
        if (d->box.show_steppers) {
            drag_int_draw_stepper(d, sigs->inc_id, /*right=*/true, show_chrome, sigs->inc);
        }
    }
}

static void drag_int_disable_item(FlUiCtx* ui, FlLayoutId id, FlWidgetConfig cfg, bool register_item) {
    if (register_item) {
        ui_item_behavior(id, (FlItemFlags)0, cfg);
    }
    drag_int_clear_item_capture(ui, ui_layout_id_to_clay_id(id));
}

static void drag_int_release_disabled_state(const DragIntContext* d, UiDragIntState* di) {
    if (drag_int_owns_id(di->press_widget_id, d->body_clay_id)) {
        di->press_widget_id = 0;
    }
    if (drag_int_owns_id(di->drag_widget_id, d->body_clay_id)) {
        drag_int_release_hidden_capture(d->ui, /*schedule_warp=*/true);
    }
    if (drag_int_owns_id(di->edit_widget_id, d->body_clay_id)) {
        const u32 edit_clay_id = ui_layout_id_to_clay_id(drag_int_edit_id(d->body_clay_id));
        if (d->ui->focused_id == edit_clay_id) {
            d->ui->focused_id = 0;
        }
        drag_int_clear_edit_state(di);
    }
}

static FlDragIntResult drag_int_run_disabled(const DragIntContext* d, UiDragIntState* di) {
    const FlLayoutId dec_id = drag_int_stepper_id(d->body_clay_id, /*right=*/false);
    const FlLayoutId inc_id = drag_int_stepper_id(d->body_clay_id, /*right=*/true);
    const FlWidgetConfig child_cfg = { .focusable = FlFocusable_No };

    drag_int_release_disabled_state(d, di);
    drag_int_disable_item(d->ui, d->body_id, d->cfg.widget, /*register_item=*/true);
    drag_int_disable_item(d->ui, dec_id, child_cfg, d->box.show_steppers);
    drag_int_disable_item(d->ui, inc_id, child_cfg, d->box.show_steppers);

    const DragIntSignals empty_sigs = { .dec_id = dec_id, .inc_id = inc_id };
    drag_int_render_body(d, &empty_sigs, /*is_dragging=*/false, /*any_hovered=*/false);
    return (FlDragIntResult) { 0 };
}

static bool drag_int_any_hovered(const DragIntSignals* sigs) {
    return sigs->body.hovered || sigs->dec.hovered || sigs->inc.hovered;
}

FlDragIntResult fl_drag_int_impl(FlString label, i32* value, i32 min_val, i32 max_val, FlDragIntConfig cfg) {
    if (value == nullptr) {
        return (FlDragIntResult) { 0 };
    }

    const DragIntContext d = drag_int_init_ctx(label, value, min_val, max_val, cfg);
    UiDragIntState* di = &d.ui->drag_int;
    if (cfg.disabled) {
        return drag_int_run_disabled(&d, di);
    }

    *value = drag_int_clamp_only(*value, &d.range);
    if (drag_int_owns_id(di->edit_widget_id, d.body_clay_id)) {
        return drag_int_run_edit(&d, di, /*just_entered=*/false);
    }

    const DragIntSignals sigs = drag_int_poll_signals(&d);
    FlDragIntResult res = { .signal = sigs.body };
    res.signal.hovered = drag_int_any_hovered(&sigs);
    bool enter_edit = false;

    if (drag_int_owns_id(di->drag_widget_id, d.body_clay_id)) {
        drag_int_update_active_drag(&d, di, &res);
    } else if (!drag_int_update_press(&d, di, sigs.body, &res, &enter_edit)) {
        drag_int_dispatch_idle(&d, &sigs, &res, &enter_edit);
    }

    if (enter_edit) {
        drag_int_begin_edit(&d, di);
        return drag_int_run_edit(&d, di, /*just_entered=*/true);
    }

    res.changed = *value != d.incoming_value;
    const bool is_dragging = drag_int_owns_id(di->drag_widget_id, d.body_clay_id);
    res.signal.dragging = is_dragging;
    drag_int_update_cursor(&sigs, is_dragging);
    drag_int_render_body(&d, &sigs, is_dragging, res.signal.hovered);
    return res;
}
