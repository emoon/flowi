#include "unit_tests_common.h"

static FlListRange huge_frame(FlUiCtx* ctx, FlLayoutId list_id, u32 total) {
    FlListRange range = { 0 };
    ui_update_begin(ctx);
    ui_layout_area(.sizing = { sizing_fixed(300), sizing_fixed(240) }, .direction = FlLayoutDirection_TopToBottom) {
        range = fl_list_begin(list_id, nullptr, total, nullptr, (FlListConfig) { .row_height = 24.0f, .gap = 2.0f });
        for (u32 i = range.start; i < range.end; i++) {
            fl_list_item_begin((u64)i + 1);
            ui_layout_area(.sizing = { sizing_grow(), sizing_fixed(24) }) {}
            fl_list_item_end();
        }
        fl_list_end();
    }
    ui_update_end(ctx, 1.0f / 60.0f);
    return range;
}

static FlElementState huge_row_state(FlLayoutId list_id, u32 row) {
    const FlLayoutId id = list_row_layout_id(list_id.name, row);
    return ui_get_element_state_by_id(ui_layout_id_to_clay_id(id));
}

static void huge_expect_exact_rows(int* utest_result, FlUiCtx* ctx, FlLayoutId list_id, u32 total) {
    const f64 stride = 26.0;
    huge_frame(ctx, list_id, total);
    huge_frame(ctx, list_id, total);
    list_uniform_nudge_scroll(ctx->list_uniform_ctx, list_id.name, 1.0e12f);
    list_uniform_nudge_scroll(ctx->list_uniform_ctx, list_id.name, -7.0f);
    FlListRange range = huge_frame(ctx, list_id, total);
    range = huge_frame(ctx, list_id, total);

    const f64 offset = list_uniform_scroll_offset(ctx->list_uniform_ctx, list_id.name);
    const FlElementState container = ui_get_element_state(list_container_layout_id(list_id.name));
    ASSERT_TRUE_MSG(container.found, "the list container was laid out");
    ASSERT_EQ_MSG(total, range.end, "scrolled to the end, the window reaches the last row");

    u32 checked = 0;
    for (u32 row = range.start; row < range.end; row++) {
        const FlElementState state = huge_row_state(list_id, row);
        if (!state.found || state.size.y <= 0.0f) {
            continue;
        }
        const f64 expected = (f64)container.pos.y + (f64)row * stride - offset;
        ASSERT_TRUE_MSG(fabs((f64)state.pos.y - expected) < 0.01, "row sits on its exact pixel position");
        checked++;
    }
    ASSERT_TRUE_MSG(checked >= 8, "the rows in the viewport were checked");
}

UTEST(list_scroll, rows_stay_exact_in_huge_lists) {
    FlUiCtx* ctx = render_fixture_get();
    ASSERT_TRUE_MSG(ctx != nullptr, "render fixture creation failed");
    ctx->layout_width = 320.0f;
    ctx->layout_height = 256.0f;
    ui_set_scale(1.0f, 1.0f);
    Clay_SetLayoutDimensions((Clay_Dimensions) { .width = 320.0f, .height = 256.0f });

    huge_expect_exact_rows(utest_result, ctx, ID("huge_10k"), 10000);
    huge_expect_exact_rows(utest_result, ctx, ID("huge_1m"), 1000000);
    huge_expect_exact_rows(utest_result, ctx, ID("huge_100m"), 100000000);
    huge_expect_exact_rows(utest_result, ctx, ID("huge_2g"), 2000000000);
}

#define WHEEL_LIST_ROWS 1000

typedef struct WheelListInput {
    f32 mx;
    f32 my;
    f32 wheel_y;
    bool held;
    bool pressed;
    u32 rows;
    FlScrollbarDisplayMode scrollbar_mode;
    FlSelectionSet* set;
} WheelListInput;

static void wheel_list_frame(FlUiCtx* ctx, FlLayoutId list_id, WheelListInput in) {
    static u64 ids[WHEEL_LIST_ROWS];
    for_count(i, WHEEL_LIST_ROWS) {
        ids[i] = (u64)i + 1;
    }

    const u32 rows = in.rows != 0 ? in.rows : WHEEL_LIST_ROWS;

    ui_input_set_mouse_position(ctx, in.mx, in.my);
    ctx->input_state.mouse.buttons[FlMouseButton_Left] = in.held;
    ctx->input_state.mouse.buttons_pressed[FlMouseButton_Left] = in.pressed;
    ui_input_update(ctx, 1.0f / 60.0f);
    ctx->input_state.mouse.wheel_x_cached = 0.0f;
    ctx->input_state.mouse.wheel_y_cached = in.wheel_y;

    ui_update_begin(ctx);
    fl_scroll_area_id(FL_ID("wheel_list_area"), .sizing = { sizing_fixed(300), sizing_fixed(200) },
                      .direction = FlLayoutDirection_TopToBottom) {
        ui_layout_area(.sizing = { sizing_fixed(300), sizing_fixed(60) }) {}
        ui_layout_area(.sizing = { sizing_fixed(300), sizing_fixed(100) }, .direction = FlLayoutDirection_TopToBottom) {
            FlListRange range = fl_list_begin(
                list_id, ids, rows, in.set,
                (FlListConfig) { .row_height = 24.0f, .gap = 2.0f, .scrollbar_mode = in.scrollbar_mode });
            for (u32 i = range.start; i < range.end; i++) {
                fl_list_item_begin(ids[i]);
                ui_layout_area(.sizing = { sizing_grow(), sizing_fixed(24) }) {}
                fl_list_item_end();
            }
            fl_list_end();
        }
        ui_layout_area(.sizing = { sizing_fixed(300), sizing_fixed(400) }) {}
    }
    ui_update_end(ctx, 1.0f / 60.0f);
}

static FlUiCtx* wheel_list_fixture_scaled(f32 scale) {
    FlUiCtx* ctx = render_fixture_get();
    if (ctx == nullptr) {
        return nullptr;
    }
    ctx->layout_width = 320.0f * scale;
    ctx->layout_height = 256.0f * scale;
    ui_set_scale(scale, scale);
    Clay_SetLayoutDimensions((Clay_Dimensions) { .width = ctx->layout_width, .height = ctx->layout_height });
    return ctx;
}

static FlUiCtx* wheel_list_fixture(void) {
    return wheel_list_fixture_scaled(1.0f);
}

UTEST(list_scroll, wheel_goes_to_the_list_under_the_cursor) {
    FlUiCtx* ctx = wheel_list_fixture();
    ASSERT_TRUE_MSG(ctx != nullptr, "render fixture creation failed");
    const FlLayoutId list = ID("wheel_list");
    const u32 area_id = ui_layout_id_to_clay_id(FL_ID("wheel_list_area"));

    for_count(i, 3) {
        wheel_list_frame(ctx, list, (WheelListInput) { .mx = 150.0f, .my = 110.0f });
    }
    wheel_list_frame(ctx, list, (WheelListInput) { .mx = 150.0f, .my = 110.0f, .wheel_y = -2.0f });
    for_count(i, 120) {
        wheel_list_frame(ctx, list, (WheelListInput) { .mx = 150.0f, .my = 110.0f });
    }

    const ScrollAreaState* area = hashmap_get(&ctx->shared->scroll_states, area_id);
    ASSERT_TRUE_MSG(area != nullptr, "the enclosing scroll area has state");
    const f64 list_offset = list_uniform_scroll_offset(ctx->list_uniform_ctx, list.name);
    ASSERT_TRUE_MSG(list_offset > 1.0, "the wheel over the list scrolls the list");
    ASSERT_TRUE_MSG(area->scroll_offset.y == 0.0f, "the enclosing scroll area does not also scroll");

    wheel_list_frame(ctx, list, (WheelListInput) { .mx = 150.0f, .my = 30.0f, .wheel_y = -2.0f });
    wheel_list_frame(ctx, list, (WheelListInput) { .mx = 150.0f, .my = 30.0f });
    ASSERT_TRUE_MSG(area->scroll_offset.y > 0.5f, "the wheel outside the list scrolls the enclosing area");
    ASSERT_TRUE_MSG(list_uniform_scroll_offset(ctx->list_uniform_ctx, list.name) == list_offset,
                    "the list stays put when the wheel lands outside it");
}

