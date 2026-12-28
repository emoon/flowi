// DragInt widget tests: horizontal drag scrubbing, Shift scaling, hover steppers, keyboard stepping,
// click-to-edit inline TextInput commit/cancel, clamping/snapping, range fill, and active-drag teardown.

#include "widgets/common.h"
#include <app/app.h>
#include <flowi/ui/button.h>
#include <flowi/ui/drag_int.h>
#include <limits.h>

typedef struct DiProbe {
    i32 value;
    i32 min_val;
    i32 max_val;
    FlDragIntConfig cfg;
    bool visible;
    bool leading_button;
    bool set_focus;
    FlDragIntResult last;
    FlElementState rect;
    char typed_after[64];
    u64 typed_after_len;
} DiProbe;

static const FlString k_di_id = FL_S_("drag_field");

static void di_frame(void* user) {
    DiProbe* p = user;
    if (p->set_focus) {
        fl_set_focus((FlLayoutId) { .name = k_di_id, .id = 0 });
        p->set_focus = false;
    }
    ui_layout_area(.sizing = { sizing_grow(), sizing_grow() }, .direction = LayoutDirection_TopToBottom,
                   .color = ui_color(0, 0, 0, 255)) {
        if (p->leading_button) {
            fl_button_impl(FL_S("Before"), (FlWidgetConfig) { .id_override = FL_S("before_btn") });
        }
        if (p->visible) {
            FlDragIntConfig cfg = p->cfg;
            cfg.widget.id_override = k_di_id;
            p->last = fl_drag_int_impl(FL_S("Gain"), &p->value, p->min_val, p->max_val, cfg);
        }
    }
    const FlString typed = fl_input_typed_text();
    p->typed_after_len = typed.length < sizeof(p->typed_after) ? typed.length : sizeof(p->typed_after);
    if (p->typed_after_len > 0) {
        memcpy(p->typed_after, typed.data, p->typed_after_len);
    }
    p->rect = fl_input_get_element_state_by_id(fl_input_hashed_id((FlLayoutId) { .name = k_di_id, .id = 0 }));
}

typedef struct DiApp {
    FlApp* app;
    DiProbe p;
} DiApp;

static DiApp di_open(i32 value, i32 min_val, i32 max_val, FlDragIntConfig cfg) {
    DiApp scope = { 0 };
    if (render_fixture_get() == nullptr) {
        return scope;
    }
    FlAppSettings settings = { .window_title = FL_S("drag_int"), .width = 320, .height = 160, .headless = true };
    scope.app = fl_app_create(&settings);
    if (scope.app != nullptr) {
        fl_app_set_test_dt(scope.app, 1.0f / 60.0f);
        fl_app_inject_mouse_move(scope.app, 300, 140);
        scope.p.value = value;
        scope.p.min_val = min_val;
        scope.p.max_val = max_val;
        scope.p.cfg = cfg;
        scope.p.visible = true;
    }
    return scope;
}

static void di_close(DiApp* scope) {
    if (scope->app != nullptr) {
        fl_app_destroy(scope->app);
        scope->app = nullptr;
    }
}

#define DI_APP(name, val, lo, hi, cfg)                                           \
    __attribute__((cleanup(di_close))) DiApp name = di_open(val, lo, hi, (cfg)); \
    ASSERT_TRUE_MSG(name.app != nullptr, "headless fl_app_create failed")

static void di_ticks(DiApp* d, int n) {
    for_count(i, n) {
        fl_app_tick(d->app, &d->p, di_frame);
    }
}

static void di_hover_at(DiApp* d, i32 x, i32 y) {
    fl_app_inject_mouse_move(d->app, x, y);
    di_ticks(d, 3);
}

static void di_click_at(DiApp* d, i32 x, i32 y) {
    di_hover_at(d, x, y);
    fl_app_inject_mouse_button(d->app, FlMouseButton_Left, true);
    di_ticks(d, 1);
    fl_app_inject_mouse_button(d->app, FlMouseButton_Left, false);
    di_ticks(d, 1);
}

static void di_key_tap(DiApp* d, FlKey key) {
    fl_app_inject_key(d->app, key, true);
    di_ticks(d, 1);
    fl_app_inject_key(d->app, key, false);
    di_ticks(d, 1);
}

static void di_begin_drag(DiApp* d, i32 start_x, i32 start_y, f32 initial_dx) {
    di_hover_at(d, start_x, start_y);
    fl_app_inject_mouse_button(d->app, FlMouseButton_Left, true);
    di_ticks(d, 1);
    fl_app_inject_mouse_delta(d->app, initial_dx, 0.0f);
    di_ticks(d, 1);
}

static i32 di_center_x(const DiApp* d) {
    return (i32)(d->p.rect.pos.x + d->p.rect.size.x * 0.5f);
}

static i32 di_center_y(const DiApp* d) {
    return (i32)(d->p.rect.pos.y + d->p.rect.size.y * 0.5f);
}

UTEST(ui_drag_int, drag_delta_scrubbing_capture_warp_and_commit) {
    DI_APP(d, 50, 0, 100, ((FlDragIntConfig) { .width = 200.0f, .height = 32.0f }));
    di_ticks(&d, 2);

    const i32 cx = di_center_x(&d);
    const i32 cy = di_center_y(&d);
    di_begin_drag(&d, cx, cy, 10.0f);

    ASSERT_TRUE_CHECKS(
        TRUE_CHECK(d.p.value == 60, "initial drag delta past threshold moves value from 50 to 60"),
        TRUE_CHECK(d.p.last.changed, "initial drag tick reports changed"),
        TRUE_CHECK(!d.p.last.committed, "active drag must not report committed before release"),
        TRUE_CHECK(d.p.last.signal.dragging, "active drag reports signal.dragging"),
        TRUE_CHECK(fl_app_headless_relative_mouse_mode(d.app), "active drag enters relative mouse mode"),
        TRUE_CHECK(fl_app_headless_cursor_shape(d.app) == FlCursorShape_ResizeH, "drag requests ResizeH cursor"), );

    fl_app_inject_mouse_delta(d.app, -15.0f, 0.0f);
    di_ticks(&d, 1);
    ASSERT_EQ_MSG(45, d.p.value, "subsequent negative delta scrubs down to 45");
    ASSERT_TRUE_MSG(d.p.last.changed, "scrubbing down reports changed");

    fl_app_inject_mouse_button(d.app, FlMouseButton_Left, false);
    di_ticks(&d, 1);

    const FlVec2 warp = fl_app_headless_last_warp(d.app);
    ASSERT_TRUE_CHECKS(TRUE_CHECK(d.p.last.committed, "mouse release after drag reports committed"),
                       TRUE_CHECK(!d.p.last.signal.submitted, "drag release does not set text-input signal.submitted"),
                       TRUE_CHECK(!d.p.last.signal.dragging, "mouse release clears dragging"),
                       TRUE_CHECK(!fl_app_headless_relative_mouse_mode(d.app), "release exits relative mouse mode"), );
    ASSERT_NEAR_CHECKS(NEAR_CHECK_TOL(warp.x, (float)cx, 1e-3, "release warps cursor back to press x"),
                       NEAR_CHECK_TOL(warp.y, (float)cy, 1e-3, "release warps cursor back to press y"), );
}

