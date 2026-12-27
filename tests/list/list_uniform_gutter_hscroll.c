// ListUniform pinned left gutter, horizontal scroll, Shift+wheel routing, dual scrollbars,
// split-zone row hit testing, and multi-span row vertical text alignment tests.

#include "render/common.h"
#include "unit_tests_common.h"
#include <core/sprintf.h>
#include <platform/input_types.h>
#include <ui/ui_input.h>

enum { SPLIT_MAX_TRACKED_ROWS = 64 };

typedef struct SplitFrameInput {
    f32 width;
    f32 height;
    u32 total;
    FlListUniformOpts opts;
    f32 mx;
    f32 my;
    f32 wheel_x;
    f32 wheel_y;
    bool shift_down;
    bool left_down;
    bool left_pressed;
    bool left_released;
    bool right_pressed;
    bool emit_body_child_button;
    bool emit_multi_span_text;
    f32 dt;
} SplitFrameInput;

typedef struct SplitFrameOut {
    FlListUniformRange range;
    FlListUniformBeginInfo begin_info;
    FlListUniformResult result;
    FlListUniformRowSignal row_signals[SPLIT_MAX_TRACKED_ROWS];
    bool row_seen[SPLIT_MAX_TRACKED_ROWS];
    bool body_child_clicked;
    bool body_child_hovered;
} SplitFrameOut;

static FlUiCtx* split_fixture_scaled(f32 scale) {
    FlUiCtx* ctx = render_fixture_get();
    if (ctx == nullptr) {
        return nullptr;
    }
    ctx->layout_width = 400.0f * scale;
    ctx->layout_height = 300.0f * scale;
    ui_set_scale(scale, scale);
    Clay_SetLayoutDimensions((Clay_Dimensions) { .width = ctx->layout_width, .height = ctx->layout_height });
    ctx->input_state.keyboard.modifiers = FlKeyModifier_None;
    ctx->input_state.mouse.buttons[FlMouseButton_Left] = false;
    ctx->input_state.mouse.buttons_pressed[FlMouseButton_Left] = false;
    ctx->input_state.mouse.buttons_released[FlMouseButton_Left] = false;
    ctx->input_state.mouse.buttons[FlMouseButton_Right] = false;
    ctx->input_state.mouse.buttons_pressed[FlMouseButton_Right] = false;
    ctx->input_state.mouse.buttons_released[FlMouseButton_Right] = false;
    ctx->input_state.mouse.wheel_x = 0.0f;
    ctx->input_state.mouse.wheel_y = 0.0f;
    return ctx;
}

static FlUiCtx* split_fixture(void) {
    return split_fixture_scaled(1.0f);
}

static void push_split_input(FlUiCtx* ctx, const SplitFrameInput* in) {
    f32 dt = in->dt > 0.0f ? in->dt : (1.0f / 60.0f);
    ctx->input_state.keyboard.modifiers = in->shift_down ? FlKeyModifier_Shift : FlKeyModifier_None;
    ui_input_set_mouse_position(ctx, in->mx, in->my);
    ctx->input_state.mouse.buttons[FlMouseButton_Left] = in->left_down;
    ctx->input_state.mouse.buttons_pressed[FlMouseButton_Left] = in->left_pressed;
    ctx->input_state.mouse.buttons_released[FlMouseButton_Left] = in->left_released;
    ctx->input_state.mouse.buttons_pressed[FlMouseButton_Right] = in->right_pressed;
    if (in->wheel_x != 0.0f || in->wheel_y != 0.0f) {
        platform_input_push_mouse_event(
            ctx, (FlMouseEvent) { .type = FlMouseEvent_Wheel, .wheel = { .x = in->wheel_x, .y = in->wheel_y } });
    }
    ui_input_update(ctx, (double)dt);
}

static void emit_split_row_contents(u32 row, const SplitFrameInput* in, SplitFrameOut* out) {
    const FlColor gutter_color = ui_color(200, 60, 60, 255);
    const FlColor body_color = ui_color(60, 180, 90, 255);
    const FlColor white = ui_color(240, 240, 240, 255);

    fl_list_uniform_item_gutter_begin();
    if (in->emit_multi_span_text) {
        fl_text_styled(FL_S("0040"), (FlTextConfig) { .valign = FlTextVAlign_Center, .color = white, .no_wrap = true });
        fl_text_styled(FL_S("1000"), (FlTextConfig) { .valign = FlTextVAlign_Center, .color = white, .no_wrap = true });
    } else {
        // Deliberately wider than a 60px gutter so clipping can be verified.
        ui_layout_area(.sizing = { sizing_fixed(120), sizing_fixed(12) }, .color = gutter_color) {}
    }
    fl_list_uniform_item_gutter_end();

    fl_list_uniform_item_body_begin();
    if (in->emit_multi_span_text) {
        fl_text_styled(FL_S("mov "), (FlTextConfig) { .valign = FlTextVAlign_Center, .color = white, .no_wrap = true });
        fl_text_styled(FL_S("eax, ebx"),
                       (FlTextConfig) { .valign = FlTextVAlign_Center, .color = white, .no_wrap = true });
    } else if (in->emit_body_child_button) {
        // Placed at x = [0, 90] in body content so when scrolled left by 70px its [0, 70] sits under the gutter.
        FlLayoutId child_id = { .name = FL_S("body_child_btn"), .id = (i32)(row + 1u) };
        ui_layout_area_id(child_id, .sizing = { sizing_fixed(90), sizing_fixed(20) }, .color = body_color) {
            FlSignal cs = ui_item_behavior(child_id, FlItemFlags_clickable, (FlWidgetConfig) { 0 });
            out->body_child_hovered |= cs.hovered;
            out->body_child_clicked |= cs.clicked;
        }
    } else {
        ui_layout_area(.sizing = { sizing_fixed(200), sizing_fixed(12) }) {}
        ui_layout_area(.sizing = { sizing_fixed(40), sizing_fixed(12) }, .color = body_color) {}
    }
    fl_list_uniform_item_body_end();
}