UTEST(list_scroll, wheel_over_a_list_that_fits_scrolls_the_enclosing_area) {
    FlUiCtx* ctx = wheel_list_fixture();
    ASSERT_TRUE_MSG(ctx != nullptr, "render fixture creation failed");
    const FlLayoutId list = ID("wheel_short_list");
    const u32 area_id = ui_layout_id_to_clay_id(FL_ID("wheel_list_area"));

    for_count(i, 3) {
        wheel_list_frame(ctx, list, (WheelListInput) { .mx = 150.0f, .my = 30.0f, .rows = 2 });
    }
    const ScrollAreaState* area = hashmap_get(&ctx->shared->scroll_states, area_id);
    ASSERT_TRUE_MSG(area != nullptr, "the enclosing scroll area has state");
    const f32 list_y = 60.0f - area->scroll_offset.y + 20.0f;
    const f32 before = area->scroll_target.y;

    wheel_list_frame(ctx, list, (WheelListInput) { .mx = 150.0f, .my = list_y, .wheel_y = 1.0f, .rows = 2 });
    wheel_list_frame(ctx, list, (WheelListInput) { .mx = 150.0f, .my = list_y, .wheel_y = -1.0f, .rows = 2 });
    wheel_list_frame(ctx, list, (WheelListInput) { .mx = 150.0f, .my = list_y, .wheel_y = -1.0f, .rows = 2 });
    ASSERT_TRUE_MSG(area->scroll_target.y != before, "a list with nothing to scroll leaves the wheel to the area");
    ASSERT_TRUE_MSG(list_uniform_scroll_offset(ctx->list_uniform_ctx, list.name) == 0.0, "the list stays put");
}

UTEST(list_scroll, scrollbar_drag_scrolls_without_selecting) {
    FlUiCtx* ctx = wheel_list_fixture();
    ASSERT_TRUE_MSG(ctx != nullptr, "render fixture creation failed");
    const FlLayoutId list = ID("scrollbar_list");
    FlSelectionSet* set = fl_selection_set_create(0);
    const FlScrollbarDisplayMode mode = FlScrollbarDisplayMode_Always;
    const f32 bar_x = 294.0f;

    for_count(i, 4) {
        wheel_list_frame(ctx, list, (WheelListInput) { .mx = bar_x, .my = 120.0f, .scrollbar_mode = mode, .set = set });
    }
    wheel_list_frame(
        ctx, list,
        (WheelListInput) {
            .mx = bar_x, .my = 120.0f, .held = true, .pressed = true, .scrollbar_mode = mode, .set = set });
    for_count(i, 4) {
        wheel_list_frame(
            ctx, list,
            (WheelListInput) { .mx = bar_x, .my = 158.0f, .held = true, .scrollbar_mode = mode, .set = set });
    }

    const f64 max_scroll = (f64)WHEEL_LIST_ROWS * 26.0 - 100.0;
    const f64 offset = list_uniform_scroll_offset(ctx->list_uniform_ctx, list.name);
    ASSERT_TRUE_MSG(offset > max_scroll * 0.9, "dragging the thumb to the bottom scrolls to the end");
    ASSERT_EQ_MSG((u64)0, fl_selection_set_len(set), "a press on the scrollbar does not start a marquee");

    wheel_list_frame(ctx, list, (WheelListInput) { .mx = bar_x, .my = 158.0f, .scrollbar_mode = mode, .set = set });
    fl_selection_set_destroy(set);
}

static f32 list_row_y(FlLayoutId list, u32 row) {
    const FlLayoutId row_id = list_row_layout_id(list.name, row);
    const Clay_ElementData box = Clay_GetElementData((Clay_ElementId) { .id = ui_layout_id_to_clay_id(row_id) });
    const Clay_ElementData view = Clay_GetElementData((Clay_ElementId) { .id = ui_layout_id_to_clay_id(list) });
    return box.boundingBox.y - view.boundingBox.y;
}

static f64 wheel_scaled_list(FlLayoutId list, f32 scale, u32 rows, f32 wheel_y) {
    FlUiCtx* ctx = wheel_list_fixture_scaled(scale);
    if (ctx == nullptr) {
        return -1.0;
    }
    const WheelListInput idle = { .mx = 150.0f, .my = 130.0f, .rows = rows };
    WheelListInput wheel = idle;
    wheel.wheel_y = wheel_y;
    for_count(i, 3) {
        wheel_list_frame(ctx, list, idle);
    }
    wheel_list_frame(ctx, list, wheel);
    for_count(i, 120) {
        wheel_list_frame(ctx, list, idle);
    }
    wheel_list_fixture();
    return list_uniform_scroll_offset(ctx->list_uniform_ctx, list.name);
}

UTEST(list_scroll, a_scaled_list_that_overflows_its_viewport_scrolls) {
    const f64 offset = wheel_scaled_list(ID("scaled_short_list"), 1.5f, 5, -2.0f);
    ASSERT_TRUE_MSG(offset > 1.0, "five 26 px rows overflow a 100 px viewport at any scale");
}

UTEST(list_scroll, scaled_rows_sit_where_the_scroll_offset_says) {
    const FlLayoutId list = ID("scaled_long_list");
    const f64 offset = wheel_scaled_list(list, 1.5f, WHEEL_LIST_ROWS, -4.0f);
    ASSERT_TRUE_MSG(offset > 1.0, "the wheel scrolled the list");
    ASSERT_NEAR_MSG(4.0f * 39.0f - (f32)offset, list_row_y(list, 4), 0.01f,
                    "row 4 is four 39 px strides down, less the offset");
}

UTEST(list_scroll, rows_at_a_fractional_scale_sit_where_the_scroll_offset_says) {
    const FlLayoutId list = ID("fraction_long_list");
    const f64 offset = wheel_scaled_list(list, 1.3f, WHEEL_LIST_ROWS, -8.0f);
    ASSERT_TRUE_MSG(offset > 1.0, "the wheel scrolled the list");
    ASSERT_NEAR_MSG(9.0f * 34.2f - (f32)offset, list_row_y(list, 9), 0.01f,
                    "a 24 px row is 31.2 px at 1.3 and its 2 px gap snaps to 3 px");
}