UTEST(ui_drag_int, same_frame_move_and_release_flick_scrubs_and_commits) {
    DI_APP(d, 50, 0, 100, ((FlDragIntConfig) { .width = 200.0f, .height = 32.0f }));
    di_ticks(&d, 2);

    const i32 cx = di_center_x(&d);
    const i32 cy = di_center_y(&d);
    di_hover_at(&d, cx, cy);
    fl_app_inject_mouse_button(d.app, FlMouseButton_Left, true);
    di_ticks(&d, 1);

    // Move past threshold and release on the same frame.
    fl_app_inject_mouse_move(d.app, cx + 20, cy);
    fl_app_inject_mouse_button(d.app, FlMouseButton_Left, false);
    di_ticks(&d, 1);

    ASSERT_TRUE_CHECKS(
        TRUE_CHECK(d.p.value == 70, "same-frame flick scrubs by 20"),
        TRUE_CHECK(d.p.last.changed && d.p.last.committed, "same-frame flick reports changed and committed"),
        TRUE_CHECK(!d.p.last.editing, "same-frame flick must not open inline editor"),
        TRUE_CHECK(!fl_app_headless_relative_mouse_mode(d.app), "same-frame flick leaves relative mode off"), );
}

UTEST(ui_drag_int, escape_during_active_drag_reverts_and_clamps_to_current_bounds) {
    DI_APP(d, 80, 0, 100, ((FlDragIntConfig) { .width = 200.0f, .height = 32.0f }));
    di_ticks(&d, 2);

    di_begin_drag(&d, di_center_x(&d), di_center_y(&d), 10.0f);
    ASSERT_EQ_MSG(90, d.p.value, "drag moves value to 90");

    // Narrow max while dragging, then press Escape -> snapshot clamps to new max (50).
    d.p.max_val = 50;
    fl_app_inject_key(d.app, FlKey_Escape, true);
    di_ticks(&d, 1);

    ASSERT_TRUE_CHECKS(
        TRUE_CHECK(d.p.value == 50, "Escape during drag clamps restored snapshot to narrowed max"),
        TRUE_CHECK(d.p.last.cancelled && !d.p.last.committed, "Escape during drag sets cancelled only"),
        TRUE_CHECK(!d.p.last.signal.cancelled, "drag cancel leaves text-input signal.cancelled false"),
        TRUE_CHECK(!fl_app_headless_relative_mouse_mode(d.app), "Escape during drag exits relative mouse mode"), );

    fl_app_inject_key(d.app, FlKey_Escape, false);
    fl_app_inject_mouse_button(d.app, FlMouseButton_Left, false);
    di_ticks(&d, 1);
}

UTEST(ui_drag_int, shift_modifier_and_non_unit_ui_scale_normalize_drag_deltas) {
    DI_APP(d, 50, 0, 1000, ((FlDragIntConfig) { .width = 200.0f, .height = 32.0f }));
    di_ticks(&d, 2);

    di_begin_drag(&d, di_center_x(&d), di_center_y(&d), 10.0f);
    ASSERT_EQ_MSG(60, d.p.value, "unshifted 10px drag moves by 10");

    // Hold Shift mid-drag for default 0.1x fine scrub.
    fl_app_inject_key(d.app, FlKey_Left_Shift, true);
    fl_app_inject_mouse_delta(d.app, 20.0f, 0.0f);
    di_ticks(&d, 1);
    ASSERT_EQ_MSG(62, d.p.value, "default Shift 0.1x turns 20px delta into +2");

    // Release Shift mid-drag returns to 1.0x immediately.
    fl_app_inject_key(d.app, FlKey_Left_Shift, false);
    fl_app_inject_mouse_delta(d.app, 10.0f, 0.0f);
    di_ticks(&d, 1);
    ASSERT_EQ_MSG(72, d.p.value, "releasing Shift restores 1.0x scaling mid-drag");
    fl_app_inject_mouse_button(d.app, FlMouseButton_Left, false);
    di_ticks(&d, 1);

    // Custom coarse shift_scale = 5.0.
    d.p.cfg.shift_scale = 5.0f;
    di_begin_drag(&d, di_center_x(&d), di_center_y(&d), 10.0f);
    fl_app_inject_key(d.app, FlKey_Left_Shift, true);
    fl_app_inject_mouse_delta(d.app, 10.0f, 0.0f);
    di_ticks(&d, 1);
    ASSERT_EQ_MSG(132, d.p.value, "custom shift_scale 5.0 turns 10px delta into +50");
    fl_app_inject_key(d.app, FlKey_Left_Shift, false);
    fl_app_inject_mouse_button(d.app, FlMouseButton_Left, false);
    di_ticks(&d, 1);

    // At UI scale 2.0, 20 physical px of relative or absolute motion equals 10 logical px -> +10 units.
    d.p.cfg.shift_scale = 0.0f;
    d.p.value = 100;
    fl_app_set_window_content_scale_for(d.app, fl_app_main_window(d.app), 2.0f);
    di_ticks(&d, 2);
    di_begin_drag(&d, di_center_x(&d), di_center_y(&d), 20.0f);
    ASSERT_EQ_MSG(110, d.p.value, "20px relative delta at scale 2.0 moves by 10 logical units");
    fl_app_inject_mouse_delta(d.app, 20.0f, 0.0f);
    di_ticks(&d, 1);
    ASSERT_EQ_MSG(120, d.p.value, "continuing 20px relative delta at scale 2.0 moves by 10 logical units");
    fl_app_inject_mouse_button(d.app, FlMouseButton_Left, false);
    di_ticks(&d, 1);
}