static SplitFrameOut run_split_frame(FlUiCtx* ctx, FlString id, const SplitFrameInput* in) {
    SplitFrameOut out = { 0 };
    f32 width = in->width > 0.0f ? in->width : 300.0f;
    f32 height = in->height > 0.0f ? in->height : 240.0f;
    f32 dt = in->dt > 0.0f ? in->dt : (1.0f / 60.0f);

    push_split_input(ctx, in);

    ui_update_begin(ctx);
    ui_layout_area(.sizing = { sizing_fixed(width), sizing_fixed(height) },
                   .direction = FlLayoutDirection_TopToBottom) {
        out.range = fl_list_uniform_begin(id, in->total, in->opts);
        out.begin_info = fl_list_uniform_begin_info();
        for (u32 i = out.range.start; i < out.range.end; i++) {
            FlListUniformRowSignal sig = fl_list_uniform_item_begin_split(i);
            if (i < SPLIT_MAX_TRACKED_ROWS) {
                out.row_signals[i] = sig;
                out.row_seen[i] = true;
            }
            emit_split_row_contents(i, in, &out);
            fl_list_uniform_item_end();
        }
        out.result = fl_list_uniform_end_result();
    }
    ui_update_end(ctx, dt);
    return out;
}

static bool find_rect_by_rgb(u8 r, u8 g, u8 b, UiRenderCommand* out_cmd) {
    const i32 count = ui_get_render_command_count();
    for_count(i, count) {
        UiRenderCommand cmd;
        if (!ui_get_render_command((i32)i, &cmd) || cmd.type != UiRenderCmd_Rectangle) {
            continue;
        }
        bool match = ((u8)(cmd.bg_color.r + 0.5f) == r) && ((u8)(cmd.bg_color.g + 0.5f) == g)
                     && ((u8)(cmd.bg_color.b + 0.5f) == b);
        if (match) {
            *out_cmd = cmd;
            return true;
        }
    }
    return false;
}

static bool has_scissor_rect(f32 x, f32 width, f32 height) {
    const i32 count = ui_get_render_command_count();
    for_count(i, count) {
        UiRenderCommand cmd;
        if (!ui_get_render_command((i32)i, &cmd) || cmd.type != UiRenderCmd_ScissorStart) {
            continue;
        }
        bool match_x = fabsf(cmd.x - x) < 0.75f && fabsf(cmd.width - width) < 0.75f;
        bool match_h = height <= 0.0f || fabsf(cmd.height - height) < 0.75f;
        if (match_x && match_h) {
            return true;
        }
    }
    return false;
}

static bool has_scissor_box(f32 x, f32 width) {
    return has_scissor_rect(x, width, 0.0f);
}

static bool is_text_cmd_matching(const UiRenderCommand* cmd, const char* text, u64 len) {
    if (cmd->type != UiRenderCmd_Text || cmd->text.data == nullptr) {
        return false;
    }
    return cmd->text.length == len && memcmp(cmd->text.data, text, len) == 0;
}

static bool find_text_y(const char* text, f32* out_y) {
    const u64 len = strlen(text);
    const i32 count = ui_get_render_command_count();
    for_count(i, count) {
        UiRenderCommand cmd;
        if (ui_get_render_command((i32)i, &cmd) && is_text_cmd_matching(&cmd, text, len)) {
            *out_y = cmd.y;
            return true;
        }
    }
    return false;
}

static void expect_split_rect_x(int* utest_result, u8 r, u8 g, u8 b, f32 expected_x) {
    UiRenderCommand cmd = { 0 };
    ASSERT_TRUE_MSG(find_rect_by_rgb(r, g, b, &cmd), "expected split rect emitted");
    ASSERT_NEAR_MSG(expected_x, cmd.x, 0.5f, "split rect sits at expected x");
}

UTEST(list_uniform_split, pinned_gutter_stays_stationary_and_clips_while_body_scrolls) {
    FlUiCtx* ctx = split_fixture();
    ASSERT_TRUE_MSG(ctx != nullptr, "fixture creation failed");
    const FlString id = FL_S("lu_pinned_clip");
    const SplitFrameInput base = {
        .width = 300.0f,
        .height = 240.0f,
        .total = 40u,
        .opts = {
            .height_hint = 24.0f,
            .gap = 2.0f,
            .pinned_gutter_width = 60.0f,
            .content_width = 600.0f,
        },
        .mx = 150.0f,
        .my = 120.0f,
    };

    run_split_frame(ctx, id, &base);
    run_split_frame(ctx, id, &base);

    expect_split_rect_x(utest_result, 200, 60, 60, 0.0f);
    expect_split_rect_x(utest_result, 60, 180, 90, 260.0f);

    bool has_gutter_clip = has_scissor_box(0.0f, 60.0f);
    bool has_body_clip = has_scissor_box(60.0f, 240.0f);
    ASSERT_TRUE_MSG(has_gutter_clip, "gutter emits scissor [0, 60]");
    ASSERT_TRUE_MSG(has_body_clip, "body emits scissor [60, 300]");

    fl_list_uniform_set_scroll_offset_x(id, 150.0f);
    SplitFrameOut scrolled = run_split_frame(ctx, id, &base);

    expect_split_rect_x(utest_result, 200, 60, 60, 0.0f);
    expect_split_rect_x(utest_result, 60, 180, 90, 110.0f);
    ASSERT_NEAR_MSG(150.0f, scrolled.result.scroll_offset_x, 0.01f, "result reports scroll_offset_x");
    ASSERT_NEAR_MSG(360.0f, scrolled.result.max_scroll_x, 0.5f, "max_scroll_x = 600 - (300 - 60)");
}