UTEST(list_scroll, a_scaled_scrollbar_stays_inside_its_list) {
    FlUiCtx* ctx = wheel_list_fixture_scaled(1.5f);
    ASSERT_TRUE_MSG(ctx != nullptr, "render fixture creation failed");
    const FlLayoutId list = ID("scaled_bar_list");
    const WheelListInput idle = { .mx = 150.0f, .my = 130.0f, .scrollbar_mode = FlScrollbarDisplayMode_Always };
    for_count(i, 4) {
        wheel_list_frame(ctx, list, idle);
    }
    const u32 owner = ui_layout_id_to_clay_id(list);
    const FlLayoutId bar_id = { .name = fl_sprintf_arena(ctx->render_frame_allocator, "_sb_%u", owner) };
    const Clay_BoundingBox bar
        = Clay_GetElementData((Clay_ElementId) { .id = ui_layout_id_to_clay_id(bar_id) }).boundingBox;
    const Clay_BoundingBox view = Clay_GetElementData((Clay_ElementId) { .id = owner }).boundingBox;
    wheel_list_fixture();

    ASSERT_TRUE_MSG(bar.height > 0.0f, "the scrollbar is laid out");
    ASSERT_TRUE_MSG(bar.y >= view.y, "the scrollbar starts inside the list");
    ASSERT_TRUE_MSG(bar.y + bar.height <= view.y + view.height + 0.5f, "the scrollbar ends inside the list");
    ASSERT_TRUE_MSG(bar.x + bar.width <= view.x + view.width + 0.5f, "the scrollbar is inside the right edge");
}

static u64 selected_after_drag_at(FlLayoutId list, f32 x) {
    FlUiCtx* ctx = wheel_list_fixture();
    if (ctx == nullptr) {
        return UINT64_MAX;
    }
    FlSelectionSet* set = fl_selection_set_create(0);
    WheelListInput in = { .mx = x, .my = 70.0f, .scrollbar_mode = FlScrollbarDisplayMode_Always, .set = set };
    for_count(i, 4) {
        wheel_list_frame(ctx, list, in);
    }
    in.held = true;
    in.pressed = true;
    wheel_list_frame(ctx, list, in);
    in.pressed = false;
    in.my = 140.0f;
    for_count(i, 4) {
        wheel_list_frame(ctx, list, in);
    }
    in.held = false;
    ctx->input_state.mouse.buttons_released[FlMouseButton_Left] = true;
    wheel_list_frame(ctx, list, in);
    ctx->input_state.mouse.buttons_released[FlMouseButton_Left] = false;
    wheel_list_frame(ctx, list, in);
    const u64 selected = fl_selection_set_len(set);
    fl_selection_set_destroy(set);
    return selected;
}

UTEST(list_scroll, a_drag_beside_the_thumb_does_not_start_a_marquee) {
    ASSERT_EQ_MSG((u64)0, selected_after_drag_at(ID("bar_strip_right"), 299.0f), "right of the thumb");
    ASSERT_EQ_MSG((u64)0, selected_after_drag_at(ID("bar_strip_left"), 286.0f), "left of the thumb");
}

#define UNIFORM_ROWS 1000u

typedef struct ControlledUniformFrame {
    FlListUniformRange range;
    FlListUniformResult result;
} ControlledUniformFrame;

typedef struct ControlledUniformSpec {
    u32 total;
    FlListUniformOpts opts;
    f32 width;
    f32 height;
    f32 wheel_x;
    f32 wheel_y;
} ControlledUniformSpec;

static ControlledUniformFrame controlled_uniform_frame_spec(FlUiCtx* ctx, FlString id, ControlledUniformSpec spec) {
    ControlledUniformFrame out = { 0 };
    f32 width = spec.width > 0.0f ? spec.width : 300.0f;
    f32 height = spec.height > 0.0f ? spec.height : 240.0f;
    ui_input_set_mouse_position(ctx, width * 0.5f, height * 0.5f);
    ctx->input_state.mouse.buttons[FlMouseButton_Left] = false;
    ctx->input_state.mouse.buttons_pressed[FlMouseButton_Left] = false;
    ui_input_update(ctx, 1.0f / 60.0f);
    ctx->input_state.mouse.wheel_x_cached = spec.wheel_x;
    ctx->input_state.mouse.wheel_y_cached = spec.wheel_y;

    ui_update_begin(ctx);
    ui_layout_area(.sizing = { sizing_fixed(width), sizing_fixed(height) },
                   .direction = FlLayoutDirection_TopToBottom) {
        out.range = fl_list_uniform_begin(id, spec.total, spec.opts);
        f32 row_h = spec.opts.height_hint > 0.0f ? spec.opts.height_hint : 24.0f;
        for (u32 i = out.range.start; i < out.range.end; i++) {
            fl_list_uniform_item_begin(i);
            ui_layout_area(.sizing = { sizing_grow(), sizing_fixed(row_h) }) {}
            fl_list_uniform_item_end();
        }
        out.result = fl_list_uniform_end_result();
    }
    ui_update_end(ctx, 1.0f / 60.0f);
    return out;
}

static ControlledUniformFrame controlled_uniform_frame(FlUiCtx* ctx, FlString id, u32 total, FlListUniformOpts opts) {
    return controlled_uniform_frame_spec(ctx, id, (ControlledUniformSpec) { .total = total, .opts = opts });
}

static FlListUniformRange uniform_frame(FlUiCtx* ctx, FlString id, u32 scroll_to) {
    return controlled_uniform_frame(ctx, id, UNIFORM_ROWS,
                                    (FlListUniformOpts) { .height_hint = 24.0f, .scroll_to = scroll_to })
        .range;
}

static FlListUniformRange uniform_frames(FlUiCtx* ctx, FlString id, u32 scroll_to, u32 frames) {
    FlListUniformRange range = { 0 };
    for_count(i, frames) {
        range = uniform_frame(ctx, id, scroll_to);
    }
    return range;
}

static f64 uniform_offset(FlUiCtx* ctx, FlString id) {
    return list_uniform_scroll_offset(ctx->list_uniform_ctx, id);
}

UTEST(list_scroll, scroll_to_zero_leaves_the_scroll_position_alone) {
    FlUiCtx* ctx = wheel_list_fixture();
    ASSERT_TRUE_MSG(ctx != nullptr, "render fixture creation failed");
    const FlString id = FL_S("uniform_scroll_to_zero");
    const f32 stride = 32.0f;

    uniform_frames(ctx, id, 0, 2);
    list_uniform_nudge_scroll(ctx->list_uniform_ctx, id, 10.0f * stride);
    uniform_frames(ctx, id, 0, 60);
    ASSERT_TRUE_MSG(uniform_offset(ctx, id) == (f64)(10.0f * stride),
                    "zeroed options do not scroll back to the first row");
}

UTEST(list_scroll, scroll_to_takes_the_row_index_plus_one) {
    FlUiCtx* ctx = wheel_list_fixture();
    ASSERT_TRUE_MSG(ctx != nullptr, "render fixture creation failed");
    const FlString id = FL_S("uniform_scroll_to_row");

    FlListUniformRange range = uniform_frames(ctx, id, 501, 240);
    ASSERT_TRUE_MSG(range.start <= 500 && 500 < range.end, "501 brings the row with index 500 into view");

    range = uniform_frames(ctx, id, UNIFORM_ROWS, 240);
    ASSERT_EQ_MSG(UNIFORM_ROWS, range.end, "the row count brings the last row into view");

    uniform_frames(ctx, id, 1, 240);
    ASSERT_TRUE_MSG(uniform_offset(ctx, id) < 0.5, "1 scrolls to the first row");
}

UTEST(list_scroll, scroll_to_past_the_last_row_is_ignored) {
    FlUiCtx* ctx = wheel_list_fixture();
    ASSERT_TRUE_MSG(ctx != nullptr, "render fixture creation failed");
    const FlString id = FL_S("uniform_scroll_to_past");

    uniform_frames(ctx, id, 501, 240);
    const f64 before = uniform_offset(ctx, id);
    uniform_frames(ctx, id, UNIFORM_ROWS + 1, 60);
    ASSERT_TRUE_MSG(uniform_offset(ctx, id) == before, "the scroll position does not move");
}