UTEST(ui_drag_int, hover_steppers_increment_decrement_and_hide_option) {
    DI_APP(d, 20, 0, 100, ((FlDragIntConfig) { .width = 200.0f, .height = 32.0f, .step = 5 }));
    di_ticks(&d, 2);

    const i32 cy = di_center_y(&d);
    const i32 left_x = (i32)(d.p.rect.pos.x + 8.0f);
    const i32 right_x = (i32)(d.p.rect.pos.x + d.p.rect.size.x - 8.0f);

    di_click_at(&d, left_x, cy);
    ASSERT_TRUE_CHECKS(TRUE_CHECK(d.p.value == 15, "left stepper decrements by step (5)"),
                       TRUE_CHECK(d.p.last.changed && d.p.last.committed, "stepper click sets changed and committed"),
                       TRUE_CHECK(!d.p.last.editing && !d.p.last.signal.submitted,
                                  "stepper leaves edit and signal.submitted false"), );

    di_click_at(&d, right_x, cy);
    ASSERT_TRUE_CHECKS(
        TRUE_CHECK(d.p.value == 20, "right stepper increments by step (5)"),
        TRUE_CHECK(d.p.last.changed && d.p.last.committed, "right stepper sets changed and committed"), );

    // With hide_steppers enabled, clicking left edge opens inline edit instead of decrementing.
    d.p.cfg.hide_steppers = true;
    di_ticks(&d, 2);
    di_click_at(&d, left_x, cy);
    ASSERT_EQ_MSG(20, d.p.value, "hidden stepper edge must not decrement value");
    ASSERT_TRUE_MSG(d.p.last.editing, "clicking body when steppers are hidden enters inline edit");
}

UTEST(ui_drag_int, keyboard_stepping_and_enter_activation_with_preceding_widget) {
    DI_APP(d, 50, 0, 100, ((FlDragIntConfig) { .width = 200.0f, .height = 32.0f, .step = 2 }));
    d.p.leading_button = true;
    d.p.set_focus = true;
    di_ticks(&d, 3);
    ASSERT_TRUE_MSG(d.p.last.signal.focused, "DragInt holds keyboard focus after leading button");

    fl_app_inject_key(d.app, FlKey_Up, true);
    di_ticks(&d, 1);
    ASSERT_TRUE_CHECKS(TRUE_CHECK(d.p.value == 52, "Up increments by step (2)"),
                       TRUE_CHECK(d.p.last.changed && d.p.last.committed, "Up sets changed and committed"),
                       TRUE_CHECK(!d.p.last.signal.submitted, "Up does not set text-input signal.submitted"), );
    fl_app_inject_key(d.app, FlKey_Up, false);
    di_ticks(&d, 1);

    fl_app_inject_key(d.app, FlKey_Left_Shift, true);
    fl_app_inject_key(d.app, FlKey_Up, true);
    di_ticks(&d, 1);
    ASSERT_EQ_MSG(72, d.p.value, "Shift+Up steps by 10 * step");
    fl_app_inject_key(d.app, FlKey_Up, false);
    fl_app_inject_key(d.app, FlKey_Left_Shift, false);
    di_ticks(&d, 1);

    di_key_tap(&d, FlKey_Home);
    ASSERT_EQ_MSG(0, d.p.value, "Home jumps to min");
    di_key_tap(&d, FlKey_End);
    ASSERT_EQ_MSG(100, d.p.value, "End jumps to max");

    // Pressing Enter while focused enters inline edit without self-submitting.
    fl_app_inject_key(d.app, FlKey_Enter, true);
    di_ticks(&d, 1);
    ASSERT_TRUE_CHECKS(
        TRUE_CHECK(d.p.last.editing, "focused Enter opens inline edit"),
        TRUE_CHECK(!d.p.last.committed && !d.p.last.signal.submitted, "focused Enter must not leak submitted"), );
    fl_app_inject_key(d.app, FlKey_Enter, false);
    di_ticks(&d, 1);

    // Type "64", press Enter -> commits AND keeps focus on DragInt (not the leading button).
    fl_app_inject_text(d.app, FL_S("64"));
    di_ticks(&d, 1);
    di_key_tap(&d, FlKey_Enter);
    di_ticks(&d, 3);
    ASSERT_TRUE_CHECKS(TRUE_CHECK(d.p.value == 64, "Enter commits typed value"),
                       TRUE_CHECK(d.p.last.signal.focused, "DragInt keeps focus across ticks after Enter commit"), );

    di_key_tap(&d, FlKey_Up);
    ASSERT_EQ_MSG(66, d.p.value, "Up after Enter commit still steps this DragInt");
}