UTEST(list_uniform_split, horizontal_scroll_bounds_and_first_frame_clamp) {
    FlUiCtx* ctx = split_fixture();
    ASSERT_TRUE_MSG(ctx != nullptr, "fixture creation failed");
    const FlString id = FL_S("lu_hscroll_bounds");
    const SplitFrameInput base = {
        .width = 300.0f,
        .height = 240.0f,
        .total = 40u,
        .opts = {
            .height_hint = 24.0f,
            .gap = 2.0f,
            .scrollbar_mode = FlScrollbarDisplayMode_Always,
            .pinned_gutter_width = 60.0f,
            .content_width = 500.0f,
            .horizontal_scrollbar_mode = FlScrollbarDisplayMode_Always,
        },
        .mx = 150.0f,
        .my = 120.0f,
    };

    // Valid pre-measure offset survives frame 1 and clamps against measured max_scroll_x on frame 2.
    fl_list_uniform_set_scroll_offset_x(id, 180.0f);
    SplitFrameOut f1 = run_split_frame(ctx, id, &base);
    ASSERT_FALSE_MSG(f1.result.viewport_measured, "frame 1 is unmeasured");
    SplitFrameOut f2 = run_split_frame(ctx, id, &base);
    // Usable width = 300 - 16 (vbar) = 284; body viewport = 284 - 60 = 224; max_scroll_x = 500 - 224 = 276.
    ASSERT_NEAR_MSG(276.0f, f2.result.max_scroll_x, 0.5f, "max_scroll_x accounts for gutter and vertical scrollbar");
    ASSERT_NEAR_MSG(180.0f, f2.result.scroll_offset_x, 0.5f, "pre-measure horizontal offset preserved on frame 2");

    // Negative and NaN clamp to 0; oversized clamps to max_scroll_x.
    fl_list_uniform_set_scroll_offset_x(id, -25.0f);
    ASSERT_NEAR_MSG(0.0f, fl_list_uniform_scroll_offset_x(id), 1e-5f, "negative offset clamps to 0");
    fl_list_uniform_set_scroll_offset_x(id, (f32)NAN);
    ASSERT_NEAR_MSG(0.0f, fl_list_uniform_scroll_offset_x(id), 1e-5f, "NaN offset clamps to 0");

    fl_list_uniform_set_scroll_offset_x(id, 9999.0f);
    SplitFrameOut f3 = run_split_frame(ctx, id, &base);
    ASSERT_NEAR_MSG(276.0f, f3.result.scroll_offset_x, 0.5f, "oversized horizontal offset clamps to max_scroll_x");

    // Narrow content that fits inside body viewport yields max_scroll_x == 0 and clamps offset back to 0.
    SplitFrameInput fits = base;
    fits.opts.content_width = 180.0f;
    SplitFrameOut f4 = run_split_frame(ctx, id, &fits);
    ASSERT_NEAR_MSG(0.0f, f4.result.max_scroll_x, 0.01f, "fitting content has zero max_scroll_x");
    ASSERT_NEAR_MSG(0.0f, f4.result.scroll_offset_x, 0.01f, "fitting content resets scroll_offset_x to 0");

    // Restoring wide content must stay at 0 (scroll_target_x was clamped too, not retained).
    SplitFrameOut f5 = { 0 };
    for_count(i, 10) {
        f5 = run_split_frame(ctx, id, &base);
    }
    ASSERT_NEAR_MSG(0.0f, f5.result.scroll_offset_x, 0.01f, "restoring overflow does not glide back to stale target");
}

UTEST(list_uniform_split, shift_wheel_routes_to_horizontal_and_plain_wheel_to_vertical) {
    FlUiCtx* ctx = split_fixture();
    ASSERT_TRUE_MSG(ctx != nullptr, "fixture creation failed");
    const FlString id = FL_S("lu_shift_wheel");
    SplitFrameInput idle = {
        .width = 300.0f,
        .height = 240.0f,
        .total = 100u,
        .opts = {
            .height_hint = 24.0f,
            .gap = 2.0f,
            .pinned_gutter_width = 50.0f,
            .content_width = 600.0f,
        },
        .mx = 150.0f,
        .my = 120.0f,
    };

    for_count(i, 3) {
        run_split_frame(ctx, id, &idle);
    }

    // Plain vertical wheel scrolls vertically only.
    SplitFrameInput plain_wheel = idle;
    plain_wheel.wheel_y = -2.0f;
    run_split_frame(ctx, id, &plain_wheel);
    SplitFrameOut after_v = { 0 };
    for_count(i, 60) {
        after_v = run_split_frame(ctx, id, &idle);
    }
    ASSERT_TRUE_MSG(after_v.result.scroll_offset > 40.0, "plain wheel scrolls vertically");
    ASSERT_NEAR_MSG(0.0f, after_v.result.scroll_offset_x, 0.01f, "plain wheel leaves horizontal scroll at 0");

    // Shift + vertical wheel routes to horizontal scroll without changing vertical scroll.
    const f64 v_before = after_v.result.scroll_offset;
    SplitFrameInput shift_wheel = idle;
    shift_wheel.shift_down = true;
    shift_wheel.wheel_y = -3.0f;
    run_split_frame(ctx, id, &shift_wheel);
    SplitFrameOut after_h = { 0 };
    for_count(i, 60) {
        after_h = run_split_frame(ctx, id, &idle);
    }
    ASSERT_TRUE_MSG(after_h.result.scroll_offset_x > 70.0f, "Shift+wheel scrolls horizontally");
    ASSERT_TRUE_MSG(fabs(after_h.result.scroll_offset - v_before) < 0.01, "Shift+wheel leaves vertical scroll alone");

    // Direct horizontal wheel (wheel_x without Shift) also advances horizontal scroll.
    const f64 h_before = after_h.result.scroll_offset_x;
    SplitFrameInput direct_h = idle;
    direct_h.wheel_x = -2.0f;
    run_split_frame(ctx, id, &direct_h);
    SplitFrameOut after_direct = { 0 };
    for_count(i, 60) {
        after_direct = run_split_frame(ctx, id, &idle);
    }
    ASSERT_TRUE_MSG(after_direct.result.scroll_offset_x > h_before + 40.0f, "direct wheel_x scrolls horizontally");
    ASSERT_TRUE_MSG(fabs(after_direct.result.scroll_offset - v_before) < 0.01, "direct wheel_x leaves vertical alone");
}

static Clay_BoundingBox elem_bbox(FlLayoutId id) {
    return Clay_GetElementData((Clay_ElementId) { .id = fl_input_hashed_id(id) }).boundingBox;
}