UTEST(list_scroll, f64_scroll_offset_preserved_with_idle_scrollbar_on_million_rows) {
    FlUiCtx* ctx = wheel_list_fixture();
    ASSERT_TRUE_MSG(ctx != nullptr, "render fixture creation failed");
    const FlString id = FL_S("uniform_f64_million");
    const u32 total = 10000000u;
    const FlListUniformOpts opts = {
        .height_hint = 24.0f,
        .gap = 2.0f,
        .scrollbar_mode = FlScrollbarDisplayMode_Always,
    };
    // Exact in f64, not representable in f32 (f32 rounds 123456789.375 to 123456792.0).
    const f64 target = 123456789.375;

    fl_list_uniform_set_scroll_offset(id, target);
    ControlledUniformFrame f = { 0 };
    for_count(i, 60) {
        f = controlled_uniform_frame(ctx, id, total, opts);
    }

    ASSERT_TRUE_MSG(f.result.viewport_measured, "viewport is measured after layout");
    ASSERT_NEAR_MSG(300.0f, f.result.viewport_width, 0.01f, "measured viewport width");
    ASSERT_NEAR_MSG(240.0f, f.result.viewport_height, 0.01f, "measured viewport height");
    ASSERT_TRUE_MSG(fabs(fl_list_uniform_scroll_offset(id) - target) < 1e-9,
                    "scroll_offset preserves exact f64 precision with idle scrollbar");
    ASSERT_TRUE_MSG(fabs(f.result.scroll_offset - target) < 1e-9,
                    "result.scroll_offset preserves exact f64 precision with idle scrollbar");

    // Verify exact visible range [start, end) for target..target+240 with row=24, stride=26.
    const u32 expected_start = (u32)(floor((target - 24.0) / 26.0) + 1.0);
    const u32 expected_end = (u32)ceil((target + 240.0) / 26.0);
    ASSERT_EQ_MSG(expected_start, f.result.visible_start, "exact visible_start on 10M-row list");
    ASSERT_EQ_MSG(expected_end, f.result.visible_end, "exact visible_end on 10M-row list");
    ASSERT_TRUE_MSG(f.range.start <= f.result.visible_start && f.range.end >= f.result.visible_end,
                    "buffered draw range covers exact visible range");
}

UTEST(list_scroll, set_scroll_offset_clamps_invalid_and_overshoot_values) {
    FlUiCtx* ctx = wheel_list_fixture();
    ASSERT_TRUE_MSG(ctx != nullptr, "render fixture creation failed");
    const FlString id = FL_S("uniform_clamp_offset");
    const u32 total = 100u;
    const FlListUniformOpts opts = { .height_hint = 24.0f, .gap = 2.0f };

    controlled_uniform_frame(ctx, id, total, opts);
    controlled_uniform_frame(ctx, id, total, opts);

    fl_list_uniform_set_scroll_offset(id, -42.5);
    ASSERT_TRUE_MSG(fabs(fl_list_uniform_scroll_offset(id)) < 1e-9, "negative offset clamps to 0");

    fl_list_uniform_set_scroll_offset(id, (f64)NAN);
    ASSERT_TRUE_MSG(fabs(fl_list_uniform_scroll_offset(id)) < 1e-9, "NaN offset clamps to 0");

    fl_list_uniform_set_scroll_offset(id, 1.0e12);
    ControlledUniformFrame f = controlled_uniform_frame(ctx, id, total, opts);
    const f64 max_scroll = (f64)total * 26.0 - 240.0;
    ASSERT_TRUE_MSG(fabs(f.result.scroll_offset - max_scroll) < 1e-6, "overshoot clamps to max_scroll");
    ASSERT_EQ_MSG(total, f.result.visible_end, "clamped to end shows the last row");
}

UTEST(list_scroll, scroll_to_row_top_center_bottom_on_million_row_list) {
    FlUiCtx* ctx = wheel_list_fixture();
    ASSERT_TRUE_MSG(ctx != nullptr, "render fixture creation failed");
    const FlString id = FL_S("uniform_align_million");
    const u32 total = 1000000u;
    const u32 target_row = 500000u;
    const f64 stride = 26.0;
    const f64 row_h = 24.0;
    const f64 vp = 240.0;
    const FlListUniformOpts opts = { .height_hint = 24.0f, .gap = 2.0f };

    controlled_uniform_frame(ctx, id, total, opts);
    controlled_uniform_frame(ctx, id, total, opts);

    fl_list_uniform_scroll_to_row(id, target_row, FlListUniformAlign_Top);
    ControlledUniformFrame f = controlled_uniform_frame(ctx, id, total, opts);
    const f64 expected_top = (f64)target_row * stride;
    ASSERT_TRUE_MSG(fabs(f.result.scroll_offset - expected_top) < 1e-6, "Top places row at viewport top");
    ASSERT_EQ_MSG(target_row, f.result.visible_start, "Top alignment starts at target_row");

    fl_list_uniform_scroll_to_row(id, target_row, FlListUniformAlign_Center);
    f = controlled_uniform_frame(ctx, id, total, opts);
    const f64 expected_center = (f64)target_row * stride + row_h * 0.5 - vp * 0.5;
    ASSERT_TRUE_MSG(fabs(f.result.scroll_offset - expected_center) < 1e-6, "Center centers row in viewport");
    ASSERT_TRUE_MSG(f.result.visible_start < target_row && target_row < f.result.visible_end,
                    "Center keeps target_row inside visible range");

    fl_list_uniform_scroll_to_row(id, target_row, FlListUniformAlign_Bottom);
    f = controlled_uniform_frame(ctx, id, total, opts);
    const f64 expected_bottom = (f64)target_row * stride + row_h - vp;
    ASSERT_TRUE_MSG(fabs(f.result.scroll_offset - expected_bottom) < 1e-6, "Bottom places row at viewport bottom");
    ASSERT_EQ_MSG(target_row + 1u, f.result.visible_end, "Bottom alignment ends right after target_row");

    // Out-of-bounds row is ignored.
    fl_list_uniform_scroll_to_row(id, total, FlListUniformAlign_Top);
    f = controlled_uniform_frame(ctx, id, total, opts);
    ASSERT_TRUE_MSG(fabs(f.result.scroll_offset - expected_bottom) < 1e-6, "out-of-bounds row leaves offset unchanged");
}

UTEST(list_scroll, scroll_to_row_defers_until_first_measured_frame) {
    FlUiCtx* ctx = wheel_list_fixture();
    ASSERT_TRUE_MSG(ctx != nullptr, "render fixture creation failed");
    const FlString id = FL_S("uniform_defer_align");
    const u32 total = 1000000u;
    const u32 target_row = 750000u;
    const FlListUniformOpts opts = { .height_hint = 24.0f, .gap = 2.0f };

    fl_list_uniform_scroll_to_row(id, target_row, FlListUniformAlign_Center);

    // Frame 1: viewport has not been measured yet, command stays deferred.
    ControlledUniformFrame f1 = controlled_uniform_frame(ctx, id, total, opts);
    ASSERT_FALSE_MSG(f1.result.viewport_measured, "frame 1 is unmeasured");
    ASSERT_EQ_MSG(0u, f1.result.visible_start, "unmeasured visible_start is 0");
    ASSERT_EQ_MSG(0u, f1.result.visible_end, "unmeasured visible_end is 0");

    // Frame 2: viewport is now measured, deferred command resolves automatically.
    ControlledUniformFrame f2 = controlled_uniform_frame(ctx, id, total, opts);
    const f64 expected = (f64)target_row * 26.0 + 12.0 - 120.0;
    ASSERT_TRUE_MSG(f2.result.viewport_measured, "frame 2 is measured");
    ASSERT_TRUE_MSG(fabs(f2.result.scroll_offset - expected) < 1e-6,
                    "deferred scroll_to_row resolves on first measured frame");
    ASSERT_TRUE_MSG(f2.result.visible_start <= target_row && target_row < f2.result.visible_end,
                    "target row is visible on frame 2");
}