UTEST(ui_drag_int, inline_edit_commit_escape_narrow_bounds_and_unmodified_blur) {
    DI_APP(d, 52, 0, 100, ((FlDragIntConfig) { .width = 200.0f, .height = 32.0f, .step = 5 }));
    di_ticks(&d, 2);

    const i32 cx = di_center_x(&d);
    const i32 cy = di_center_y(&d);

    // Opening, pressing Delete at the end (no-op), and blurring keeps unsnapped value 52 unchanged.
    di_click_at(&d, cx, cy);
    ASSERT_TRUE_MSG(d.p.last.editing, "click without drag enters inline edit mode");
    di_ticks(&d, 1);
    di_key_tap(&d, FlKey_Right);
    di_key_tap(&d, FlKey_Delete);
    fl_app_inject_mouse_move(d.app, 300, 140);
    di_ticks(&d, 2);
    fl_app_inject_mouse_button(d.app, FlMouseButton_Left, true);
    di_ticks(&d, 1);
    ASSERT_TRUE_CHECKS(
        TRUE_CHECK(d.p.value == 52, "unmodified blur after no-op Delete preserves unsnapped value"),
        TRUE_CHECK(!d.p.last.changed && !d.p.last.committed && !d.p.last.editing, "unmodified blur exits quietly"), );
    fl_app_inject_mouse_button(d.app, FlMouseButton_Left, false);
    di_ticks(&d, 1);

    // Type "73" and press Enter -> snaps to 75 and commits.
    di_click_at(&d, cx, cy);
    di_ticks(&d, 1);
    fl_app_inject_text(d.app, FL_S("73"));
    di_ticks(&d, 1);
    fl_app_inject_key(d.app, FlKey_Enter, true);
    di_ticks(&d, 1);
    ASSERT_TRUE_CHECKS(
        TRUE_CHECK(d.p.value == 75, "Enter commits parsed value snapped to step 5"),
        TRUE_CHECK(d.p.last.changed && d.p.last.committed && d.p.last.signal.submitted, "Enter commit signals match"),
        TRUE_CHECK(!d.p.last.editing && !d.p.last.cancelled, "Enter exits edit without cancel"), );
    fl_app_inject_key(d.app, FlKey_Enter, false);
    di_ticks(&d, 1);

    // Re-enter edit at 75, narrow max to 60, type "99" and press Escape -> clamps snapshot to 60.
    di_click_at(&d, cx, cy);
    di_ticks(&d, 1);
    fl_app_inject_text(d.app, FL_S("99"));
    di_ticks(&d, 1);
    d.p.max_val = 60;
    fl_app_inject_key(d.app, FlKey_Escape, true);
    di_ticks(&d, 1);
    ASSERT_TRUE_CHECKS(
        TRUE_CHECK(d.p.value == 60, "Escape clamps restored snapshot to narrowed max"),
        TRUE_CHECK(d.p.last.cancelled && !d.p.last.committed, "Escape sets cancelled and clears committed"),
        TRUE_CHECK(!d.p.last.editing && d.p.last.signal.cancelled, "Escape exits edit and preserves text cancel"), );
    fl_app_inject_key(d.app, FlKey_Escape, false);
    di_ticks(&d, 1);

    // Overflowing typed text clamps to max on Enter commit; no_inline_edit blocks re-entry.
    d.p.max_val = 100;
    di_click_at(&d, cx, cy);
    di_ticks(&d, 1);
    fl_app_inject_text(d.app, FL_S("9999999999999"));
    di_ticks(&d, 1);
    di_key_tap(&d, FlKey_Enter);
    ASSERT_EQ_MSG(100, d.p.value, "overflowing inline input clamps to max on Enter");

    d.p.cfg.no_inline_edit = true;
    di_click_at(&d, cx, cy);
    ASSERT_FALSE_MSG(d.p.last.editing, "no_inline_edit prevents click-to-edit");
}

UTEST(ui_drag_int, bounds_clamping_reports_changed_and_fill_bar_paints) {
    // Initial out-of-bounds value is clamped into [min, max] and reports changed on frame 1 only.
    DI_APP(d, 250, 0, 100,
           ((FlDragIntConfig) {
               .width = 200.0f, .height = 32.0f, .show_fill = true, .fill_color = ui_color(40, 180, 90, 255) }));
    di_ticks(&d, 1);
    ASSERT_TRUE_CHECKS(TRUE_CHECK(d.p.value == 100, "initial value above max is clamped to max"),
                       TRUE_CHECK(d.p.last.changed, "first-frame clamp reports changed=true"), );
    di_ticks(&d, 1);
    ASSERT_FALSE_MSG(d.p.last.changed, "subsequent unchanged frame reports changed=false");

    FlPixelReadback buf;
    ASSERT_TRUE_MSG(fl_app_read_pixels(d.app, &buf), "read_pixels must succeed");
    const u8* px = buf.pixels + (size_t)16 * (size_t)buf.stride + (size_t)100 * 3u;
    ASSERT_GT_MSG(px[1], 120, "show_fill at 100% paints green fill bar behind text");

    // Equal range clamps to min; inverted range leaves value untouched.
    d.p.min_val = 42;
    d.p.max_val = 42;
    d.p.value = 10;
    di_ticks(&d, 1);
    ASSERT_EQ_MSG(42, d.p.value, "equal min==max clamps to min");

    d.p.min_val = 50;
    d.p.max_val = 10;
    d.p.value = 77;
    di_ticks(&d, 1);
    ASSERT_EQ_MSG(77, d.p.value, "inverted range leaves value untouched");

    // Extreme INT32_MIN..INT32_MAX scrubbing does not overflow.
    d.p.min_val = INT32_MIN;
    d.p.max_val = INT32_MAX;
    d.p.value = INT32_MAX - 5;
    d.p.cfg.step = 10;
    di_ticks(&d, 2);
    di_begin_drag(&d, di_center_x(&d), di_center_y(&d), 20.0f);
    ASSERT_EQ_MSG(INT32_MAX, d.p.value, "scrub past INT32_MAX clamps cleanly");
    fl_app_inject_mouse_button(d.app, FlMouseButton_Left, false);
    di_ticks(&d, 1);

    // Null value pointer returns zeroed result safely; unsupported or embedded-NUL format falls back cleanly.
    FlDragIntResult null_res = fl_drag_int_impl(FL_S("Null"), nullptr, 0, 10, (FlDragIntConfig) { 0 });
    ASSERT_FALSE_MSG(null_res.changed || null_res.committed || null_res.cancelled, "null value is a safe no-op");

    static const char k_nul_fmt[] = "%d\0bad";
    d.p.min_val = 0;
    d.p.max_val = 100;
    d.p.value = 25;
    d.p.cfg.format = (FlString) { .data = k_nul_fmt, .length = sizeof(k_nul_fmt) - 1, .is_static = 1 };
    di_ticks(&d, 1);
    d.p.cfg.format = FL_S("%x");
    di_ticks(&d, 1);
    ASSERT_EQ_MSG(25, d.p.value, "fallback format renders without corrupting bound value");
}