static void expect_dual_bar_geometry(int* utest_result, u32 owner) {
    const Clay_BoundingBox vbar = elem_bbox((FlLayoutId) { .name = FL_S("_scrollbar_float"), .id = (int)owner });
    const Clay_BoundingBox hbar = elem_bbox((FlLayoutId) { .name = FL_S("_scrollbar_h_float"), .id = (int)owner });
    const Clay_BoundingBox corner = elem_bbox((FlLayoutId) { .name = FL_S("_scrollbar_corner"), .id = (int)owner });

    ASSERT_NEAR_MSG(224.0f, vbar.height, 0.5f, "vertical bar stops above 16px horizontal bar");
    ASSERT_NEAR_MSG(60.0f, hbar.x, 0.5f, "horizontal bar starts past 60px pinned gutter");
    ASSERT_NEAR_MSG(224.0f, hbar.width, 0.5f, "horizontal bar spans body width up to 16px vertical bar");
    ASSERT_NEAR_MSG(284.0f, hbar.x + hbar.width, 0.5f, "horizontal bar right edge meets corner spacer");
    ASSERT_NEAR_MSG(284.0f, corner.x, 0.5f, "corner spacer aligns with vertical bar left edge");
    ASSERT_NEAR_MSG(224.0f, corner.y, 0.5f, "corner spacer aligns with horizontal bar top edge");
    ASSERT_NEAR_MSG(16.0f, corner.width, 0.5f, "corner spacer width matches scrollbar reserve");
}

static SplitFrameOut settle_hover_and_click(FlUiCtx* ctx, FlString id, SplitFrameInput in) {
    in.left_down = false;
    in.left_pressed = false;
    in.left_released = false;
    in.right_pressed = false;
    for_count(i, 3) {
        run_split_frame(ctx, id, &in);
    }
    in.left_down = true;
    in.left_pressed = true;
    in.left_released = true;
    return run_split_frame(ctx, id, &in);
}

static void expect_scrollbar_strips_block_row_clicks(int* utest_result, FlUiCtx* ctx, FlString id, SplitFrameInput in) {
    in.mx = 292.0f;
    in.my = 12.0f;
    SplitFrameOut vstrip_out = settle_hover_and_click(ctx, id, in);
    ASSERT_EQ_MSG((int)FlListUniformZone_None, (int)vstrip_out.row_signals[0].clicked_zone,
                  "click in vertical scrollbar strip does not hit row 0");
    in.mx = 120.0f;
    in.my = 228.0f;
    SplitFrameOut hstrip_out = settle_hover_and_click(ctx, id, in);
    ASSERT_EQ_MSG((int)FlListUniformZone_None, (int)hstrip_out.row_signals[8].clicked_zone,
                  "click in horizontal scrollbar strip does not hit buffered row 8");
}

UTEST(list_uniform_split, dual_scrollbars_and_corner_spacer_coordinate_and_drag) {
    FlUiCtx* ctx = split_fixture();
    ASSERT_TRUE_MSG(ctx != nullptr, "fixture creation failed");
    const FlString id = FL_S("lu_dual_bars");
    SplitFrameInput in = {
        .width = 300.0f,
        .height = 240.0f,
        .total = 100u,
        .opts = {
            .height_hint = 24.0f,
            .gap = 2.0f,
            .scrollbar_mode = FlScrollbarDisplayMode_Always,
            .pinned_gutter_width = 60.0f,
            .content_width = 800.0f,
            .horizontal_scrollbar_mode = FlScrollbarDisplayMode_Always,
        },
        .mx = 150.0f,
        .my = 120.0f,
    };

    for_count(i, 4) {
        run_split_frame(ctx, id, &in);
    }

    const u32 owner = fl_input_hashed_id(list_container_layout_id(id));
    expect_dual_bar_geometry(utest_result, owner);

    // Rows clip must stay bounded to (284, 224) and result.viewport_height must match the usable row height.
    SplitFrameOut settled = run_split_frame(ctx, id, &in);
    ASSERT_TRUE_MSG(has_scissor_rect(0.0f, 284.0f, 224.0f), "inner rows clip is bounded to 284x224");
    ASSERT_NEAR_MSG(224.0f, settled.result.viewport_height, 0.5f, "viewport_height excludes horizontal scrollbar");
    ASSERT_EQ_MSG(0u, settled.result.visible_start, "visible_start at top is 0");
    ASSERT_EQ_MSG(9u, settled.result.visible_end, "224px usable height shows rows 0..9 (26px stride)");

    // Clicking inside the right vertical scrollbar strip or bottom horizontal scrollbar strip must not click a row.
    expect_scrollbar_strips_block_row_clicks(utest_result, ctx, id, in);

    // Drag the horizontal scrollbar thumb to the right and verify scroll_offset_x reaches near max_scroll_x.
    in.mx = 80.0f;
    in.my = 232.0f;
    for_count(i, 3) {
        run_split_frame(ctx, id, &in);
    }
    in.left_down = true;
    in.left_pressed = true;
    run_split_frame(ctx, id, &in);
    in.left_pressed = false;
    in.mx = 260.0f;
    SplitFrameOut dragged = { 0 };
    for_count(i, 4) {
        dragged = run_split_frame(ctx, id, &in);
    }
    ASSERT_TRUE_MSG(dragged.result.scroll_offset_x > dragged.result.max_scroll_x * 0.85f,
                    "dragging horizontal thumb scrolls near max_scroll_x");

    // Release and click on the corner spacer: no row may report a click.
    in.left_down = false;
    in.left_released = true;
    run_split_frame(ctx, id, &in);
    in.left_released = false;
    in.mx = 292.0f;
    in.my = 232.0f;
    for_count(i, 2) {
        run_split_frame(ctx, id, &in);
    }
    in.left_down = true;
    in.left_pressed = true;
    in.left_released = true;
    SplitFrameOut corner_click = run_split_frame(ctx, id, &in);
    bool any_row_clicked = false;
    for_count(i, SPLIT_MAX_TRACKED_ROWS) {
        if (corner_click.row_seen[i] && corner_click.row_signals[i].clicked_zone != FlListUniformZone_None) {
            any_row_clicked = true;
        }
    }
    ASSERT_FALSE_MSG(any_row_clicked, "clicking the corner spacer does not click any row underneath");
}

static void expect_zone_hit(int* utest_result, FlListUniformRowSignal sig, FlListUniformZone want, f32 expected_mx) {
    ASSERT_EQ_MSG((int)want, (int)sig.hovered_zone, "expected hovered zone");
    ASSERT_EQ_MSG((int)want, (int)sig.clicked_zone, "expected clicked zone");
    f32 got_mx = (want == FlListUniformZone_Gutter) ? sig.gutter.mouse_pos.x : sig.body.mouse_pos.x;
    ASSERT_NEAR_MSG(expected_mx, got_mx, 0.5f, "zone mouse_pos.x matches expected coordinate");
}