UTEST(list_scroll, ensure_visible_respects_margin_and_defers_on_first_frame) {
    FlUiCtx* ctx = wheel_list_fixture();
    ASSERT_TRUE_MSG(ctx != nullptr, "render fixture creation failed");
    const FlString id = FL_S("uniform_ensure_visible");
    const u32 total = 1000000u;
    const FlListUniformOpts opts = { .height_hint = 24.0f, .gap = 2.0f };
    const f32 margin = 30.0f;

    // First-frame deferred ensure_visible.
    fl_list_uniform_ensure_visible(id, 200000u, margin);
    ControlledUniformFrame f1 = controlled_uniform_frame(ctx, id, total, opts);
    ASSERT_FALSE_MSG(f1.result.viewport_measured, "frame 1 is unmeasured");

    ControlledUniformFrame f2 = controlled_uniform_frame(ctx, id, total, opts);
    const f64 row_bottom = 200000.0 * 26.0 + 24.0;
    const f64 expected_down = row_bottom + (f64)margin - 240.0;
    ASSERT_TRUE_MSG(f2.result.viewport_measured, "frame 2 is measured");
    ASSERT_TRUE_MSG(fabs(f2.result.scroll_offset - expected_down) < 1e-6,
                    "deferred ensure_visible scrolls down with margin");

    // Row already inside [offset + margin, offset + vp - margin] does not scroll.
    const f64 before = f2.result.scroll_offset;
    fl_list_uniform_ensure_visible(id, 199996u, margin);
    ControlledUniformFrame f3 = controlled_uniform_frame(ctx, id, total, opts);
    ASSERT_TRUE_MSG(fabs(f3.result.scroll_offset - before) < 1e-9, "already-visible row inside margin does not scroll");

    // Row above the inset top scrolls up minimally with margin.
    fl_list_uniform_ensure_visible(id, 199990u, margin);
    ControlledUniformFrame f4 = controlled_uniform_frame(ctx, id, total, opts);
    const f64 expected_up = 199990.0 * 26.0 - (f64)margin;
    ASSERT_TRUE_MSG(fabs(f4.result.scroll_offset - expected_up) < 1e-6, "row above inset top scrolls up with margin");
}

UTEST(list_scroll, uniform_result_and_commands_use_logical_units_at_non_unit_scale) {
    FlUiCtx* ctx = wheel_list_fixture_scaled(1.5f);
    ASSERT_TRUE_MSG(ctx != nullptr, "render fixture creation failed");
    const FlString id = FL_S("uniform_scaled_logical");
    const u32 total = 100000u;
    const FlListUniformOpts opts = { .height_hint = 24.0f, .gap = 2.0f };

    fl_list_uniform_scroll_to_row(id, 50000u, FlListUniformAlign_Top);
    controlled_uniform_frame(ctx, id, total, opts);
    ControlledUniformFrame f = controlled_uniform_frame(ctx, id, total, opts);

    ASSERT_TRUE_MSG(f.result.viewport_measured, "measured at 1.5x scale");
    ASSERT_NEAR_MSG(300.0f, f.result.viewport_width, 0.5f, "viewport_width is reported in logical pixels");
    ASSERT_NEAR_MSG(240.0f, f.result.viewport_height, 0.5f, "viewport_height is reported in logical pixels");
    ASSERT_EQ_MSG(50000u, f.result.visible_start, "Top alignment starts at row 50000 at 1.5x scale");
    ASSERT_TRUE_MSG(f.result.visible_end > 50000u && f.result.visible_end <= 50012u,
                    "exact visible_end matches viewport height at 1.5x scale");

    // Verify logical get/set round-trip and ensure_visible margin scaling at 1.5x.
    const f64 logical_target = 100000.25;
    fl_list_uniform_set_scroll_offset(id, logical_target);
    ControlledUniformFrame f_set = controlled_uniform_frame(ctx, id, total, opts);
    ASSERT_TRUE_MSG(fabs(fl_list_uniform_scroll_offset(id) - logical_target) < 1e-6,
                    "scroll_offset round-trips in logical pixels at 1.5x");
    ASSERT_TRUE_MSG(fabs(f_set.result.scroll_offset - logical_target) < 1e-6,
                    "result.scroll_offset matches logical target at 1.5x");

    fl_list_uniform_ensure_visible(id, 5000u, 30.0f);
    ControlledUniformFrame f_ev = controlled_uniform_frame(ctx, id, total, opts);
    // At 1.5x: row_px = 36, gap_px = 3, stride_px = 39, vp = 360 px, margin = 45 px.
    // Row 5000 is below current offset (150000.375 px), so it scrolls down to (195000 + 36 + 45 - 360) / 1.5 = 129814.
    ASSERT_TRUE_MSG(fabs(f_ev.result.scroll_offset - 129814.0) < 1e-4,
                    "ensure_visible scales logical margin cleanly at 1.5x");
    wheel_list_fixture();
}

UTEST(list_scroll, fractional_row_height_exact_range_matches_million_row_alignment) {
    FlUiCtx* ctx = wheel_list_fixture();
    ASSERT_TRUE_MSG(ctx != nullptr, "render fixture creation failed");
    const FlString id = FL_S("uniform_frac_million");
    const u32 total = 1000050u;
    const u32 target_row = 1000000u;
    const FlListUniformOpts opts = { .height_hint = 15.2f, .gap = 2.0f };

    fl_list_uniform_scroll_to_row(id, target_row, FlListUniformAlign_Top);
    const ControlledUniformSpec spec = { .total = total, .opts = opts, .height = 172.0f };
    controlled_uniform_frame_spec(ctx, id, spec);
    ControlledUniformFrame f = controlled_uniform_frame_spec(ctx, id, spec);

    ASSERT_EQ_MSG(target_row, f.result.visible_start, "fractional height top-align starts at exact row 1,000,000");
    ASSERT_EQ_MSG(target_row + 10u, f.result.visible_end,
                  "172px viewport with 17.2px stride shows exactly 10 rows without off-by-one drift");
}

UTEST(list_scroll, first_frame_controlled_offset_preserved_on_short_viewport) {
    FlUiCtx* ctx = wheel_list_fixture();
    ASSERT_TRUE_MSG(ctx != nullptr, "render fixture creation failed");
    const FlString id = FL_S("uniform_short_vp_restore");
    const u32 total = 100u;
    const FlListUniformOpts opts = { .height_hint = 24.0f, .gap = 2.0f };
    // 100 * 26 - 52 = 2548 is valid for a 52px viewport, though > 5-row fallback max_scroll (2472).
    const f64 initial_offset = 2548.0;

    fl_list_uniform_set_scroll_offset(id, initial_offset);
    const ControlledUniformSpec spec = { .total = total, .opts = opts, .height = 52.0f };
    controlled_uniform_frame_spec(ctx, id, spec);
    ControlledUniformFrame f2 = controlled_uniform_frame_spec(ctx, id, spec);

    ASSERT_TRUE_MSG(f2.result.viewport_measured, "short viewport measured on frame 2");
    ASSERT_NEAR_MSG(52.0f, f2.result.viewport_height, 0.01f, "short viewport height");
    ASSERT_TRUE_MSG(fabs(f2.result.scroll_offset - initial_offset) < 1e-6,
                    "initial offset near end of short viewport is not lost to 5-row fallback clamp");
}