UTEST(ui_drag_int, teardown_and_focus_loss_during_press_and_active_drag) {
    DI_APP(d, 50, 0, 100, ((FlDragIntConfig) { .width = 200.0f, .height = 32.0f }));
    di_ticks(&d, 2);

    const i32 cx = di_center_x(&d);
    const i32 cy = di_center_y(&d);

    // 1. Focus loss during a pending press clears press so subsequent motion does not drag.
    di_hover_at(&d, cx, cy);
    fl_app_inject_mouse_button(d.app, FlMouseButton_Left, true);
    di_ticks(&d, 1);
    fl_app_inject_window_focus_for(d.app, fl_app_main_window(d.app), false);
    di_ticks(&d, 1);
    fl_app_inject_mouse_move(d.app, cx + 30, cy);
    di_ticks(&d, 1);
    ASSERT_TRUE_CHECKS(TRUE_CHECK(d.p.value == 50, "motion after focus loss on pending press must not scrub"),
                       TRUE_CHECK(!fl_app_headless_relative_mouse_mode(d.app),
                                  "focus loss on pending press keeps relative mode off"), );
    fl_app_inject_window_focus_for(d.app, fl_app_main_window(d.app), true);
    fl_app_inject_mouse_button(d.app, FlMouseButton_Left, false);
    di_ticks(&d, 2);

    // 2. Widget disappears mid-drag -> next tick releases relative mode and warps back.
    di_begin_drag(&d, cx, cy, 10.0f);
    ASSERT_TRUE_MSG(fl_app_headless_relative_mouse_mode(d.app), "drag starts in relative mode");
    d.p.visible = false;
    di_ticks(&d, 1);
    const FlVec2 warp = fl_app_headless_last_warp(d.app);
    ASSERT_FALSE_MSG(fl_app_headless_relative_mouse_mode(d.app), "hiding widget mid-drag releases relative mouse mode");
    ASSERT_NEAR_CHECKS(NEAR_CHECK_TOL(warp.x, (float)cx, 1e-3, "hiding widget mid-drag warps back to press x"),
                       NEAR_CHECK_TOL(warp.y, (float)cy, 1e-3, "hiding widget mid-drag warps back to press y"), );

    fl_app_inject_mouse_button(d.app, FlMouseButton_Left, false);
    d.p.visible = true;
    di_ticks(&d, 2);

    // 3. Window loses OS focus mid-drag -> releases relative mode and commits scrubbed value.
    di_begin_drag(&d, cx, cy, 10.0f);
    ASSERT_EQ_MSG(70, d.p.value, "second drag scrubs to 70");
    fl_app_inject_window_focus_for(d.app, fl_app_main_window(d.app), false);
    di_ticks(&d, 1);
    ASSERT_TRUE_CHECKS(
        TRUE_CHECK(d.p.value == 70, "focus loss keeps scrubbed value"),
        TRUE_CHECK(d.p.last.committed && !d.p.last.cancelled, "focus loss commits active drag"),
        TRUE_CHECK(!fl_app_headless_relative_mouse_mode(d.app), "window focus loss releases relative mouse mode"), );

    fl_app_inject_window_focus_for(d.app, fl_app_main_window(d.app), true);
    fl_app_inject_mouse_button(d.app, FlMouseButton_Left, false);
    di_ticks(&d, 2);

    // 4. App destroyed directly during an active drag cleans up cleanly.
    di_begin_drag(&d, cx, cy, 10.0f);
    ASSERT_TRUE_MSG(fl_app_headless_relative_mouse_mode(d.app), "third drag active before destroy");
    fl_app_destroy(d.app);
    d.app = nullptr;
}

static void di_inline_submit(DiApp* d, i32 cx, i32 cy, FlString text) {
    di_click_at(d, cx, cy);
    di_ticks(d, 1);
    fl_app_inject_text(d->app, text);
    di_ticks(d, 1);
    di_key_tap(d, FlKey_Enter);
}

UTEST(ui_drag_int, off_grid_max_step_down_and_signed_midpoint_rounding) {
    DI_APP(d, 100, 0, 100, ((FlDragIntConfig) { .width = 200.0f, .height = 32.0f, .step = 16 }));
    di_ticks(&d, 2);

    const i32 cx = di_center_x(&d);
    const i32 cy = di_center_y(&d);
    const i32 left_x = (i32)(d.p.rect.pos.x + 8.0f);
    const i32 right_x = (i32)(d.p.rect.pos.x + d.p.rect.size.x - 8.0f);

    di_click_at(&d, left_x, cy);
    ASSERT_TRUE_CHECKS(
        TRUE_CHECK(d.p.value == 96, "stepper dec from off-grid max 100 lands on 96"),
        TRUE_CHECK(d.p.last.changed && d.p.last.committed, "stepper dec reports changed and committed"), );
    di_click_at(&d, left_x, cy);
    ASSERT_EQ_MSG(80, d.p.value, "second stepper dec lands on 80");

    d.p.set_focus = true;
    di_ticks(&d, 2);
    di_key_tap(&d, FlKey_End);
    ASSERT_EQ_MSG(100, d.p.value, "End jumps to off-grid max 100");
    di_key_tap(&d, FlKey_Down);
    ASSERT_EQ_MSG(96, d.p.value, "keyboard Down from off-grid max 100 lands on 96");
    di_click_at(&d, right_x, cy);
    ASSERT_EQ_MSG(100, d.p.value, "stepper inc from 96 clamps to max 100");

    d.p.min_val = -100;
    d.p.max_val = 100;
    d.p.value = -100;
    d.p.set_focus = true;
    di_ticks(&d, 2);
    di_key_tap(&d, FlKey_Up);
    ASSERT_EQ_MSG(-96, d.p.value, "keyboard Up from off-grid min -100 lands on -96");

    d.p.min_val = -64;
    d.p.max_val = 64;
    d.p.cfg.step = 2;
    d.p.value = 0;
    di_ticks(&d, 2);

    di_inline_submit(&d, cx, cy, FL_S("-15"));
    ASSERT_EQ_MSG(-16, d.p.value, "negative midpoint -15 snaps away from zero to -16");
    di_inline_submit(&d, cx, cy, FL_S("15"));
    ASSERT_EQ_MSG(16, d.p.value, "positive midpoint 15 snaps away from zero to 16");
    di_inline_submit(&d, cx, cy, FL_S("-1"));
    ASSERT_EQ_MSG(-2, d.p.value, "negative midpoint -1 snaps away from zero to -2");
}

static bool di_read_green_pixel(DiApp* d, i32 x, i32 y, u8* out_green) {
    FlPixelReadback buf;
    if (!fl_app_read_pixels(d->app, &buf)) {
        return false;
    }
    const u8* px = (const u8*)buf.pixels + (size_t)y * (size_t)buf.stride + (size_t)x * 3u;
    *out_green = px[1];
    return true;
}