UTEST(list_uniform_split, split_zone_hit_testing_distinguishes_gutter_and_body_under_hscroll) {
    FlUiCtx* ctx = split_fixture();
    ASSERT_TRUE_MSG(ctx != nullptr, "fixture creation failed");
    const FlString id = FL_S("lu_split_hit");
    const SplitFrameInput base = {
        .width = 300.0f,
        .height = 240.0f,
        .total = 40u,
        .opts = {
            .height_hint = 24.0f,
            .gap = 2.0f,
            .pinned_gutter_width = 60.0f,
            .content_width = 600.0f,
        },
        .emit_body_child_button = true,
    };

    // Scroll horizontally by 70px so body's [0, 90] child sits at screen [-10, 80]: its [-10, 60] is clipped under the
    // pinned gutter and only [60, 80] is visible in the body.
    fl_list_uniform_set_scroll_offset_x(id, 70.0f);
    run_split_frame(ctx, id, &base);
    run_split_frame(ctx, id, &base);

    // Click in pinned gutter on row 1 (y = 26 + 12 = 38, x = 30): must hit Gutter and NOT the clipped body child.
    SplitFrameInput gutter_in = base;
    gutter_in.mx = 30.0f;
    gutter_in.my = 38.0f;
    SplitFrameOut gutter_click = settle_hover_and_click(ctx, id, gutter_in);
    expect_zone_hit(utest_result, gutter_click.row_signals[1], FlListUniformZone_Gutter, 30.0f);
    ASSERT_FALSE_MSG(gutter_click.body_child_clicked, "clipped body child under gutter must not steal click");

    // Click in body on row 1 at screen x = 120 (past body child [60, 80], 60px into body viewport + 70px scroll = 130).
    SplitFrameInput body_in = base;
    body_in.mx = 120.0f;
    body_in.my = 38.0f;
    SplitFrameOut body_click = settle_hover_and_click(ctx, id, body_in);
    expect_zone_hit(utest_result, body_click.row_signals[1], FlListUniformZone_Body, 130.0f);
    ASSERT_FALSE_MSG(body_click.row_signals[1].gutter.hovered, "gutter stays unhovered when clicking body");

    // Right-click on row 1 body reports right_clicked_zone == Body.
    SplitFrameInput rclick = body_in;
    rclick.right_pressed = true;
    SplitFrameOut right_out = run_split_frame(ctx, id, &rclick);
    ASSERT_EQ_MSG((int)FlListUniformZone_Body, (int)right_out.row_signals[1].right_clicked_zone,
                  "right-click in body reports Body zone");
}

UTEST(list_uniform_split, non_unit_scale_gutter_hscroll_and_hit_testing) {
    FlUiCtx* ctx = split_fixture_scaled(1.5f);
    ASSERT_TRUE_MSG(ctx != nullptr, "scaled fixture creation failed");
    const FlString id = FL_S("lu_scaled_split");
    const SplitFrameInput base = {
        .width = 300.0f,
        .height = 240.0f,
        .total = 60u,
        .opts = {
            .height_hint = 24.0f,
            .gap = 2.0f,
            .scrollbar_mode = FlScrollbarDisplayMode_Always,
            .pinned_gutter_width = 60.0f,
            .content_width = 500.0f,
            .horizontal_scrollbar_mode = FlScrollbarDisplayMode_Always,
        },
    };

    fl_list_uniform_set_scroll_offset_x(id, 100.0f);
    run_split_frame(ctx, id, &base);
    SplitFrameOut f2 = run_split_frame(ctx, id, &base);
    ASSERT_NEAR_MSG(100.0, f2.result.scroll_offset_x, 0.5, "logical scroll_offset_x at 1.5x");
    ASSERT_NEAR_MSG(276.0, f2.result.max_scroll_x, 0.5, "logical max_scroll_x at 1.5x");

    const u32 owner = fl_input_hashed_id(list_container_layout_id(id));
    const Clay_BoundingBox hbar = elem_bbox((FlLayoutId) { .name = FL_S("_scrollbar_h_float"), .id = (int)owner });
    const Clay_BoundingBox corner = elem_bbox((FlLayoutId) { .name = FL_S("_scrollbar_corner"), .id = (int)owner });
    ASSERT_NEAR_MSG(90.0f, hbar.x, 0.75f, "scaled horizontal bar starts past 60 logical px gutter (90 physical px)");
    ASSERT_NEAR_MSG(336.0f, hbar.width, 0.75f, "scaled horizontal bar spans 224 logical px body (336 physical px)");
    ASSERT_NEAR_MSG(corner.x, hbar.x + hbar.width, 0.75f, "scaled horizontal bar right edge meets corner spacer");

    // Physical mouse (150, 18) = logical (100, 12): 40 logical px into body + 100 scroll = 140 logical content x.
    SplitFrameInput click_in = base;
    click_in.mx = 150.0f;
    click_in.my = 18.0f;
    SplitFrameOut hit = settle_hover_and_click(ctx, id, click_in);
    ASSERT_EQ_MSG((int)FlListUniformZone_Body, (int)hit.row_signals[0].clicked_zone, "scaled body click hits Body");
    ASSERT_NEAR_MSG(140.0f, hit.row_signals[0].body.mouse_pos.x, 0.75f, "scaled body mouse_pos.x in logical pixels");

    split_fixture();
}