static ControlledUniformFrame collapsed_uniform_frame(FlUiCtx* ctx, FlString id, u32 total, FlListUniformOpts opts) {
    ControlledUniformFrame out = { 0 };
    ui_input_set_mouse_position(ctx, 150.0f, 120.0f);
    ui_input_update(ctx, 1.0f / 60.0f);
    ctx->input_state.mouse.wheel_x_cached = 0.0f;
    ctx->input_state.mouse.wheel_y_cached = 0.0f;

    ui_update_begin(ctx);
    // Parent is 240px tall and its first child takes all 240px, leaving 0px height for the list container.
    ui_layout_area(.sizing = { sizing_fixed(300), sizing_fixed(240) }, .direction = FlLayoutDirection_TopToBottom) {
        ui_layout_area(.sizing = { sizing_grow(), sizing_fixed(240) }) {}
        out.range = fl_list_uniform_begin(id, total, opts);
        for (u32 i = out.range.start; i < out.range.end; i++) {
            fl_list_uniform_item_begin(i);
            ui_layout_area(.sizing = { sizing_grow(), sizing_fixed(24) }) {}
            fl_list_uniform_item_end();
        }
        out.result = fl_list_uniform_end_result();
    }
    ui_update_end(ctx, 1.0f / 60.0f);
    return out;
}

UTEST(list_scroll, collapsed_list_clears_measurement_and_defers_scroll_until_reopened) {
    FlUiCtx* ctx = wheel_list_fixture();
    ASSERT_TRUE_MSG(ctx != nullptr, "render fixture creation failed");
    const FlString id = FL_S("uniform_collapse_reopen");
    const u32 total = 1000u;
    const FlListUniformOpts opts = { .height_hint = 24.0f, .gap = 2.0f };

    // Measure at 240px.
    const ControlledUniformSpec open_spec = { .total = total, .opts = opts, .height = 240.0f };
    controlled_uniform_frame_spec(ctx, id, open_spec);
    ControlledUniformFrame open = controlled_uniform_frame_spec(ctx, id, open_spec);
    ASSERT_TRUE_MSG(open.result.viewport_measured, "initially measured");

    // Collapse to 0px height and queue scroll_to_row while collapsed.
    collapsed_uniform_frame(ctx, id, total, opts);
    fl_list_uniform_scroll_to_row(id, 500u, FlListUniformAlign_Center);
    ControlledUniformFrame collapsed = collapsed_uniform_frame(ctx, id, total, opts);
    ASSERT_FALSE_MSG(collapsed.result.viewport_measured, "collapsed list reports unmeasured");
    ASSERT_EQ_MSG(0u, collapsed.result.visible_start, "collapsed visible_start is 0");
    ASSERT_EQ_MSG(0u, collapsed.result.visible_end, "collapsed visible_end is 0");

    // Reopen at 160px height: deferred command resolves against 160px (not stale 240px).
    const ControlledUniformSpec reopen_spec = { .total = total, .opts = opts, .height = 160.0f };
    controlled_uniform_frame_spec(ctx, id, reopen_spec);
    ControlledUniformFrame reopened = controlled_uniform_frame_spec(ctx, id, reopen_spec);
    const f64 expected = 500.0 * 26.0 + 12.0 - 80.0;
    ASSERT_TRUE_MSG(reopened.result.viewport_measured, "reopened list is measured");
    ASSERT_NEAR_MSG(160.0f, reopened.result.viewport_height, 0.01f, "reopened height is 160");
    ASSERT_TRUE_MSG(fabs(reopened.result.scroll_offset - expected) < 1e-6,
                    "deferred scroll_to_row resolves against reopened 160px height");
}

UTEST(list_scroll, skipped_frame_preserves_cached_viewport_and_controlled_offset) {
    FlUiCtx* ctx = wheel_list_fixture();
    ASSERT_TRUE_MSG(ctx != nullptr, "render fixture creation failed");
    const FlListUniformOpts opts = { .height_hint = 24.0f, .gap = 2.0f };

    // Tall viewport: hiding for a frame (retiring item_state) must not drop back to the 5-row estimate.
    const FlString id_tall = FL_S("uniform_skip_tall");
    const ControlledUniformSpec tall_spec = { .total = 100u, .opts = opts, .height = 560.0f };
    controlled_uniform_frame_spec(ctx, id_tall, tall_spec);
    ControlledUniformFrame before_tall = controlled_uniform_frame_spec(ctx, id_tall, tall_spec);

    // Short viewport (< 5 rows) at a controlled offset near the end.
    const FlString id_short = FL_S("uniform_skip_short");
    const ControlledUniformSpec short_spec = { .total = 100u, .opts = opts, .height = 52.0f };
    const f64 end_offset = 2548.0;
    fl_list_uniform_set_scroll_offset(id_short, end_offset);
    controlled_uniform_frame_spec(ctx, id_short, short_spec);
    ControlledUniformFrame before_short = controlled_uniform_frame_spec(ctx, id_short, short_spec);
    ASSERT_TRUE_MSG(fabs(before_short.result.scroll_offset - end_offset) < 1e-6, "short offset established");

    // Emit an empty frame so retire_stale_items drops both lists from item_state.
    ui_update_begin(ctx);
    ui_layout_area(.sizing = { sizing_fixed(300), sizing_fixed(240) }) {}
    ui_update_end(ctx, 1.0f / 60.0f);

    ControlledUniformFrame after_tall = controlled_uniform_frame_spec(ctx, id_tall, tall_spec);
    ASSERT_TRUE_MSG(after_tall.result.viewport_measured, "tall list stays measured on reshown frame");
    ASSERT_EQ_MSG(before_tall.range.end, after_tall.range.end, "tall draw range is unchanged on reshown frame");

    ControlledUniformFrame after_short = controlled_uniform_frame_spec(ctx, id_short, short_spec);
    ASSERT_TRUE_MSG(after_short.result.viewport_measured, "short list stays measured on reshown frame");
    ASSERT_TRUE_MSG(fabs(after_short.result.scroll_offset - end_offset) < 1e-6,
                    "short viewport preserves exact controlled f64 offset across a skipped frame");
}