UTEST(ui_drag_int, disabled_renders_dimmed_and_suppresses_input) {
    DI_APP(d, 100, 0, 100,
           ((FlDragIntConfig) { .width = 200.0f,
                                .height = 32.0f,
                                .step = 5,
                                .show_fill = true,
                                .fill_color = ui_color(40, 180, 90, 255) }));
    di_ticks(&d, 2);
    u8 enabled_green = 0;
    const bool enabled_ok = di_read_green_pixel(&d, 100, 16, &enabled_green);

    d.p.cfg.disabled = true;
    di_ticks(&d, 2);
    u8 disabled_green = 0;
    const bool disabled_ok = di_read_green_pixel(&d, 100, 16, &disabled_green);
    ASSERT_TRUE_CHECKS(TRUE_CHECK(enabled_ok && disabled_ok, "enabled and disabled readbacks must succeed"),
                       TRUE_CHECK(enabled_green > 120, "enabled fill bar paints bright green"),
                       TRUE_CHECK(disabled_green + 40 < enabled_green, "disabled fill bar renders clearly dimmed"), );

    d.p.value = 50;
    di_ticks(&d, 1);
    const i32 cx = di_center_x(&d);
    const i32 cy = di_center_y(&d);
    const i32 left_x = (i32)(d.p.rect.pos.x + 8.0f);

    di_begin_drag(&d, cx, cy, 20.0f);
    ASSERT_TRUE_CHECKS(
        TRUE_CHECK(d.p.value == 50, "disabled DragInt ignores drag scrubbing"),
        TRUE_CHECK(!d.p.last.changed && !d.p.last.committed && !d.p.last.signal.dragging,
                   "disabled drag reports no change, commit, or dragging"),
        TRUE_CHECK(!d.p.last.signal.hovered, "disabled DragInt reports hovered=false"),
        TRUE_CHECK(!fl_app_headless_relative_mouse_mode(d.app), "disabled DragInt never enters relative mouse mode"),
        TRUE_CHECK(fl_app_headless_cursor_shape(d.app) != FlCursorShape_ResizeH,
                   "disabled DragInt does not request ResizeH cursor"), );
    fl_app_inject_mouse_button(d.app, FlMouseButton_Left, false);
    di_ticks(&d, 1);

    di_click_at(&d, cx, cy);
    ASSERT_FALSE_MSG(d.p.last.editing, "disabled DragInt does not enter inline edit on click");
    di_click_at(&d, left_x, cy);
    ASSERT_EQ_MSG(50, d.p.value, "disabled DragInt ignores stepper clicks");

    d.p.set_focus = true;
    di_ticks(&d, 2);
    di_key_tap(&d, FlKey_Up);
    di_key_tap(&d, FlKey_Enter);
    ASSERT_TRUE_CHECKS(TRUE_CHECK(!d.p.last.signal.focused, "disabled DragInt releases focus"),
                       TRUE_CHECK(d.p.value == 50 && !d.p.last.editing, "disabled DragInt ignores keyboard input"), );

    d.p.value = 250;
    di_ticks(&d, 1);
    ASSERT_TRUE_CHECKS(TRUE_CHECK(d.p.value == 250, "disabled DragInt leaves out-of-range value untouched"),
                       TRUE_CHECK(!d.p.last.changed, "disabled DragInt does not report changed"), );
}

UTEST(ui_drag_int, disabling_tears_down_active_drag_edit_and_stepper_press) {
    DI_APP(d, 50, 0, 100, ((FlDragIntConfig) { .width = 200.0f, .height = 32.0f, .step = 5 }));
    di_ticks(&d, 2);

    const i32 cx = di_center_x(&d);
    const i32 cy = di_center_y(&d);
    const i32 left_x = (i32)(d.p.rect.pos.x + 8.0f);

    di_begin_drag(&d, cx, cy, 10.0f);
    ASSERT_TRUE_CHECKS(TRUE_CHECK(d.p.value == 60, "enabled drag scrubs to 60"),
                       TRUE_CHECK(fl_app_headless_relative_mouse_mode(d.app), "enabled drag enters relative mode"), );

    d.p.cfg.disabled = true;
    fl_app_inject_mouse_delta(d.app, 20.0f, 0.0f);
    di_ticks(&d, 1);
    ASSERT_TRUE_CHECKS(
        TRUE_CHECK(d.p.value == 60, "disabling mid-drag stops further scrubbing"),
        TRUE_CHECK(!d.p.last.signal.dragging && !d.p.last.changed, "disabling mid-drag clears dragging and changed"),
        TRUE_CHECK(!fl_app_headless_relative_mouse_mode(d.app), "disabling mid-drag releases relative mouse mode"), );
    fl_app_inject_mouse_button(d.app, FlMouseButton_Left, false);
    di_ticks(&d, 1);

    d.p.cfg.disabled = false;
    di_ticks(&d, 2);
    di_click_at(&d, cx, cy);
    ASSERT_TRUE_MSG(d.p.last.editing, "enabled click enters inline edit");

    d.p.cfg.disabled = true;
    fl_app_inject_text(d.app, FL_S("99"));
    di_ticks(&d, 1);
    di_key_tap(&d, FlKey_Enter);
    ASSERT_TRUE_CHECKS(TRUE_CHECK(!d.p.last.editing, "disabling mid-edit exits inline edit mode"),
                       TRUE_CHECK(d.p.value == 60, "disabling mid-edit ignores typed text and Enter"), );

    d.p.cfg.disabled = false;
    di_ticks(&d, 2);
    di_hover_at(&d, left_x, cy);
    fl_app_inject_mouse_button(d.app, FlMouseButton_Left, true);
    di_ticks(&d, 1);
    d.p.cfg.disabled = true;
    di_ticks(&d, 1);
    d.p.cfg.disabled = false;
    fl_app_inject_mouse_button(d.app, FlMouseButton_Left, false);
    di_ticks(&d, 1);
    ASSERT_TRUE_CHECKS(
        TRUE_CHECK(d.p.value == 60, "disabling mid-stepper-press cancels pending stepper click"),
        TRUE_CHECK(!d.p.last.committed && !d.p.last.changed, "cancelled stepper release does not commit"), );

    d.p.cfg.disabled = true;
    di_hover_at(&d, left_x, cy);
    fl_app_inject_mouse_button(d.app, FlMouseButton_Left, true);
    di_ticks(&d, 1);
    d.p.cfg.disabled = false;
    fl_app_inject_mouse_button(d.app, FlMouseButton_Left, false);
    di_ticks(&d, 1);
    ASSERT_TRUE_CHECKS(TRUE_CHECK(d.p.value == 60, "press while disabled then re-enable and release does not step"),
                       TRUE_CHECK(!d.p.last.committed && !d.p.last.changed,
                                  "press-while-disabled release reports no change or commit"), );

    di_hover_at(&d, left_x, cy);
    fl_app_inject_mouse_button(d.app, FlMouseButton_Left, true);
    di_ticks(&d, 1);
    d.p.cfg.disabled = true;
    d.p.cfg.hide_steppers = true;
    di_ticks(&d, 1);
    d.p.cfg.disabled = false;
    d.p.cfg.hide_steppers = false;
    di_ticks(&d, 1);
    fl_app_inject_mouse_button(d.app, FlMouseButton_Left, false);
    di_ticks(&d, 1);
    ASSERT_TRUE_CHECKS(
        TRUE_CHECK(d.p.value == 60, "disabling with hide_steppers cancels held stepper capture"),
        TRUE_CHECK(!d.p.last.committed && !d.p.last.changed, "restored stepper release reports no change or commit"), );
}