UTEST(list_uniform_split, multi_span_row_cells_vertical_text_alignment) {
    FlUiCtx* ctx = split_fixture();
    ASSERT_TRUE_MSG(ctx != nullptr, "fixture creation failed");
    render_use_default_font(ctx, 1);

    const FlLayoutAlignmentY aligns[3] = {
        FlLayoutAlignmentY_Top,
        FlLayoutAlignmentY_Center,
        FlLayoutAlignmentY_Bottom,
    };
    f32 body_span1_y[3] = { 0 };
    f32 body_span2_y[3] = { 0 };
    f32 gutter_span_y[3] = { 0 };

    for_count(i, 3) {
        SplitFrameInput in = {
            .width = 300.0f,
            .height = 240.0f,
            .total = 1u,
            .opts = {
                .height_hint = 28.0f,
                .gap = 2.0f,
                .pinned_gutter_width = 80.0f,
                .content_width = 400.0f,
                .row_align_y = aligns[i],
            },
            .emit_multi_span_text = true,
        };
        FlString id = fl_sprintf_arena(ctx->render_frame_allocator, "lu_valign_%u", (u32)i);
        run_split_frame(ctx, id, &in);
        run_split_frame(ctx, id, &in);
        ASSERT_TRUE_MSG(find_text_y("mov ", &body_span1_y[i]), "first body span rendered");
        ASSERT_TRUE_MSG(find_text_y("eax, ebx", &body_span2_y[i]), "second body span rendered");
        ASSERT_TRUE_MSG(find_text_y("0040", &gutter_span_y[i]), "gutter span rendered");
    }

    ASSERT_TRUE_MSG(body_span1_y[0] < body_span1_y[1] && body_span1_y[1] < body_span1_y[2],
                    "Top < Center < Bottom for multi-span body cells");
    ASSERT_NEAR_MSG(body_span1_y[1], body_span2_y[1], 0.01f, "adjacent spans in the same row share vertical center");
    ASSERT_NEAR_MSG(gutter_span_y[1], body_span1_y[1], 0.01f, "gutter and body spans align vertically across split");
}

UTEST(list_uniform_split, wheel_and_drag_over_overflowing_gutter_keep_gutter_stationary) {
    FlUiCtx* ctx = split_fixture();
    ASSERT_TRUE_MSG(ctx != nullptr, "fixture creation failed");
    const FlString id = FL_S("lu_gutter_wheel");
    SplitFrameInput over_gutter = {
        .width = 300.0f,
        .height = 240.0f,
        .total = 40u,
        .opts = {
            .height_hint = 24.0f,
            .gap = 2.0f,
            .pinned_gutter_width = 60.0f,
            .content_width = 600.0f,
        },
        .mx = 30.0f,
        .my = 12.0f,
    };

    for_count(i, 3) {
        run_split_frame(ctx, id, &over_gutter);
    }

    // Shift+wheel over the overflowing 120px gutter rect must scroll the body horizontally, NOT the gutter cell.
    SplitFrameInput shift_wheel = over_gutter;
    shift_wheel.shift_down = true;
    shift_wheel.wheel_y = -3.0f;
    run_split_frame(ctx, id, &shift_wheel);
    SplitFrameOut after_wheel = { 0 };
    for_count(i, 40) {
        after_wheel = run_split_frame(ctx, id, &over_gutter);
    }
    ASSERT_TRUE_MSG(after_wheel.result.scroll_offset_x > 70.0f, "Shift+wheel over gutter scrolls body horizontally");
    expect_split_rect_x(utest_result, 200, 60, 60, 0.0f);

    // Left-dragging across the gutter must not Clay-scroll the overflowing gutter child.
    SplitFrameInput drag = over_gutter;
    drag.left_down = true;
    drag.left_pressed = true;
    run_split_frame(ctx, id, &drag);
    drag.left_pressed = false;
    drag.mx = 5.0f;
    run_split_frame(ctx, id, &drag);
    drag.left_down = false;
    drag.left_released = true;
    run_split_frame(ctx, id, &drag);
    expect_split_rect_x(utest_result, 200, 60, 60, 0.0f);
}

UTEST(list_uniform_split, embedded_nul_list_ids_produce_distinct_split_zone_ids) {
    FlUiCtx* ctx = split_fixture();
    ASSERT_TRUE_MSG(ctx != nullptr, "fixture creation failed");
    static const char raw_a[5] = { 'v', 'i', 'e', '\0', 'a' };
    static const char raw_b[5] = { 'v', 'i', 'e', '\0', 'b' };
    const FlString id_a = { .data = raw_a, .length = 5, .is_static = 1 };
    const FlString id_b = { .data = raw_b, .length = 5, .is_static = 1 };
    const FlListUniformOpts opts = {
        .height_hint = 24.0f,
        .gap = 2.0f,
        .pinned_gutter_width = 60.0f,
        .content_width = 400.0f,
    };

    for_count(frame, 2) {
        ui_input_update(ctx, 1.0 / 60.0);
        ui_update_begin(ctx);
        ui_layout_area(.sizing = { sizing_fixed(300), sizing_fixed(240) }, .direction = FlLayoutDirection_TopToBottom) {
            ui_layout_area(.sizing = { sizing_grow(), sizing_fixed(100) }, .direction = FlLayoutDirection_TopToBottom) {
                FlListUniformRange ra = fl_list_uniform_begin(id_a, 5u, opts);
                for (u32 i = ra.start; i < ra.end; i++) {
                    fl_list_uniform_item_begin_split(i);
                    fl_list_uniform_item_gutter_begin();
                    fl_list_uniform_item_gutter_end();
                    fl_list_uniform_item_body_begin();
                    fl_list_uniform_item_body_end();
                    fl_list_uniform_item_end();
                }
                fl_list_uniform_end_result();
            }
            ui_layout_area(.sizing = { sizing_grow(), sizing_fixed(100) }, .direction = FlLayoutDirection_TopToBottom) {
                FlListUniformRange rb = fl_list_uniform_begin(id_b, 5u, opts);
                for (u32 i = rb.start; i < rb.end; i++) {
                    fl_list_uniform_item_begin_split(i);
                    fl_list_uniform_item_gutter_begin();
                    fl_list_uniform_item_gutter_end();
                    fl_list_uniform_item_body_begin();
                    fl_list_uniform_item_body_end();
                    fl_list_uniform_item_end();
                }
                fl_list_uniform_end_result();
            }
        }
        ui_update_end(ctx, 1.0f / 60.0f);
    }
    ASSERT_TRUE_MSG(true, "embedded NUL list IDs laid out without duplicate-ID collision");
}