UTEST(list_scroll, ensure_visible_is_stable_for_oversized_rows_and_preserves_wheel_when_noop) {
    FlUiCtx* ctx = wheel_list_fixture();
    ASSERT_TRUE_MSG(ctx != nullptr, "render fixture creation failed");
    const u32 total = 100u;

    // Oversized 300px row in 240px viewport must not oscillate across repeated ensure_visible calls.
    const FlString id_tall = FL_S("uniform_oversized_row");
    const FlListUniformOpts tall_opts = { .height_hint = 300.0f, .gap = 2.0f };
    controlled_uniform_frame(ctx, id_tall, total, tall_opts);
    controlled_uniform_frame(ctx, id_tall, total, tall_opts);

    fl_list_uniform_ensure_visible(id_tall, 10u, 20.0f);
    ControlledUniformFrame t1 = controlled_uniform_frame(ctx, id_tall, total, tall_opts);
    fl_list_uniform_ensure_visible(id_tall, 10u, 20.0f);
    ControlledUniformFrame t2 = controlled_uniform_frame(ctx, id_tall, total, tall_opts);
    ASSERT_TRUE_MSG(fabs(t1.result.scroll_offset - 10.0 * 302.0) < 1e-6, "oversized row aligns to top");
    ASSERT_TRUE_MSG(fabs(t2.result.scroll_offset - t1.result.scroll_offset) < 1e-9,
                    "repeated ensure_visible on oversized row does not oscillate");

    // No-op ensure_visible must not cancel wheel scrolling while the row stays inside the inset viewport.
    const FlString id_wheel = FL_S("uniform_noop_wheel");
    const FlListUniformOpts opts = { .height_hint = 24.0f, .gap = 2.0f };
    const ControlledUniformSpec idle_spec = { .total = total, .opts = opts };
    const ControlledUniformSpec wheel_spec = { .total = total, .opts = opts, .wheel_y = -1.0f };
    controlled_uniform_frame_spec(ctx, id_wheel, idle_spec);
    controlled_uniform_frame_spec(ctx, id_wheel, idle_spec);
    fl_list_uniform_scroll_to_row(id_wheel, 10u, FlListUniformAlign_Top);
    ControlledUniformFrame start = controlled_uniform_frame_spec(ctx, id_wheel, idle_spec);

    // Row 15 is well inside [260 + 20, 500 - 20]; scrolling down one notch still leaves row 15 inside.
    fl_list_uniform_ensure_visible(id_wheel, 15u, 20.0f);
    controlled_uniform_frame_spec(ctx, id_wheel, wheel_spec);
    ControlledUniformFrame after = { 0 };
    for_count(i, 10) {
        fl_list_uniform_ensure_visible(id_wheel, 15u, 20.0f);
        after = controlled_uniform_frame_spec(ctx, id_wheel, idle_spec);
    }
    ASSERT_TRUE_MSG(after.result.scroll_offset > start.result.scroll_offset + 10.0,
                    "no-op ensure_visible lets wheel smooth-scroll advance");
}

UTEST(list_scroll, scroll_exact_visible_range_handles_gaps_and_non_finite_inputs) {
    // Viewport lying entirely inside the gap [24, 26) between row 0 and row 1 yields empty range [1, 1).
    ScrollRange in_gap = scroll_exact_visible_range(24.5, 1.0, 24.0, 26.0, 1000u);
    ASSERT_EQ_MSG(1u, in_gap.start, "gap start");
    ASSERT_EQ_MSG(1u, in_gap.end, "gap end equals start");

    ScrollRange nan_off = scroll_exact_visible_range((f64)NAN, 240.0, 24.0, 26.0, 1000u);
    ASSERT_EQ_MSG(0u, nan_off.start, "NaN offset start");
    ASSERT_EQ_MSG(0u, nan_off.end, "NaN offset end");

    ScrollRange inf_vp = scroll_exact_visible_range(0.0, (f64)INFINITY, 24.0, 26.0, 1000u);
    ASSERT_EQ_MSG(0u, inf_vp.start, "Inf viewport start");
    ASSERT_EQ_MSG(0u, inf_vp.end, "Inf viewport end");

    ScrollRange tiny_stride = scroll_exact_visible_range(100.0, 240.0, 1.0e-30, 1.0e-30, 1000u);
    ASSERT_EQ_MSG(1000u, tiny_stride.start, "tiny stride clamps to total");
    ASSERT_EQ_MSG(1000u, tiny_stride.end, "tiny stride clamps to total");
}

UTEST(list_scroll, no_gap_packs_rows_with_zero_gap) {
    FlUiCtx* ctx = wheel_list_fixture();
    ASSERT_TRUE_MSG(ctx != nullptr, "render fixture creation failed");
    const FlString id = FL_S("uniform_no_gap");
    const FlListUniformOpts opts = { .height_hint = 20.0f, .gap = 10.0f, .no_gap = true };

    controlled_uniform_frame(ctx, id, 100u, opts);
    ControlledUniformFrame f = controlled_uniform_frame(ctx, id, 100u, opts);
    ASSERT_EQ_MSG(0u, f.result.visible_start, "starts at row 0");
    ASSERT_EQ_MSG(12u, f.result.visible_end, "240px / 20px = 12 tightly packed rows with zero gap");

    fl_list_uniform_scroll_to_row(id, 50u, FlListUniformAlign_Top);
    ControlledUniformFrame scrolled = controlled_uniform_frame(ctx, id, 100u, opts);
    ASSERT_TRUE_MSG(fabs(scrolled.result.scroll_offset - 1000.0) < 1e-6,
                    "row 50 top is 50 * 20 with no_gap (gap ignored)");
}

UTEST(list_scroll, immediate_scroll_snaps_wheel_delta_on_same_frame) {
    FlUiCtx* ctx = wheel_list_fixture();
    ASSERT_TRUE_MSG(ctx != nullptr, "render fixture creation failed");
    const FlString id = FL_S("uniform_immediate_wheel");
    const FlListUniformOpts opts
        = { .height_hint = 24.0f, .gap = 2.0f, .content_width = 1200.0, .immediate_scroll = true };
    const ControlledUniformSpec idle = { .total = 200u, .opts = opts };
    const ControlledUniformSpec wheel_y = { .total = 200u, .opts = opts, .wheel_y = -3.0f };
    const ControlledUniformSpec wheel_x = { .total = 200u, .opts = opts, .wheel_x = -2.0f };

    controlled_uniform_frame_spec(ctx, id, idle);
    controlled_uniform_frame_spec(ctx, id, idle);

    // Default wheel speed is 30 px/notch; -3.0 notches must land at 90.0 px on this very frame.
    ControlledUniformFrame snapped_y = controlled_uniform_frame_spec(ctx, id, wheel_y);
    ASSERT_TRUE_MSG(fabs(snapped_y.result.scroll_offset - 90.0) < 1e-6,
                    "immediate_scroll snaps vertical wheel delta on the same frame");
    ControlledUniformFrame settled = controlled_uniform_frame_spec(ctx, id, idle);
    ASSERT_TRUE_MSG(fabs(settled.result.scroll_offset - 90.0) < 1e-6,
                    "no residual smooth-scroll drift on following idle frame");

    // Horizontal wheel snaps immediately on the same frame without moving vertical scroll.
    ControlledUniformFrame snapped_x = controlled_uniform_frame_spec(ctx, id, wheel_x);
    ASSERT_TRUE_MSG(fabs(snapped_x.result.scroll_offset_x - 60.0) < 1e-6,
                    "immediate_scroll snaps horizontal wheel delta on the same frame");
    ASSERT_TRUE_MSG(fabs(snapped_x.result.scroll_offset - 90.0) < 1e-6,
                    "horizontal wheel leaves vertical scroll unchanged");

    // scroll_to without wheel input still eases rather than jumping immediately.
    FlListUniformOpts ease_opts = opts;
    ease_opts.scroll_to = 100u;
    const ControlledUniformSpec ease_spec = { .total = 200u, .opts = ease_opts };
    ControlledUniformFrame easing = controlled_uniform_frame_spec(ctx, id, ease_spec);
    const f64 target_y = 99.0 * 26.0 - 240.0 * 0.33;
    ASSERT_TRUE_MSG(easing.result.scroll_offset > 90.0 && easing.result.scroll_offset < target_y - 10.0,
                    "scroll_to still eases toward target when immediate_scroll is set without wheel input");
}