static bool di_capture_pixels(DiApp* d, u8* out, size_t cap, size_t* out_len) {
    FlPixelReadback buf;
    if (!fl_app_read_pixels(d->app, &buf)) {
        return false;
    }
    const size_t total = (size_t)buf.height * (size_t)buf.stride;
    if (total == 0 || total > cap) {
        return false;
    }
    memcpy(out, buf.pixels, total);
    *out_len = total;
    return true;
}

static void di_shift_key_tap(DiApp* d, FlKey key) {
    fl_app_inject_key(d->app, FlKey_Left_Shift, true);
    fl_app_inject_key(d->app, key, true);
    di_ticks(d, 1);
    fl_app_inject_key(d->app, key, false);
    fl_app_inject_key(d->app, FlKey_Left_Shift, false);
    di_ticks(d, 1);
}

UTEST(ui_drag_int, inline_edit_up_down_stepping_and_escape_revert) {
    DI_APP(d, 50, -100, 100, ((FlDragIntConfig) { .width = 200.0f, .height = 32.0f, .step = 5 }));
    di_ticks(&d, 2);

    const i32 cx = di_center_x(&d);
    const i32 cy = di_center_y(&d);

    // Click to enter inline edit, step Up twice (50 -> 55 -> 60), then Enter commits 60.
    di_click_at(&d, cx, cy);
    ASSERT_TRUE_MSG(d.p.last.editing, "click enters inline edit");
    di_ticks(&d, 1);

    di_key_tap(&d, FlKey_Up);
    ASSERT_TRUE_CHECKS(TRUE_CHECK(d.p.last.editing, "Up during inline edit stays in edit mode"),
                       TRUE_CHECK(d.p.value == 50, "Up steps draft without committing bound value"),
                       TRUE_CHECK(!d.p.last.changed && !d.p.last.committed, "draft step does not report commit"), );
    di_key_tap(&d, FlKey_Up);
    di_key_tap(&d, FlKey_Enter);
    ASSERT_TRUE_CHECKS(TRUE_CHECK(d.p.value == 60, "Enter commits stepped inline draft (60)"),
                       TRUE_CHECK(!d.p.last.editing, "Enter exits inline edit"), );

    // Re-enter at 60, Shift+Down steps draft by 10 * step to 10, Enter commits 10.
    di_click_at(&d, cx, cy);
    di_ticks(&d, 1);
    di_shift_key_tap(&d, FlKey_Down);
    di_key_tap(&d, FlKey_Enter);
    ASSERT_EQ_MSG(10, d.p.value, "Enter commits Shift+Down inline draft (10)");

    // Re-enter at 10, hold Shift while stepping Up and pressing Escape -> cancels and restores 10.
    di_click_at(&d, cx, cy);
    di_ticks(&d, 1);
    fl_app_inject_key(d.app, FlKey_Left_Shift, true);
    fl_app_inject_key(d.app, FlKey_Up, true);
    di_ticks(&d, 1);
    fl_app_inject_key(d.app, FlKey_Up, false);
    fl_app_inject_key(d.app, FlKey_Escape, true);
    di_ticks(&d, 1);
    ASSERT_TRUE_CHECKS(
        TRUE_CHECK(d.p.value == 10, "Shift+Escape after inline arrow stepping restores original 10"),
        TRUE_CHECK(d.p.last.cancelled && !d.p.last.committed, "Shift+Escape reports cancelled only"),
        TRUE_CHECK(!d.p.last.editing && !d.p.last.signal.focused, "Shift+Escape exits inline edit and clears focus"), );
    fl_app_inject_key(d.app, FlKey_Escape, false);
    fl_app_inject_key(d.app, FlKey_Left_Shift, false);
    di_ticks(&d, 1);

    // Same-tick typed text "72" + Up replaces selection first, steps onto 75, and commits on blur.
    di_click_at(&d, cx, cy);
    di_ticks(&d, 1);
    fl_app_inject_text(d.app, FL_S("72"));
    fl_app_inject_key(d.app, FlKey_Up, true);
    di_ticks(&d, 1);
    ASSERT_TRUE_MSG(fl_string_equals((FlString) { .data = d.p.typed_after, .length = d.p.typed_after_len }, FL_S("72")),
                    "fl_input_typed_text still returns \"72\" after DragInt runs");
    fl_app_inject_key(d.app, FlKey_Up, false);
    fl_app_inject_mouse_move(d.app, 300, 140);
    di_ticks(&d, 2);
    fl_app_inject_mouse_button(d.app, FlMouseButton_Left, true);
    di_ticks(&d, 1);
    ASSERT_TRUE_CHECKS(TRUE_CHECK(d.p.value == 75, "blur commits same-tick typed+stepped draft 75"),
                       TRUE_CHECK(d.p.last.changed && d.p.last.committed && !d.p.last.editing,
                                  "blur after inline arrow step commits cleanly"), );
    fl_app_inject_mouse_button(d.app, FlMouseButton_Left, false);
    di_ticks(&d, 1);

    // Off-grid max 100 with step 16 steps Down to 96 while inline-editing.
    d.p.min_val = 0;
    d.p.max_val = 100;
    d.p.cfg.step = 16;
    d.p.value = 100;
    di_ticks(&d, 2);
    di_click_at(&d, cx, cy);
    di_ticks(&d, 1);
    di_key_tap(&d, FlKey_Down);
    di_key_tap(&d, FlKey_Enter);
    ASSERT_EQ_MSG(96, d.p.value, "inline Down from off-grid max 100 lands on 96");
}