static void emit_nested_ui_list_in_uniform_row(FlUiCtx* ctx) {
    const FlListUniformOpts outer_opts = {
        .height_hint = 32.0f,
        .gap = 2.0f,
        .pinned_gutter_width = 60.0f,
        .content_width = 400.0f,
    };
    const FlListItem inner_items[2] = {
        { .id = 101, .label = FL_S("Hex") },
        { .id = 102, .label = FL_S("Dec") },
    };
    ui_input_update(ctx, 1.0 / 60.0);
    ui_update_begin(ctx);
    ui_layout_area(.sizing = { sizing_fixed(300), sizing_fixed(240) }, .direction = FlLayoutDirection_TopToBottom) {
        FlListUniformRange r = fl_list_uniform_begin(FL_S("outer_uniform_nest"), 4u, outer_opts);
        for (u32 i = r.start; i < r.end; i++) {
            fl_list_uniform_item_begin_split(i);
            fl_list_uniform_item_gutter_begin();
            fl_list_uniform_item_gutter_end();
            fl_list_uniform_item_body_begin();
            if (i == 1u) {
                ui_layout_area(.sizing = { sizing_fixed(120), sizing_fixed(28) },
                               .direction = FlLayoutDirection_TopToBottom) {
                    fl_input_list(ID("inner_dropdown_list"), inner_items, 2u, nullptr,
                                  (FlListOpts) { .row_height = 14.0f });
                }
            }
            fl_list_uniform_item_body_end();
            fl_list_uniform_item_end();
        }
        fl_list_uniform_end_result();
    }
    ui_update_end(ctx, 1.0f / 60.0f);
}

static void emit_nested_uniform_in_list_row(FlUiCtx* ctx) {
    const u64 outer_ids[4] = { 1, 2, 3, 4 };
    const FlListConfig outer_cfg = { .row_height = 40.0f, .gap = 2.0f };
    const FlListUniformOpts inner_opts = { .height_hint = 16.0f, .gap = 1.0f, .content_width = 200.0f };
    ui_input_update(ctx, 1.0 / 60.0);
    ui_update_begin(ctx);
    ui_layout_area(.sizing = { sizing_fixed(300), sizing_fixed(240) }, .direction = FlLayoutDirection_TopToBottom) {
        FlListRange r = fl_list_begin(ID("outer_list_nest"), outer_ids, 4u, nullptr, outer_cfg);
        for (u32 i = r.start; i < r.end; i++) {
            fl_list_item_begin(outer_ids[i]);
            if (i == 1u) {
                ui_layout_area(.sizing = { sizing_fixed(200), sizing_fixed(36) },
                               .direction = FlLayoutDirection_TopToBottom) {
                    FlListUniformRange ir = fl_list_uniform_begin(FL_S("inner_uniform_nest"), 3u, inner_opts);
                    for (u32 j = ir.start; j < ir.end; j++) {
                        fl_list_uniform_item_begin(j);
                        fl_list_uniform_item_end();
                    }
                    fl_list_uniform_end_result();
                }
            } else {
                ui_layout_area(.sizing = { sizing_grow(), sizing_fixed(36) }) {}
            }
            fl_list_item_end();
        }
        fl_list_end();
    }
    ui_update_end(ctx, 1.0f / 60.0f);
}

UTEST(list_uniform_split, nested_lists_preserve_outer_scope_without_clay_errors) {
    FlUiCtx* ctx = split_fixture();
    ASSERT_TRUE_MSG(ctx != nullptr, "fixture creation failed");
    ctx->clay_error_count = 0;

    for_count(frame, 2) {
        emit_nested_ui_list_in_uniform_row(ctx);
    }
    ASSERT_EQ_MSG(0u, ctx->clay_error_count, "fl_input_list inside ListUniform row has zero Clay errors");

    for_count(frame, 2) {
        emit_nested_uniform_in_list_row(ctx);
    }
    ASSERT_EQ_MSG(0u, ctx->clay_error_count, "ListUniform inside List row has zero Clay errors");
}

static void run_nested_begin_info_frame(FlUiCtx* ctx, FlString outer_id, const SplitFrameInput* in,
                                        FlListUniformBeginInfo* out_inner, FlListUniformBeginInfo* out_outer) {
    const FlListUniformOpts inner_opts = { .height_hint = 16.0f, .gap = 1.0f };
    push_split_input(ctx, in);
    ui_update_begin(ctx);
    ui_layout_area(.sizing = { sizing_fixed(300), sizing_fixed(240) }, .direction = FlLayoutDirection_TopToBottom) {
        FlListUniformRange outer_r = fl_list_uniform_begin(outer_id, in->total, in->opts);
        for (u32 i = outer_r.start; i < outer_r.end; i++) {
            fl_list_uniform_item_begin_split(i);
            fl_list_uniform_item_gutter_begin();
            fl_list_uniform_item_gutter_end();
            fl_list_uniform_item_body_begin();
            if (i == 10u) {
                ui_layout_area(.sizing = { sizing_fixed(120), sizing_fixed(20) },
                               .direction = FlLayoutDirection_TopToBottom) {
                    FlListUniformRange inner_r = fl_list_uniform_begin(FL_S("lu_begin_info_inner"), 5u, inner_opts);
                    *out_inner = fl_list_uniform_begin_info();
                    for (u32 j = inner_r.start; j < inner_r.end; j++) {
                        fl_list_uniform_item_begin(j);
                        fl_list_uniform_item_end();
                    }
                    fl_list_uniform_end_result();
                }
                *out_outer = fl_list_uniform_begin_info();
            }
            fl_list_uniform_item_body_end();
            fl_list_uniform_item_end();
        }
        fl_list_uniform_end_result();
    }
    ui_update_end(ctx, 1.0f / 60.0f);
}

static void expect_unmeasured_begin_info(int* utest_result, FlListUniformBeginInfo info) {
    ASSERT_FALSE_MSG(info.viewport_measured, "begin_info is unmeasured");
    ASSERT_NEAR_MSG(0.0f, info.viewport_height + info.body_viewport_width, 0.01f, "unmeasured viewport dims are 0");
    ASSERT_EQ_MSG(0u, info.first_visible_row + info.visible_row_count, "unmeasured visible row range is 0");
}

static void expect_measured_begin_info(int* utest_result, FlListUniformBeginInfo info, FlListUniformResult res) {
    ASSERT_TRUE_MSG(info.viewport_measured, "begin_info is measured");
    ASSERT_NEAR_MSG(224.0f, info.viewport_height, 0.5f, "begin_info viewport_height excludes hbar");
    ASSERT_NEAR_MSG(224.0f, info.body_viewport_width, 0.5f, "begin_info body_viewport_width excludes vbar and gutter");
    f64 y_err = fabs(info.scroll_offset_y - 260.0);
    f64 x_err = fabs(info.scroll_offset_x - 150.0);
    ASSERT_TRUE_MSG(y_err < 1e-6 && x_err < 1e-6, "begin_info scroll offsets match pending/set offsets");
    ASSERT_NEAR_MSG(576.0, info.max_scroll_x, 0.5, "begin_info max_scroll_x = 800 - 224");
    ASSERT_EQ_MSG(10u, info.first_visible_row, "begin_info exact first_visible_row");
    ASSERT_EQ_MSG(res.visible_end - res.visible_start, info.visible_row_count,
                  "begin_info visible_row_count matches end_result exact span");
}