UTEST(list_scroll, scroll_to_row_align_clamps_and_defers_fractional_positions) {
    FlUiCtx* ctx = wheel_list_fixture();
    ASSERT_TRUE_MSG(ctx != nullptr, "render fixture creation failed");
    const FlString id = FL_S("uniform_frac_align");
    const u32 total = 1000u;
    const u32 target_row = 500u;
    const FlListUniformOpts opts = { .height_hint = 24.0f, .gap = 2.0f };

    // Deferred fractional align before frame 1 resolves on frame 2.
    fl_list_uniform_scroll_to_row_align(id, target_row, 0.25f);
    ControlledUniformFrame f1 = controlled_uniform_frame(ctx, id, total, opts);
    ASSERT_FALSE_MSG(f1.result.viewport_measured, "frame 1 unmeasured");

    ControlledUniformFrame f2 = controlled_uniform_frame(ctx, id, total, opts);
    const f64 expected_q = 500.0 * 26.0 + (24.0 - 240.0) * 0.25;
    ASSERT_TRUE_MSG(fabs(f2.result.scroll_offset - expected_q) < 1e-6,
                    "deferred align 0.25 resolves to row_top + (row_h - vp) * 0.25");

    // Clamping: < 0 clamps to 0.0 (Top), > 1 clamps to 1.0 (Bottom), NaN clamps to 0.0 (Top).
    fl_list_uniform_scroll_to_row_align(id, target_row, -0.5f);
    ControlledUniformFrame f_lo = controlled_uniform_frame(ctx, id, total, opts);
    ASSERT_TRUE_MSG(fabs(f_lo.result.scroll_offset - 500.0 * 26.0) < 1e-6, "negative align clamps to Top");

    fl_list_uniform_scroll_to_row_align(id, target_row, 2.5f);
    ControlledUniformFrame f_hi = controlled_uniform_frame(ctx, id, total, opts);
    ASSERT_TRUE_MSG(fabs(f_hi.result.scroll_offset - (500.0 * 26.0 + 24.0 - 240.0)) < 1e-6,
                    "align > 1 clamps to Bottom");

    fl_list_uniform_scroll_to_row_align(id, target_row, (f32)NAN);
    ControlledUniformFrame f_nan = controlled_uniform_frame(ctx, id, total, opts);
    ASSERT_TRUE_MSG(fabs(f_nan.result.scroll_offset - 500.0 * 26.0) < 1e-6, "NaN align defaults to Top");
}

static void run_slider_in_list_uniform_frame(FlUiCtx* ctx, FlString list_id, FlVec2 mouse, f32 wheel_y, float* value) {
    ui_input_set_mouse_position(ctx, mouse.x, mouse.y);
    ui_input_update(ctx, 1.0f / 60.0f);
    ctx->input_state.mouse.wheel_x_cached = 0.0f;
    ctx->input_state.mouse.wheel_y_cached = wheel_y;

    ui_update_begin(ctx);
    ui_layout_area(.sizing = { sizing_fixed(300), sizing_fixed(200) }, .direction = FlLayoutDirection_TopToBottom) {
        FlListUniformRange r
            = list_uniform_begin(ctx->list_uniform_ctx, list_id, 50u,
                                 (FlListUniformOpts) { .height_hint = 56.0f, .gap = 4.0f, .immediate_scroll = true });
        for (u32 i = r.start; i < r.end; i++) {
            list_uniform_item_begin(ctx->list_uniform_ctx, i);
            if (i == 0) {
                ui_slider_float(FL_S("lu_row0_slider"), value, 0.0f, 100.0f, .step = 5.0f);
            } else {
                ui_layout_area(.sizing = { sizing_grow(), sizing_fixed(56) }) {}
            }
            list_uniform_item_end(ctx->list_uniform_ctx);
        }
        list_uniform_end(ctx->list_uniform_ctx);
    }
    ui_update_end(ctx, 1.0f / 60.0f);
}

UTEST(list_scroll, wheel_over_scroll_target_inside_list_uniform_does_not_scroll_list) {
    FlUiCtx* ctx = wheel_list_fixture();
    ASSERT_TRUE_MSG(ctx != nullptr, "render fixture creation failed");

    const FlString list_id = FL_S("lu_slider_wheel");
    const FlVec2 off = { -10.0f, -10.0f };
    float value = 50.0f;
    run_slider_in_list_uniform_frame(ctx, list_id, off, 0.0f, &value);
    run_slider_in_list_uniform_frame(ctx, list_id, off, 0.0f, &value);

    const FlElementState slider = ui_get_element_state(ID("lu_row0_slider"));
    ASSERT_TRUE_MSG(slider.found, "slider inside ListUniform row was laid out");
    const FlVec2 center = { slider.pos.x + slider.size.x * 0.5f, slider.pos.y + slider.size.y * 0.5f };

    run_slider_in_list_uniform_frame(ctx, list_id, center, 0.0f, &value);
    run_slider_in_list_uniform_frame(ctx, list_id, center, 0.0f, &value);
    run_slider_in_list_uniform_frame(ctx, list_id, center, -1.0f, &value);

    ASSERT_NEAR_MSG((double)value, 45.0, 0.01, "wheel over slider inside ListUniform adjusts slider");
    ASSERT_NEAR_MSG(list_uniform_scroll_offset(ctx->list_uniform_ctx, list_id), 0.0, 0.01,
                    "enclosing ListUniform must not also scroll when wheeling over a child scroll_target");
}

UTEST(list_scroll, ensure_visible_uses_current_offset_and_shrink_clamps_vertical_target) {
    FlUiCtx* ctx = wheel_list_fixture();
    ASSERT_TRUE_MSG(ctx != nullptr, "render fixture creation failed");
    const FlString id = FL_S("uniform_shrink_and_ensure");
    const FlListUniformOpts opts = { .height_hint = 24.0f, .gap = 2.0f };

    // Measure viewport (240px tall, 26px stride).
    controlled_uniform_frame(ctx, id, 200u, opts);
    controlled_uniform_frame(ctx, id, 200u, opts);

    // Start smooth-scrolling toward row 100 so scroll_target is far ahead of scroll_offset.
    FlListUniformOpts ease_opts = opts;
    ease_opts.scroll_to = 100u;
    ControlledUniformFrame easing = controlled_uniform_frame(ctx, id, 200u, ease_opts);
    ASSERT_TRUE_MSG(easing.result.scroll_offset < 1000.0, "smooth scroll_offset is still well above row 99");

    // ensure_visible for row 99 must compare against current scroll_offset (not scroll_target) and snap it into view.
    fl_list_uniform_ensure_visible(id, 99u, 0.0f);
    ControlledUniformFrame snapped = controlled_uniform_frame(ctx, id, 200u, opts);
    const f64 row99_top = 99.0 * 26.0;
    const f64 row99_bottom = row99_top + 24.0;
    ASSERT_TRUE_MSG(snapped.result.scroll_offset + 240.0 >= row99_bottom - 1e-3,
                    "ensure_visible snapped offset so row 99 is actually visible");

    // Shrink the list to 10 rows (content = 260px, max_scroll = 20px) and settle one frame, then grow back to 200.
    // Vertical scroll_target must have been clamped on shrink so growing back does not jump toward the stale target.
    ControlledUniformFrame shrunk = controlled_uniform_frame(ctx, id, 10u, opts);
    ASSERT_NEAR_MSG(shrunk.result.scroll_offset, 20.0, 0.1, "offset clamps to shrunk max_scroll");
    ControlledUniformFrame regrown = controlled_uniform_frame(ctx, id, 200u, opts);
    ASSERT_NEAR_MSG(
        regrown.result.scroll_offset, 20.0, 0.1,
        "vertical scroll_target was clamped on shrink so regrowing does not pull offset toward stale target");
}