static bool di_pixels_match(const u8* a, size_t len_a, const u8* b, size_t len_b) {
    return len_a > 0 && len_a == len_b && memcmp(a, b, len_a) == 0;
}

UTEST(ui_drag_int, signed_format_omits_plus_on_zero) {
    FlArena* arena = fl_arena_create(4096, __FILE__, __LINE__);
    ASSERT_TRUE_MSG(arena != nullptr, "arena create");

    ASSERT_TRUE_CHECKS(
        TRUE_CHECK(fl_string_equals(ui_drag_int_format_value(arena, FL_S("%+d"), 2), FL_S("+2")), "+2 keeps plus"),
        TRUE_CHECK(fl_string_equals(ui_drag_int_format_value(arena, FL_S("%+d"), 0), FL_S("0")), "0 omits plus"),
        TRUE_CHECK(fl_string_equals(ui_drag_int_format_value(arena, FL_S("%+d"), -2), FL_S("-2")), "-2 keeps minus"),
        TRUE_CHECK(fl_string_equals(ui_drag_int_format_value(arena, FL_S("%+i"), 0), FL_S("0")), "%+i omits plus on 0"),
        TRUE_CHECK(fl_string_equals(ui_drag_int_format_value(arena, FL_S("%+04d"), 0), FL_S("0000")),
                   "%+04d keeps zero pad"),
        TRUE_CHECK(fl_string_equals(ui_drag_int_format_value(arena, FL_S("%+-5d"), 0), FL_S("0    ")),
                   "%+-5d keeps left align"),
        TRUE_CHECK(fl_string_equals(ui_drag_int_format_value(arena, FL_S("%+ d"), 0), FL_S(" 0")),
                   "%+ d keeps space flag"),
        TRUE_CHECK(fl_string_equals(ui_drag_int_format_value(arena, FL_S("%%+%+d"), 0), FL_S("%+0")),
                   "literal %+ stays untouched"),
        TRUE_CHECK(fl_string_equals(ui_drag_int_format_value(arena, FL_S("gain: %+d dB"), 0), FL_S("gain: 0 dB")),
                   "prefix/suffix preserved on 0"),
        TRUE_CHECK(fl_string_equals(ui_drag_int_format_value(arena, FL_S("%0+4d"), 0), FL_S("0")),
                   "invalid flag order falls back to 0"),
        TRUE_CHECK(fl_string_equals(ui_drag_int_format_value(arena, FL_S("%+%%d"), 0), FL_S("0")),
                   "malformed %+%%d falls back to 0"),
        TRUE_CHECK(fl_string_equals(ui_drag_int_format_value(arena, FL_S("%+%+%d"), 0), FL_S("0")),
                   "malformed %+%+%d falls back to 0"),
        TRUE_CHECK(fl_string_equals(ui_drag_int_format_value(arena, FL_S("%+d %+d"), 0), FL_S("0")),
                   "multi-conversion falls back to 0"), );
    fl_arena_destroy(arena);
}

UTEST(ui_drag_int, signed_format_stepping_across_zero_has_no_frame_glitch) {
    DI_APP(d, 0, -4, 4,
           ((FlDragIntConfig) {
               .format = FL_S("%d"), .width = 200.0f, .height = 32.0f, .step = 2, .hide_steppers = true }));
    d.p.set_focus = true;
    di_ticks(&d, 60);

    const size_t cap = 320u * 160u * 4u;
    u8* ref_zero = malloc(cap);
    u8* ref_plus_zero = malloc(cap);
    u8* ref_plus_two = malloc(cap);
    u8* frame_px = malloc(cap);
    ASSERT_TRUE_MSG(ref_zero != nullptr && ref_plus_zero != nullptr, "reference buffers allocated");
    ASSERT_TRUE_MSG(ref_plus_two != nullptr && frame_px != nullptr, "step buffers allocated");

    size_t len_zero = 0;
    size_t len_pzero = 0;
    size_t len_ptwo = 0;
    size_t len_frame = 0;
    const bool ok_z = di_capture_pixels(&d, ref_zero, cap, &len_zero);

    d.p.cfg.format = FL_S("+%d");
    di_ticks(&d, 1);
    const bool ok_pz = di_capture_pixels(&d, ref_plus_zero, cap, &len_pzero);

    d.p.cfg.format = FL_S("%+d");
    d.p.value = 2;
    di_ticks(&d, 1);
    const bool ok_p2 = di_capture_pixels(&d, ref_plus_two, cap, &len_ptwo);

    fl_app_inject_key(d.app, FlKey_Down, true);
    di_ticks(&d, 1);
    const bool ok_down = di_capture_pixels(&d, frame_px, cap, &len_frame);
    const bool down_matches_zero = ok_down && di_pixels_match(frame_px, len_frame, ref_zero, len_zero);
    const bool zero_differs_from_pzero = !di_pixels_match(ref_zero, len_zero, ref_plus_zero, len_pzero);
    fl_app_inject_key(d.app, FlKey_Down, false);
    di_ticks(&d, 1);

    fl_app_inject_key(d.app, FlKey_Up, true);
    di_ticks(&d, 1);
    const bool ok_up = di_capture_pixels(&d, frame_px, cap, &len_frame);
    const bool up_matches_ptwo = ok_up && di_pixels_match(frame_px, len_frame, ref_plus_two, len_ptwo);
    fl_app_inject_key(d.app, FlKey_Up, false);
    di_ticks(&d, 1);

    free(ref_zero);
    free(ref_plus_zero);
    free(ref_plus_two);
    free(frame_px);

    ASSERT_TRUE_CHECKS(TRUE_CHECK(ok_z && ok_pz && ok_p2, "reference readbacks succeeded"),
                       TRUE_CHECK(zero_differs_from_pzero, "'0' and '+0' produce distinct pixels"),
                       TRUE_CHECK(down_matches_zero, "2 -> 0 renders '0' on the exact step frame"),
                       TRUE_CHECK(up_matches_ptwo, "0 -> 2 renders '+2' on the exact step frame"), );
}