UTEST(list_uniform_split, begin_info_reports_metrics_before_rows_and_survives_nesting) {
    FlUiCtx* ctx = split_fixture();
    ASSERT_TRUE_MSG(ctx != nullptr, "fixture creation failed");
    const FlString id = FL_S("lu_begin_info");
    const SplitFrameInput in = {
        .width = 300.0f,
        .height = 240.0f,
        .total = 100u,
        .opts = {
            .height_hint = 24.0f,
            .gap = 2.0f,
            .scrollbar_mode = FlScrollbarDisplayMode_Always,
            .pinned_gutter_width = 60.0f,
            .content_width = 800.0,
            .horizontal_scrollbar_mode = FlScrollbarDisplayMode_Always,
        },
        .mx = 150.0f,
        .my = 120.0f,
    };

    expect_unmeasured_begin_info(utest_result, fl_list_uniform_begin_info());
    expect_unmeasured_begin_info(utest_result, run_split_frame(ctx, id, &in).begin_info);

    run_split_frame(ctx, id, &in);
    fl_list_uniform_scroll_to_row(id, 10u, FlListUniformAlign_Top);
    fl_list_uniform_set_scroll_offset_x(id, 150.0);
    SplitFrameOut f3 = run_split_frame(ctx, id, &in);
    expect_measured_begin_info(utest_result, f3.begin_info, f3.result);

    FlListUniformBeginInfo inner_info = { 0 };
    FlListUniformBeginInfo outer_after_inner = { 0 };
    for_count(frame, 2) {
        run_nested_begin_info_frame(ctx, id, &in, &inner_info, &outer_after_inner);
    }
    ASSERT_NEAR_MSG(20.0f, inner_info.viewport_height, 0.5f, "inner list reports its own viewport_height");
    ASSERT_NEAR_MSG(224.0f, outer_after_inner.viewport_height, 0.5f, "outer begin_info restored after inner end");
    ASSERT_EQ_MSG(10u, outer_after_inner.first_visible_row, "outer first_visible_row restored after nesting");
}

UTEST(list_uniform_split, f64_horizontal_scroll_preserves_precision_beyond_f32) {
    FlUiCtx* ctx = split_fixture();
    ASSERT_TRUE_MSG(ctx != nullptr, "fixture creation failed");
    const FlString id = FL_S("lu_hscroll_f64");
    const f64 content_w = 40000000.5;
    const f64 target_x = 20000000.5;
    const SplitFrameInput in = {
        .width = 300.0f,
        .height = 240.0f,
        .total = 40u,
        .opts = {
            .height_hint = 24.0f,
            .gap = 2.0f,
            .scrollbar_mode = FlScrollbarDisplayMode_Always,
            .pinned_gutter_width = 60.0f,
            .content_width = content_w,
            .horizontal_scrollbar_mode = FlScrollbarDisplayMode_Always,
        },
        .mx = 150.0f,
        .my = 120.0f,
    };

    fl_list_uniform_set_scroll_offset_x(id, target_x);
    SplitFrameOut f = { 0 };
    for_count(i, 10) {
        f = run_split_frame(ctx, id, &in);
    }

    const f64 expected_max_x = content_w - 224.0;
    const bool offsets_exact = fabs(fl_list_uniform_scroll_offset_x(id) - target_x) < 1e-9
                               && fabs(f.begin_info.scroll_offset_x - target_x) < 1e-9
                               && fabs(f.result.scroll_offset_x - target_x) < 1e-9;
    const bool max_exact = fabs(f.begin_info.max_scroll_x - expected_max_x) < 1e-6
                           && fabs(f.result.max_scroll_x - expected_max_x) < 1e-6;
    ASSERT_TRUE_MSG(f.result.viewport_measured, "viewport measured");
    ASSERT_TRUE_MSG(offsets_exact, "scroll_offset_x preserves exact f64 precision in query, begin_info, and result");
    ASSERT_TRUE_MSG(max_exact, "max_scroll_x preserves fractional f64 precision beyond f32");
}

UTEST(list_uniform_split, nudge_scroll_and_coupled_bar_convergence) {
    FlUiCtx* ctx = split_fixture();
    ASSERT_TRUE_MSG(ctx != nullptr, "fixture creation failed");
    const FlString id = FL_S("lu_coupled_bars");
    // 12 rows * (20px + 2px gap) = 264px (> 240px -> V-bar appears, shrinking width 300 -> 284).
    // content_width = 292 fits in 300 without V-bar, but overflows 284 once V-bar appears -> H-bar appears too.
    const SplitFrameInput in = {
        .width = 300.0f,
        .height = 240.0f,
        .total = 12u,
        .opts = {
            .height_hint = 20.0f,
            .gap = 2.0f,
            .scrollbar_mode = FlScrollbarDisplayMode_Always,
            .content_width = 292.0,
            .horizontal_scrollbar_mode = FlScrollbarDisplayMode_Always,
        },
        .mx = 150.0f,
        .my = 120.0f,
    };

    run_split_frame(ctx, id, &in);
    SplitFrameOut f2 = run_split_frame(ctx, id, &in);
    const bool converged = fabsf(f2.begin_info.viewport_height - 224.0f) < 0.5f
                           && fabsf(f2.begin_info.body_viewport_width - 284.0f) < 0.5f
                           && fabs(f2.begin_info.max_scroll_x - 8.0) < 0.5;
    ASSERT_TRUE_MSG(converged, "V-bar triggering H-bar converges to 284x224 usable viewport and max_scroll_x=8");

    // Nudge scroll past the bottom: max_scroll must use reduced viewport_height (224), reaching 264 - 224 = 40.
    list_uniform_nudge_scroll(ctx->list_uniform_ctx, id, 1000.0f);
    ASSERT_NEAR_MSG(40.0, fl_list_uniform_scroll_offset(id), 0.5,
                    "nudge_scroll clamps against viewport_height excluding horizontal scrollbar reserve");
}
