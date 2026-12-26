// scroll area and wheel tests

#include "render/common.h"

// fl_floating_area, fl_floating_area_id and fl_scroll_area_id. Each opens exactly one logical container and
// closes it, so Clay's open-element id returns to the baseline after every macro. The fl_floating_area without an
// id shows that the FL_ID_INT(__LINE__) seed expands to a usable id.

UTEST(render, floating_scroll_area_macros) {
    FlUiCtx* ctx = render_fixture_get();
    ASSERT_TRUE_MSG(ctx != nullptr, "render fixture creation failed");

    ctx->layout_width = 256.0f;
    ctx->layout_height = 256.0f;
    Clay_SetLayoutDimensions((Clay_Dimensions) { .width = 256.0f, .height = 256.0f });

    ui_update_begin(ctx);

    // The baseline open element is the root opened by ui_update_begin. Every macro below returns to it.
    const uint32_t base_open = Clay_GetOpenElementId();

    // Floating with no id: FL_ID_INT("_Floating", __LINE__) gives each call site its own id.
    uint32_t floating_open = base_open;
    fl_floating_area(.attach_to = FlFloatingAttachTo_Root, .z_index = 100,
                     .sizing = { sizing_fixed(120), sizing_fixed(120) }) {
        floating_open = Clay_GetOpenElementId();
    }
    ASSERT_NE_MSG(base_open, floating_open, "fl_floating_area must open its container");
    ASSERT_EQ_MSG(base_open, Clay_GetOpenElementId(), "fl_floating_area must close exactly what it opened");

    // Floating with an explicit id, closed by fl_layout_end.
    fl_floating_area_id(FL_ID("floating_dialog"), .attach_to = FlFloatingAttachTo_Root, .z_index = 101,
                        .sizing = { sizing_fixed(80), sizing_fixed(80) }) {}
    ASSERT_EQ_MSG(base_open, Clay_GetOpenElementId(), "fl_floating_area_id must close exactly what it opened");

    // The scroll area opens a clipping container and closes with fl_scroll_area_end.
    uint32_t scroll_open = base_open;
    fl_scroll_area_id(FL_ID("scroll_region"), .sizing = { sizing_grow(), sizing_grow() }, .show_scrollbar = true) {
        scroll_open = Clay_GetOpenElementId();
    }
    ASSERT_NE_MSG(base_open, scroll_open, "fl_scroll_area_id must open its container");
    ASSERT_EQ_MSG(base_open, Clay_GetOpenElementId(), "fl_scroll_area_id must close exactly what it opened");

    ui_update_end(ctx, 1.0f / 60.0f);
}

// ui_scroll's visibility, scroll-to-widget and content-extent paths read the scroll container's screen rect from
// item_state, which has it because fl_scroll_area_begin registers the container with ui_track_element. A fixed
// 200x80 viewport holds eight 60px buttons (480px of content), so only the top button is on screen.

// One frame: a grow-to-fill scroll area holding eight MD buttons stacked top to bottom.
static void scroll_vis_frame(FlUiCtx* ctx) {
    ui_update_begin(ctx);
    fl_scroll_area_id(FL_ID("scroll_vis_area"), .sizing = { sizing_grow(), sizing_grow() },
                      .direction = FlLayoutDirection_TopToBottom) {
        ui_button(FL_S("svb0"));
        ui_button(FL_S("svb1"));
        ui_button(FL_S("svb2"));
        ui_button(FL_S("svb3"));
        ui_button(FL_S("svb4"));
        ui_button(FL_S("svb5"));
        ui_button(FL_S("svb6"));
        ui_button(FL_S("svb7"));
    }
    ui_update_end(ctx, 1.0f / 60.0f);
}

UTEST(render, scroll_widget_visibility_reroute) {
    FlUiCtx* ctx = render_fixture_get();
    ASSERT_TRUE_MSG(ctx != nullptr, "render fixture creation failed");

    render_set_layout(ctx, 200.0f, 80.0f);

    // Two frames. Frame 1 lays out and fills item_state and the scroll content and viewport sizes. Frame 2 reads
    // them back, since the item_state reads lag one frame.
    scroll_vis_frame(ctx);
    scroll_vis_frame(ctx);

    // svb0 is at the top of the 80px viewport. svb7 is 420px down and fully clipped. Clay emits no command for
    // it, so it is absent from item_state and reports as not visible.
    ASSERT_TRUE_MSG(ui_is_widget_visible(ID("svb0")), "top child must be visible in the scroll viewport");
    ASSERT_FALSE_MSG(ui_is_widget_visible(ID("svb7")),
                     "last child is fully clipped below the viewport and must not be visible");

    // The content extent is the real content size, 480px > 80px, and not the viewport-size fallback.
    FlScrollContainerExtent extent = ui_get_scroll_container_extent(ui_layout_id_to_clay_id(FL_ID("scroll_vis_area")));
    ASSERT_TRUE_MSG(extent.found, "scroll container extent must be queryable after two frames");
    ASSERT_TRUE_MSG(extent.content_extent.y > extent.viewport_size.y,
                    "content extent must exceed the viewport (real content dims, not the viewport fallback)");

    // svb1 straddles the viewport's bottom edge (y 60..120), so it is partially emitted and present in
    // item_state, which a scroll target has to be. Immediate mode sets the offset now, and calling before the
    // next frame's scroll_area_begin lets that frame's clip use it.
    ui_scroll_to_widget_ex(ID("svb1"), (FlScrollToOptions) { .immediate = true });
    scroll_vis_frame(ctx);

    ASSERT_TRUE_MSG(ui_is_widget_visible(ID("svb1")), "after scroll-to-widget svb1 must be visible");
    ASSERT_FALSE_MSG(ui_is_widget_visible(ID("svb0")),
                     "after scrolling down, the former top child must no longer be visible");
}

// fl_scroll_area_begin applies the wheel tick only to the scroll area the cursor is over. Two sibling scroll
// areas are open in the same frame, and the shared cached wheel delta scrolls only one. The hover test reads the
// container's screen rect from the previous frame's layout (item_state), so the scene runs one warm-up frame
// before the wheel frame.

// One frame: two 100x80 vertical scroll areas, A left and B right, separated by a 100px spacer so their rects
// never touch. Each holds eight buttons, so the content is taller than the 80px viewport and can scroll.
static void scroll_wheel_frame(FlUiCtx* ctx, f32 mx, f32 my, f32 wheel_y) {
    ctx->input_state.mouse.x = mx;
    ctx->input_state.mouse.y = my;
    ctx->input_state.mouse.wheel_x_cached = 0.0f;
    ctx->input_state.mouse.wheel_y_cached = wheel_y;

    ui_update_begin(ctx);
    ui_layout_area(.sizing = { sizing_grow(), sizing_grow() }) {
        fl_scroll_area_id(FL_ID("wheel_area_a"), .sizing = { sizing_fixed(100), sizing_fixed(80) },
                          .direction = FlLayoutDirection_TopToBottom) {
            ui_button(FL_S("wa0"));
            ui_button(FL_S("wa1"));
            ui_button(FL_S("wa2"));
            ui_button(FL_S("wa3"));
            ui_button(FL_S("wa4"));
            ui_button(FL_S("wa5"));
            ui_button(FL_S("wa6"));
            ui_button(FL_S("wa7"));
        }
        ui_layout_area(.sizing = { sizing_fixed(100), sizing_fixed(80) }) {}
        fl_scroll_area_id(FL_ID("wheel_area_b"), .sizing = { sizing_fixed(100), sizing_fixed(80) },
                          .direction = FlLayoutDirection_TopToBottom) {
            ui_button(FL_S("wb0"));
            ui_button(FL_S("wb1"));
            ui_button(FL_S("wb2"));
            ui_button(FL_S("wb3"));
            ui_button(FL_S("wb4"));
            ui_button(FL_S("wb5"));
            ui_button(FL_S("wb6"));
            ui_button(FL_S("wb7"));
        }
    }
    ui_update_end(ctx, 1.0f / 60.0f);
}

UTEST(render, scroll_wheel_hover_gate) {
    FlUiCtx* ctx = render_fixture_get();
    ASSERT_TRUE_MSG(ctx != nullptr, "render fixture creation failed");

    // ui_scale 1 at a fixed size makes logical == physical, so mouse coords compare directly with the container
    // rects.
    render_set_layout(ctx, 1920.0f, 1080.0f);

    const u32 id_a = ui_layout_id_to_clay_id(FL_ID("wheel_area_a"));
    const u32 id_b = ui_layout_id_to_clay_id(FL_ID("wheel_area_b"));

    // Warm-up: no wheel and the cursor parked away from both areas, so both containers' screen rects are in
    // item_state and their content and viewport sizes are recorded for the next frame's max scroll.
    scroll_wheel_frame(ctx, 1000.0f, 1000.0f, 0.0f);
    scroll_wheel_frame(ctx, 1000.0f, 1000.0f, 0.0f);

    ScrollAreaState* sa = hashmap_get(&ctx->shared->scroll_states, id_a);
    ScrollAreaState* sb = hashmap_get(&ctx->shared->scroll_states, id_b);
    ASSERT_TRUE_MSG(sa != nullptr && sb != nullptr, "both scroll areas must have persistent state after layout");
    ASSERT_NEAR_MSG(0.0, (double)sa->scroll_offset.y, 0.001, "area A starts unscrolled");
    ASSERT_NEAR_MSG(0.0, (double)sb->scroll_offset.y, 0.001, "area B starts unscrolled");

    // Wheel frame: the cursor is over area A, whose rect is [0..100]x[0..80] at the root origin, and a negative
    // wheel delta gives a positive scroll. Only A is hovered, so only A consumes the tick.
    scroll_wheel_frame(ctx, 50.0f, 40.0f, -2.0f);

    sa = hashmap_get(&ctx->shared->scroll_states, id_a);
    sb = hashmap_get(&ctx->shared->scroll_states, id_b);
    ASSERT_TRUE_MSG(sa->scroll_offset.y > 0.5f, "the hovered scroll area consumes the wheel and scrolls");
    ASSERT_NEAR_MSG(0.0, (double)sb->scroll_offset.y, 0.001,
                    "the unhovered scroll area must not move when the wheel is delivered to its sibling");
}

// The wheel goes only to the innermost hovered scroll area, and hover is cut by the clip chain the hit tester
// uses. The outer area (200x80) holds a header_h spacer, then an inner area (100x60 at y = header_h), then a
// tall spacer so the outer has room to scroll.

typedef struct NestedFrame {
    f32 mx;
    f32 my;
    f32 wheel_y;
    f32 header_h;
} NestedFrame;

static void scroll_nested_frame(FlUiCtx* ctx, const NestedFrame* in) {
    const f32 header_h = in->header_h;
    ctx->input_state.mouse.x = in->mx;
    ctx->input_state.mouse.y = in->my;
    ctx->input_state.mouse.wheel_x_cached = 0.0f;
    ctx->input_state.mouse.wheel_y_cached = in->wheel_y;

    ui_update_begin(ctx);
    fl_scroll_area_id(FL_ID("nest_outer"), .sizing = { sizing_fixed(200), sizing_fixed(80) },
                      .direction = FlLayoutDirection_TopToBottom) {
        ui_layout_area(.sizing = { sizing_fixed(100), sizing_fixed(header_h) }) {}
        fl_scroll_area_id(FL_ID("nest_inner"), .sizing = { sizing_fixed(100), sizing_fixed(60) },
                          .direction = FlLayoutDirection_TopToBottom) {
            ui_layout_area(.sizing = { sizing_fixed(100), sizing_fixed(400) }) {}
        }
        ui_layout_area(.sizing = { sizing_fixed(100), sizing_fixed(400) }) {}
    }
    ui_update_end(ctx, 1.0f / 60.0f);
}

static void scroll_nested_setup(FlUiCtx* ctx, f32 header_h) {
    render_set_layout(ctx, 1920.0f, 1080.0f);

    // Start both areas unscrolled.
    for_each_hashmap(&ctx->shared->scroll_states, id, state) {
        (void)id;
        state->scroll_offset = (FlVec2) { 0 };
        state->scroll_target = (FlVec2) { 0 };
    }

    // Two warm-up frames with the cursor parked away, so layout rects and content sizes are recorded.
    scroll_nested_frame(ctx, &(NestedFrame) { 1000.0f, 1000.0f, 0.0f, header_h });
    scroll_nested_frame(ctx, &(NestedFrame) { 1000.0f, 1000.0f, 0.0f, header_h });
}

static void scroll_nested_reset_input(FlUiCtx* ctx) {
    ctx->input_state.mouse.wheel_x_cached = 0.0f;
    ctx->input_state.mouse.wheel_y_cached = 0.0f;
    ctx->input_state.mouse.x = 0.0f;
    ctx->input_state.mouse.y = 0.0f;
}

UTEST(render, scroll_wheel_nested) {
    FlUiCtx* ctx = render_fixture_get();
    ASSERT_TRUE_MSG(ctx != nullptr, "render fixture creation failed");

    const u32 outer_id = ui_layout_id_to_clay_id(FL_ID("nest_outer"));
    const u32 inner_id = ui_layout_id_to_clay_id(FL_ID("nest_inner"));

    // The inner area is at y 10..70, fully inside the outer viewport (0..80).
    scroll_nested_setup(ctx, 10.0f);

    ScrollAreaState* outer = hashmap_get(&ctx->shared->scroll_states, outer_id);
    ScrollAreaState* inner = hashmap_get(&ctx->shared->scroll_states, inner_id);
    ASSERT_TRUE_MSG(outer != nullptr && inner != nullptr, "both scroll areas must have persistent state");
    ASSERT_NEAR_MSG(0.0, (double)outer->scroll_offset.y, 0.001, "outer starts unscrolled");
    ASSERT_NEAR_MSG(0.0, (double)inner->scroll_offset.y, 0.001, "inner starts unscrolled");

    // Over the inner area: only the inner scrolls.
    scroll_nested_frame(ctx, &(NestedFrame) { 50.0f, 40.0f, -2.0f, 10.0f });
    outer = hashmap_get(&ctx->shared->scroll_states, outer_id);
    inner = hashmap_get(&ctx->shared->scroll_states, inner_id);
    ASSERT_TRUE_MSG(inner->scroll_offset.y > 0.5f, "a wheel tick over the inner area scrolls the inner area");
    ASSERT_NEAR_MSG(0.0, (double)outer->scroll_offset.y, 0.001, "a wheel tick over the inner area leaves the outer");

    // Over the outer area but outside the inner one (the header strip), only the outer scrolls.
    f32 inner_before = inner->scroll_offset.y;
    scroll_nested_frame(ctx, &(NestedFrame) { 50.0f, 5.0f, -2.0f, 10.0f });
    outer = hashmap_get(&ctx->shared->scroll_states, outer_id);
    inner = hashmap_get(&ctx->shared->scroll_states, inner_id);
    ASSERT_TRUE_MSG(outer->scroll_offset.y > 0.5f, "a wheel tick over the outer-only region scrolls the outer");
    ASSERT_NEAR_MSG((double)inner_before, (double)inner->scroll_offset.y, 0.001,
                    "a wheel tick over the outer-only region leaves the inner");

    scroll_nested_reset_input(ctx);
}

// The part of a scroll area cut away by an enclosing clip does not take the wheel. The inner area (y 60..120)
// hangs below the outer viewport (0..80), and the cursor at y = 100 is inside the inner's own rect but outside
// every visible region.

UTEST(render, scroll_wheel_clipped_away) {
    FlUiCtx* ctx = render_fixture_get();
    ASSERT_TRUE_MSG(ctx != nullptr, "render fixture creation failed");

    const u32 outer_id = ui_layout_id_to_clay_id(FL_ID("nest_outer"));
    const u32 inner_id = ui_layout_id_to_clay_id(FL_ID("nest_inner"));

    scroll_nested_setup(ctx, 60.0f);
    ScrollAreaState* outer = hashmap_get(&ctx->shared->scroll_states, outer_id);
    ScrollAreaState* inner = hashmap_get(&ctx->shared->scroll_states, inner_id);
    ASSERT_TRUE_MSG(outer != nullptr && inner != nullptr, "both scroll areas must have persistent state");

    scroll_nested_frame(ctx, &(NestedFrame) { 50.0f, 100.0f, -2.0f, 60.0f });
    outer = hashmap_get(&ctx->shared->scroll_states, outer_id);
    inner = hashmap_get(&ctx->shared->scroll_states, inner_id);
    ASSERT_NEAR_MSG(0.0, (double)inner->scroll_offset.y, 0.001, "the clipped-away part of the inner takes no wheel");
    ASSERT_NEAR_MSG(0.0, (double)outer->scroll_offset.y, 0.001, "the outer takes no wheel outside its own rect");

    // The visible part of the inner (y 60..80) still scrolls it.
    scroll_nested_frame(ctx, &(NestedFrame) { 50.0f, 70.0f, -2.0f, 60.0f });
    inner = hashmap_get(&ctx->shared->scroll_states, inner_id);
    ASSERT_TRUE_MSG(inner->scroll_offset.y > 0.5f, "the visible part of the inner area scrolls it");

    scroll_nested_reset_input(ctx);
}

// When scroll-state allocation fails, fl_scroll_area_begin still pushes a stack entry with a null state, so the
// paired fl_scroll_area_end pops its own entry and not the enclosing scroll area's. The ui_scroll test seam
// forces the failure for the inner area only, and the outer area's entry and depth are unchanged afterwards.

UTEST(render, scroll_state_alloc_failure_stack_balance) {
    FlUiCtx* ctx = render_fixture_get();
    ASSERT_TRUE_MSG(ctx != nullptr, "render fixture creation failed");

    ctx->layout_width = 256.0f;
    ctx->layout_height = 256.0f;
    Clay_SetLayoutDimensions((Clay_Dimensions) { .width = 256.0f, .height = 256.0f });

    const u32 outer_id = ui_layout_id_to_clay_id(FL_ID("balance_outer"));
    const u32 inner_id = ui_layout_id_to_clay_id(FL_ID("balance_inner"));

    ui_update_begin(ctx);

    fl_scroll_area_id(FL_ID("balance_outer"), .sizing = { sizing_fixed(200), sizing_fixed(160) },
                      .direction = FlLayoutDirection_TopToBottom) {
        ASSERT_EQ_MSG(1u, ctx->scroll_area_stack_depth, "outer scroll area must push one stack entry");
        ASSERT_EQ_MSG(outer_id, ctx->scroll_area_stack[0].scroll_area_id, "stack top is the outer area");
        ScrollAreaState* outer_state = ctx->scroll_area_stack[0].state;
        ASSERT_TRUE_MSG(outer_state != nullptr, "outer area has real scroll state");

        ui_scroll_test_force_state_alloc_failure(true);
        fl_scroll_area_id(FL_ID("balance_inner"), .sizing = { sizing_fixed(100), sizing_fixed(80) },
                          .direction = FlLayoutDirection_TopToBottom) {
            ASSERT_EQ_MSG(2u, ctx->scroll_area_stack_depth, "fallback begin must still push a stack entry");
            ASSERT_EQ_MSG(inner_id, ctx->scroll_area_stack[1].scroll_area_id, "fallback entry carries the inner id");
            ASSERT_TRUE_MSG(ctx->scroll_area_stack[1].state == nullptr, "fallback entry has no scroll state");
            // A widget inside the fallback area runs against a stack entry with no scroll state.
            ui_button(FL_S("balance_inner_btn"));
        }
        ui_scroll_test_force_state_alloc_failure(false);

        ASSERT_EQ_MSG(1u, ctx->scroll_area_stack_depth,
                      "inner begin/end pair must leave the enclosing depth untouched");
        ASSERT_EQ_MSG(outer_id, ctx->scroll_area_stack[0].scroll_area_id,
                      "outer stack entry survives the inner fallback scope");
        ASSERT_TRUE_MSG(ctx->scroll_area_stack[0].state == outer_state,
                        "outer stack entry still points at the outer scroll state");
        ui_button(FL_S("balance_outer_btn"));
    }
    ASSERT_EQ_MSG(0u, ctx->scroll_area_stack_depth, "all scroll scopes unwound");

    ui_update_end(ctx, 1.0f / 60.0f);
}

// Scroll areas nested past the stack capacity do not pop an enclosing area's entry when they end.

UTEST(render, scroll_area_overflow_stays_paired) {
    FlUiCtx* ctx = render_fixture_get();
    ASSERT_TRUE_MSG(ctx != nullptr, "render fixture creation failed");

    ctx->layout_width = 256.0f;
    ctx->layout_height = 256.0f;
    Clay_SetLayoutDimensions((Clay_Dimensions) { .width = 256.0f, .height = 256.0f });

    const u32 total = SCROLL_AREA_STACK_MAX_DEPTH + 3;
    char names[SCROLL_AREA_STACK_MAX_DEPTH + 3][16];

    ui_update_begin(ctx);
    for (u32 i = 0; i < total; i++) {
        snprintf(names[i], sizeof(names[i]), "ovf_%u", i);
        fl_scroll_area_begin((FlLayoutId) { .name = string_from_cstr(names[i]) },
                             (FlScrollAreaConfig) { .sizing = { sizing_fixed(200), sizing_fixed(160) } });
    }
    ASSERT_EQ_MSG((u32)SCROLL_AREA_STACK_MAX_DEPTH, ctx->scroll_area_stack_depth, "stack depth is capped");
    ASSERT_EQ_MSG(3u, ctx->scroll_area_overflow, "areas past the cap are counted");

    for (u32 i = 0; i < total; i++) {
        fl_scroll_area_end();
        if (i < 3) {
            ASSERT_EQ_MSG((u32)SCROLL_AREA_STACK_MAX_DEPTH, ctx->scroll_area_stack_depth,
                          "ending an overflowed area must leave the tracked stack untouched");
        }
    }
    ASSERT_EQ_MSG(0u, ctx->scroll_area_stack_depth, "all tracked areas unwound");
    ASSERT_EQ_MSG(0u, ctx->scroll_area_overflow, "all overflowed areas retired");
    ui_update_end(ctx, 1.0f / 60.0f);
}

// A placed child is a layout element positioned at an explicit (x, y) in its parent's content coordinate space.
// It scrolls and clips with the container but does not advance the flex cursor or grow the content extent. The
// scene is a 400x300 manual_scroll clip box at the origin holding flowed siblings D and E and three placed
// children A, B and C. A and B overlap, and C straddles the right clip edge. Frame 1 (scroll 0) checks
// placement, overlap, independence from flow, and clipping. Frame 2 emits again with a non-zero scroll and
// checks that the placed children move by exactly the scroll delta.
UTEST(render, placed_child_scroll_clip) {
    FlUiCtx* ctx = render_fixture_get();
    ASSERT_TRUE_MSG(ctx != nullptr, "render fixture creation failed");
    canvas_fixture_reset(ctx);

    const FlColor clear_col = ui_color(12, 12, 14, 255);   // canvas_fixture_reset clear color (outside the clip box)
    const FlColor box_col = ui_color(50, 50, 60, 255);     // clip-box fill (inside the box, no child over it)
    const FlColor flow_col = ui_color(240, 200, 40, 255);  // D: a flowed sibling, emitted before the placed children
    const FlColor flow2_col = ui_color(200, 80, 220, 255); // E: a flowed sibling, emitted after the placed children
    const FlColor a_col = ui_color(40, 200, 120, 255);     // A: placed at (100, 100)
    const FlColor b_col = ui_color(220, 60, 60, 255);      // B: placed at (120, 110), overlapping A
    const FlColor c_col = ui_color(80, 140, 240, 255);     // C: placed at (380, 100), straddling the right clip edge

    // Frame 1: scroll_pos = (0, 0).
    ui_update_begin(ctx);
    ui_layout_area(.sizing = { .width = sizing_grow(), .height = sizing_grow() },
                   .direction = FlLayoutDirection_TopToBottom) {
        // A 400x300 clip box at the origin that owns its scroll (manual_scroll), the content viewport. With the
        // default LeftToRight the two flowed children D and E lay out as a row, and the three placed children
        // do not take part.
        ui_layout_area_id(
            ID("placed_clip"), .sizing = { sizing_fixed(400), sizing_fixed(300) }, .color = box_col,
            .clip = { .horizontal = true, .vertical = true, .manual_scroll = true, .scroll_pos = { 0.0f, 0.0f } }) {
            // Flowed sibling D: the first child that is not placed, at the flex-cursor origin (0,0).
            ui_layout_area(.sizing = { sizing_fixed(40), sizing_fixed(40) }, .color = flow_col) {}
            ui_layout_area(.sizing = { sizing_fixed(40), sizing_fixed(40) }, .color = a_col,
                           .placed = { .enabled = true, .offset = { 100.0f, 100.0f } }) {}
            ui_layout_area(.sizing = { sizing_fixed(40), sizing_fixed(40) }, .color = b_col,
                           .placed = { .enabled = true, .offset = { 120.0f, 110.0f } }) {}
            ui_layout_area(.sizing = { sizing_fixed(40), sizing_fixed(40) }, .color = c_col,
                           .placed = { .enabled = true, .offset = { 380.0f, 100.0f } }) {}
            // Flowed sibling E, emitted after the placed children. Placed children do not advance the cursor, so
            // E lands right after D at x=40..80. If they advanced it, E would be far to the right.
            ui_layout_area(.sizing = { sizing_fixed(40), sizing_fixed(40) }, .color = flow2_col) {}
        }
    }
    ui_update_end(ctx, 1.0f / 60.0f);

    FlPixelReadback buf;
    ASSERT_TRUE_MSG(render_seam_read_pixels(&ctx->shared->renderer, ctx->surface, &buf), "read_pixels failed");

    // A renders at its explicit offset. (105,105) is inside A (100..140) but left of B (x<120), so only A.
    ASSERT_TRUE_MSG(px_near(&buf, 105, 105, a_col, 2), "placed child A renders at its content-space offset");
    // The clip box shows where no child covers it, so the placed children are its descendants.
    ASSERT_TRUE_MSG(px_near(&buf, 300, 250, box_col, 2), "clip box renders its own area under the placed children");
    // D is at the cursor origin (x=0..40), and E, emitted after the three placed children, is right after D at
    // x=40..80. A cursor advanced by the placed children would put E near x=160.
    ASSERT_TRUE_MSG(px_near(&buf, 20, 20, flow_col, 2), "first flowed sibling D is at the cursor origin");
    ASSERT_TRUE_MSG(px_near(&buf, 60, 20, flow2_col, 2), "flowed sibling after placed children is not displaced");
    ASSERT_FALSE_MSG(px_near(&buf, 160, 20, flow2_col, 2), "placed children did not advance the flex cursor");
    // Overlap: the A-only pixel is A, the B-only pixel is B, and the overlap shows B, the later sibling.
    ASSERT_TRUE_MSG(px_near(&buf, 150, 145, b_col, 2), "placed child B renders where it does not overlap A");
    ASSERT_TRUE_MSG(px_near(&buf, 130, 130, b_col, 2), "overlapping placed children both render (later draws on top)");
    // C straddles the right edge. Its inside half is drawn and its outside half is cut at the clip area.
    ASSERT_TRUE_MSG(px_near(&buf, 390, 120, c_col, 2), "placed child C renders inside the clip area");
    ASSERT_FALSE_MSG(px_near(&buf, 410, 120, c_col, 2), "placed child is clipped to the container's active area");
    ASSERT_TRUE_MSG(px_near(&buf, 410, 120, clear_col, 2),
                    "outside the clip box is the clear color, not leaked content");

    // Frame 2: scroll_pos = (-40, -30), so the content scrolls up and left.
    ui_update_begin(ctx);
    ui_layout_area(.sizing = { .width = sizing_grow(), .height = sizing_grow() },
                   .direction = FlLayoutDirection_TopToBottom) {
        ui_layout_area_id(
            ID("placed_clip"), .sizing = { sizing_fixed(400), sizing_fixed(300) }, .color = box_col,
            .clip = { .horizontal = true, .vertical = true, .manual_scroll = true, .scroll_pos = { -40.0f, -30.0f } }) {
            ui_layout_area(.sizing = { sizing_fixed(40), sizing_fixed(40) }, .color = flow_col) {}
            ui_layout_area(.sizing = { sizing_fixed(40), sizing_fixed(40) }, .color = a_col,
                           .placed = { .enabled = true, .offset = { 100.0f, 100.0f } }) {}
            ui_layout_area(.sizing = { sizing_fixed(40), sizing_fixed(40) }, .color = b_col,
                           .placed = { .enabled = true, .offset = { 120.0f, 110.0f } }) {}
            ui_layout_area(.sizing = { sizing_fixed(40), sizing_fixed(40) }, .color = c_col,
                           .placed = { .enabled = true, .offset = { 380.0f, 100.0f } }) {}
            ui_layout_area(.sizing = { sizing_fixed(40), sizing_fixed(40) }, .color = flow2_col) {}
        }
    }
    ui_update_end(ctx, 1.0f / 60.0f);

    FlPixelReadback buf2;
    ASSERT_TRUE_MSG(render_seam_read_pixels(&ctx->shared->renderer, ctx->surface, &buf2), "read_pixels failed");

    // The placed child scrolls with the container: A's A-only pixel moved by exactly the scroll delta (-40,-30),
    // from (105,105) to (65,75), and is gone from its old position.
    ASSERT_TRUE_MSG(px_near(&buf2, 65, 75, a_col, 2), "placed child scrolls with the container by the scroll delta");
    ASSERT_FALSE_MSG(px_near(&buf2, 105, 105, a_col, 2), "placed child no longer sits at its un-scrolled position");

    // The clip container's content size counts only the flowed children (D and E, 40px wide each, in a row, so
    // 80px) and never the placed children. It is queried after the second frame, because Clay fills contentSize
    // once the scroll container exists and it is still zero on the first frame.
    Clay_ScrollContainerData scd
        = Clay_GetScrollContainerData((Clay_ElementId) { .id = ui_layout_id_to_clay_id(ID("placed_clip")) });
    ASSERT_TRUE_MSG(scd.found, "clip container scroll data is queryable");
    ASSERT_TRUE_MSG(scd.contentDimensions.width <= 80.5f,
                    "placed children do not grow the container's content extent (flowed D+E only)");
}

// Two ui_scrollbar widgets in one frame without an id_override do not collide. The automatic id is seeded from the
// bound value pointer, which is stable per instance, so each scrollbar gets its own element id. The case has two
// vertical scrollbars side by side, bound to different float*. One is hovered and tapped and the other is
// checked to be untouched.

typedef struct TwoScrollbars {
    FlSignal a, b;
} TwoScrollbars;

// One frame: scrollbar A (bound to va) in the left box and scrollbar B (bound to vb) in the right box, with the
// cursor at (mx, my) and an optional press and release in the same frame. Neither passes id_override, so both
// get automatic ids.
typedef struct ScrollbarsFrame {
    float* va;
    float* vb;
    f32 mx;
    f32 my;
    bool click;
} ScrollbarsFrame;

static TwoScrollbars two_scrollbars_frame(FlUiCtx* ctx, const ScrollbarsFrame* in) {
    float* va = in->va;
    float* vb = in->vb;
    ctx->input_state.mouse.x = in->mx;
    ctx->input_state.mouse.y = in->my;
    ctx->mouse_pressed_this_frame = in->click;
    ctx->mouse_released_this_frame = in->click;

    TwoScrollbars r = { 0 };
    ui_update_begin(ctx);
    ui_layout_area(.sizing = { .width = sizing_grow(), .height = sizing_grow() }) {
        // The left box [0..40]x[0..300] holds scrollbar A. A 160px spacer separates it from the right box, so
        // hovering A never touches B.
        ui_layout_area_id(ID("sb_box_a"), .sizing = { sizing_fixed(40), sizing_fixed(300) }) {
            r.a = ui_scrollbar(va, .min = 0.0f, .max = 100.0f, .width = 40.0f);
        }
        ui_layout_area(.sizing = { sizing_fixed(160), sizing_fixed(300) }) {}
        ui_layout_area_id(ID("sb_box_b"), .sizing = { sizing_fixed(40), sizing_fixed(300) }) {
            r.b = ui_scrollbar(vb, .min = 0.0f, .max = 100.0f, .width = 40.0f);
        }
    }
    ui_update_end(ctx, 1.0f / 60.0f);
    return r;
}

UTEST(render, scrollbar_auto_id_no_collision) {
    FlUiCtx* ctx = render_fixture_get();
    ASSERT_TRUE_MSG(ctx != nullptr, "render fixture creation failed");
    canvas_fixture_reset(ctx);

    float va = 0.0f;
    float vb = 25.0f;

    // Hover over scrollbar A's track for a few frames so A's hot state propagates before the tap. x=20 is inside
    // the scrollbar in the left box, [0..40].
    TwoScrollbars r = { 0 };
    for (int f = 0; f < 5; f++) {
        r = two_scrollbars_frame(ctx, &(ScrollbarsFrame) { &va, &vb, 20.0f, 150.0f, false });
    }
    ASSERT_TRUE_MSG(r.a.hovered, "scrollbar A reports hovered while the cursor is over its track");
    ASSERT_FALSE_MSG(r.b.hovered, "scrollbar B (distinct id) does not report hovered — no shared hot state");

    // Tap the middle of A's track. A's value jumps toward mid-range, and B's value is untouched, since B has its
    // own id and no drag state is shared.
    r = two_scrollbars_frame(ctx, &(ScrollbarsFrame) { &va, &vb, 20.0f, 150.0f, true });
    ASSERT_TRUE_MSG(va > 1.0f, "tapping scrollbar A moves its bound value");
    ASSERT_EQ_MSG(vb, 25.0f, "scrollbar B's value is unchanged — the two scrollbars do not share drag state");
}

// With viewport_ratio 1.0 the thumb fills the track, so the drag path's usable_track is exactly 0. Dividing by it
// gives 0/0, a NaN, and both of clamp's comparisons fail on NaN, so a NaN would pass straight into the bound
// value.
UTEST(render, scrollbar_full_viewport_ratio_no_nan) {
    FlUiCtx* ctx = render_fixture_get();
    ASSERT_TRUE_MSG(ctx != nullptr, "render fixture creation failed");
    canvas_fixture_reset(ctx);

    float value = 25.0f;

    for (int f = 0; f < 3; f++) {
        ctx->input_state.mouse.x = 20.0f;
        ctx->input_state.mouse.y = 150.0f;
        ctx->mouse_pressed_this_frame = (f == 2);
        ctx->mouse_released_this_frame = (f == 2);

        ui_update_begin(ctx);
        ui_layout_area(.sizing = { .width = sizing_grow(), .height = sizing_grow() }) {
            ui_layout_area_id(ID("sb_full_box"), .sizing = { sizing_fixed(40), sizing_fixed(300) }) {
                ui_scrollbar(&value, .min = 0.0f, .max = 100.0f, .width = 40.0f, .viewport_ratio = 1.0f,
                             .widget.id_override = FL_S("sb_full"));
            }
        }
        ui_update_end(ctx, 1.0f / 60.0f);
    }

    ASSERT_TRUE_MSG(value == value, "tapping a full-viewport scrollbar must not write NaN into the bound value");
    ASSERT_TRUE_MSG(value >= 0.0f && value <= 100.0f, "the bound value must stay inside [min, max]");
}

// A painter 1px line inside an element whose origin has a fractional offset renders crisp through the software
// backend. A floating element's offset is scaled but not snapped (layout.c), and ui_scroll applies a scroll
// offset as an unsnapped element translation in the same way, so at scale 1.0 the floating offset stands in for
// a fractional scroll. The splice snaps the absolute device position, which puts the line on a whole row.
UTEST(render, snapped_line_crisp_at_fractional_scroll) {
    FlUiCtx* ctx = render_fixture_get();
    ASSERT_TRUE_MSG(ctx != nullptr, "render fixture creation failed");
    canvas_fixture_reset(ctx); // scale 1.0, so the fractional origin is the only fraction involved

    const FlColor line_col = ui_color(90, 200, 230, 255);

    ui_update_begin(ctx);
    ui_layout_area(.sizing = { .width = sizing_grow(), .height = sizing_grow() },
                   .direction = FlLayoutDirection_TopToBottom) {
        // A floating canvas at the root with a fractional y offset (10.4), the unsnapped element origin a
        // fractional scroll produces. The hairline at local y=0 is at device y=10.4, which snaps to row 10. Local
        // x 0..100 with the x offset of 200 covers device x 200..300, so x=250 is in the middle of the line.
        ui_floating_area_id(ID("scrolled_canvas"), .attach_to = FlFloatingAttachTo_Root, .offset = { 200.0f, 10.4f },
                            .sizing = { sizing_fixed(200), sizing_fixed(200) }) {
            painter_hline(g_ui_ctx->painter, 0.0f, 0.0f, 100.0f, line_col);
        }
    }
    ui_update_end(ctx, 1.0f / 60.0f);

    FlPixelReadback buf;
    ASSERT_TRUE_MSG(render_seam_read_pixels(&ctx->shared->renderer, ctx->surface, &buf), "read_pixels failed");
    ASSERT_TRUE_MSG(px_near(&buf, 250, 10, line_col, 2), "the snapped line row (10) is solid — no blur");
    ASSERT_FALSE_MSG(px_near(&buf, 250, 9, line_col, 2), "the row above the line (9) is pure background");
    ASSERT_FALSE_MSG(px_near(&buf, 250, 11, line_col, 2), "the row below the line (11) is pure background");

    canvas_fixture_reset(ctx);
}

// The wheel end to end. It is injected with fl_app_inject_wheel over a full-window Scroll Target, the scoped delta
// accumulates into an app-owned offset, and a column of bars is painted shifted by it. The frame before the
// wheel (offset 0) and the frame after differ.

typedef struct WheelScrollState {
    FlUiCtx* ctx;
    f32 offset_y; // cumulative scroll offset owned by the app. The framework holds no absolute wheel value
} WheelScrollState;

#define WHEEL_SCROLL_W 200

#define WHEEL_SCROLL_H 160

#define WHEEL_SCROLL_BARS 12

#define WHEEL_SCROLL_PITCH 28.0f

#define WHEEL_SCROLL_BAR_H 20.0f

// The content is taller than the viewport (12 * 28 = 336 > 160), so there is range to scroll.
#define WHEEL_SCROLL_MAX_OFFSET ((float)(WHEEL_SCROLL_BARS) * WHEEL_SCROLL_PITCH - (float)(WHEEL_SCROLL_H))

static const FlLayoutId k_wheel_scroll_id
    = { .name = { .data = "wheel_scroll", .length = 12, .is_static = 1 }, .id = 0 };

// The wheel over the target accumulates into offset_y, clamped to the content range. The frame holds only solid
// painter rects and no text, so its bytes are deterministic on the software renderer.
static void wheel_scroll_frame(void* user_data) {
    WheelScrollState* st = (WheelScrollState*)user_data;
    st->ctx = g_ui_ctx;

    ui_layout_area_id(k_wheel_scroll_id, .sizing = { .width = sizing_grow(), .height = sizing_grow() }) {
        ui_scroll_target(k_wheel_scroll_id);
        FlVec2 wheel = ui_mouse_wheel_delta(k_wheel_scroll_id);
        st->offset_y -= wheel.y; // positive dy scrolls the content up, so the offset grows
        if (st->offset_y < 0.0f) {
            st->offset_y = 0.0f;
        }
        if (st->offset_y > WHEEL_SCROLL_MAX_OFFSET) {
            st->offset_y = WHEEL_SCROLL_MAX_OFFSET;
        }

        Painter* p = st->ctx->painter;
        painter_rect(p, (FlRect) { .x = 0.0f, .y = 0.0f, .w = (float)WHEEL_SCROLL_W, .h = (float)WHEEL_SCROLL_H },
                     ui_color(18, 20, 26, 255));
        for (int i = 0; i < WHEEL_SCROLL_BARS; i++) {
            float y = (float)i * WHEEL_SCROLL_PITCH - st->offset_y;
            FlColor color = ui_color((u8)(30 + i * 18), (u8)(210 - i * 14), (u8)(120 + i * 8), 255);
            painter_rect(p, (FlRect) { .x = 0.0f, .y = y, .w = (float)WHEEL_SCROLL_W, .h = WHEEL_SCROLL_BAR_H }, color);
        }
    }
}

UTEST(render, wheel_scroll) {
    ASSERT_TRUE_MSG(render_fixture_get() != nullptr, "render fixture creation failed");

    FlAppSettings settings
        = { .window_title = FL_S("wheel_scroll"), .width = WHEEL_SCROLL_W, .height = WHEEL_SCROLL_H, .headless = true };
    FlApp* app = fl_app_create(&settings);
    ASSERT_TRUE_MSG(app != nullptr, "fl_app_create(headless) failed");

    WheelScrollState st = { 0 };

    // Let the pointer settle over the Scroll Target so it becomes hot and receives the wheel.
    fl_app_inject_mouse_move(app, WHEEL_SCROLL_W / 2, WHEEL_SCROLL_H / 2);
    for (int i = 0; i < 4; i++) {
        fl_app_tick(app, &st, wheel_scroll_frame);
    }
    ASSERT_TRUE_MSG(st.ctx != nullptr, "frame did not run / no UI context");
    ASSERT_EQ_MSG(0.0, (double)st.offset_y, "no wheel injected yet: offset is at the top");

    FlPixelReadback before;
    ASSERT_TRUE_MSG(st.ctx->shared->renderer.read_pixels != nullptr, "backend has no pixel-readback capability");
    ASSERT_TRUE_MSG(render_seam_read_pixels(&st.ctx->shared->renderer, st.ctx->surface, &before), "read_pixels failed");
    ASSERT_TRUE_MSG(before.width == WHEEL_SCROLL_W && before.height == WHEEL_SCROLL_H, "unexpected before-frame size");
    uint64_t before_hash = fnv1a_64(before.pixels, (size_t)before.width * (size_t)before.height * 3u);
    dump_frame("wheel_before", &before);

    // The cached wheel_y is unscaled, since input caches the accumulated delta as it is, so one inject of
    // dy = -WHEEL_SCROLL_MAX_OFFSET moves the offset exactly to the clamped bottom.
    fl_app_inject_wheel(app, 0.0f, -WHEEL_SCROLL_MAX_OFFSET);
    fl_app_tick(app, &st, wheel_scroll_frame);
    ASSERT_NEAR_MSG((double)WHEEL_SCROLL_MAX_OFFSET, (double)st.offset_y, 0.001,
                    "wheel over the hot Scroll Target routed the scoped delta into the app offset");

    FlPixelReadback after;
    ASSERT_TRUE_MSG(render_seam_read_pixels(&st.ctx->shared->renderer, st.ctx->surface, &after), "read_pixels failed");
    uint64_t after_hash = fnv1a_64(after.pixels, (size_t)after.width * (size_t)after.height * 3u);
    dump_frame("wheel_after", &after);

    ASSERT_NE_MSG((long long)before_hash, (long long)after_hash, "wheel scroll must change the rendered frame");

    fl_app_destroy(app);
}

static void reset_scroll_state(FlUiCtx* ctx, FlLayoutId id) {
    ScrollAreaState* area = hashmap_get(&ctx->shared->scroll_states, ui_layout_id_to_clay_id(id));
    if (area != nullptr) {
        area->scroll_offset = (FlVec2) { 0 };
        area->scroll_target = (FlVec2) { 0 };
    }
}

static void scroll_nav_frame(FlUiCtx* ctx, const char* const* names, u32 count, bool nav_down, bool nav_up) {
    ctx->delta_time = 1.0f / 60.0f;
    ui_update_begin(ctx);
    ctx->nav_frame.nav_down = nav_down;
    ctx->nav_frame.nav_up = nav_up;
    ui_layout_area(.sizing = { sizing_grow(), sizing_grow() }, .direction = FlLayoutDirection_TopToBottom,
                   .child_gap = 8, .padding = { 16, 16, 16, 16 }) {
        fl_scroll_area_id(FL_ID("snav_area"), .sizing = { sizing_grow(), sizing_grow() },
                          .direction = FlLayoutDirection_TopToBottom, .child_gap = 10) {
            fl_spacer(48.0f);
            for_count(i, count) {
                if (i == 6) {
                    fl_spacer(90.0f);
                }
                ui_button(string_from_cstr(names[i]));
            }
            fl_spacer(40.0f);
        }
        ui_button(FL_S("snav_footer"));
    }
    ui_update_end(ctx, 1.0f / 60.0f);
    ctx->nav_frame.nav_down = false;
    ctx->nav_frame.nav_up = false;
}

static void scroll_nav_idle(FlUiCtx* ctx, const char* const* names, u32 count, u32 frames) {
    for_count(i, frames) {
        (void)i;
        scroll_nav_frame(ctx, names, count, false, false);
    }
}

UTEST(render, scroll_nav_crosses_culled_items_and_footer) {
    FlUiCtx* ctx = render_fixture_get();
    ASSERT_TRUE_MSG(ctx != nullptr, "render fixture creation failed");
    render_set_layout(ctx, 400.0f, 360.0f);
    render_use_default_font(ctx, 2);

    static const char* const k_names[16] = {
        "snav_00", "snav_01", "snav_02", "snav_03", "snav_04", "snav_05", "snav_06", "snav_07",
        "snav_08", "snav_09", "snav_10", "snav_11", "snav_12", "snav_13", "snav_14", "snav_15",
    };
    u32 ids[16];
    for_count(i, 16) {
        ids[i] = ui_layout_id_to_clay_id((FlLayoutId) { .name = string_from_cstr(k_names[i]) });
    }
    reset_scroll_state(ctx, FL_ID("snav_area"));
    ctx->focused_id = ids[0];
    ctx->last_focused_id = ids[0];
    scroll_nav_idle(ctx, k_names, 16, 2);

    for_count(i, 15) {
        scroll_nav_frame(ctx, k_names, 16, true, false);
        scroll_nav_idle(ctx, k_names, 16, 2);
        ASSERT_EQ_MSG(ids[i + 1], fl_focused_id(), "repeated nav_down advances one row per step");
    }
    scroll_nav_frame(ctx, k_names, 16, true, false);
    ASSERT_EQ_MSG(ui_layout_id_to_clay_id(FL_ID("snav_footer")), fl_focused_id(), "nav_down past last row hits footer");
    scroll_nav_idle(ctx, k_names, 16, 40);

    scroll_nav_frame(ctx, k_names, 16, false, true);
    ASSERT_EQ_MSG(ids[15], fl_focused_id(), "nav_up from footer lands on bottom visible row");
    for (u32 step = 15; step > 0; step--) {
        scroll_nav_frame(ctx, k_names, 16, false, true);
        scroll_nav_idle(ctx, k_names, 16, 2);
        ASSERT_EQ_MSG(ids[step - 1], fl_focused_id(), "repeated nav_up retreats one row per step");
    }
    scroll_nav_idle(ctx, k_names, 16, 60);
    ScrollAreaState* area = hashmap_get(&ctx->shared->scroll_states, ui_layout_id_to_clay_id(FL_ID("snav_area")));
    ASSERT_TRUE_MSG(area != nullptr && area->scroll_offset.y < 0.5f, "returning to row 0 reveals leading header");

    ctx->focused_id = 0;
    ctx->last_focused_id = 0;
}

UTEST(render, scroll_to_culled_widget_at_scale) {
    FlUiCtx* ctx = render_fixture_get();
    ASSERT_TRUE_MSG(ctx != nullptr, "render fixture creation failed");
    render_set_layout(ctx, 400.0f, 160.0f);
    ui_set_scale(2.0f, 2.0f);
    reset_scroll_state(ctx, FL_ID("scroll_vis_area"));

    scroll_vis_frame(ctx);
    scroll_vis_frame(ctx);
    ASSERT_FALSE_MSG(ui_is_widget_visible(ID("svb7")), "svb7 starts culled below the scaled viewport");
    ui_scroll_to_widget_ex(ID("svb7"), (FlScrollToOptions) { .immediate = true });
    scroll_vis_frame(ctx);
    ASSERT_TRUE_MSG(ui_is_widget_visible(ID("svb7")), "scroll_to_widget brings culled child into view");
    ui_set_scale(1.0f, 1.0f);
}

static void scroll_rail_frame(FlUiCtx* ctx, const char* const* rows, u32 row_count, bool nav_left, bool nav_right) {
    ctx->delta_time = 1.0f / 60.0f;
    ui_update_begin(ctx);
    ctx->nav_frame.nav_left = nav_left;
    ctx->nav_frame.nav_right = nav_right;
    ui_layout_area(.sizing = { sizing_grow(), sizing_grow() }, .direction = FlLayoutDirection_LeftToRight,
                   .child_gap = 16, .padding = { 16, 16, 16, 16 }) {
        ui_layout_area(.sizing = { sizing_fixed(120), sizing_grow() }, .direction = FlLayoutDirection_TopToBottom,
                       .child_gap = 8) {
            ui_button(FL_S("srail_0"));
            ui_button(FL_S("srail_1"));
            ui_button(FL_S("srail_2"));
        }
        fl_scroll_area_id(FL_ID("srail_area"), .sizing = { sizing_grow(), sizing_grow() },
                          .direction = FlLayoutDirection_TopToBottom, .child_gap = 8) {
            for_count(i, row_count) {
                ui_button(string_from_cstr(rows[i]));
            }
        }
    }
    ui_update_end(ctx, 1.0f / 60.0f);
    ctx->nav_frame.nav_left = false;
    ctx->nav_frame.nav_right = false;
}

UTEST(render, scroll_nav_rail_exit_and_visible_reentry) {
    FlUiCtx* ctx = render_fixture_get();
    ASSERT_TRUE_MSG(ctx != nullptr, "render fixture creation failed");
    render_set_layout(ctx, 500.0f, 240.0f);
    render_use_default_font(ctx, 2);

    static const char* const k_rows[10] = {
        "r0", "row_wide_01", "r2", "row_wide_03", "r4", "row_wide_05", "r6", "row_wide_07", "r8", "row_wide_09",
    };
    const u32 rail0_id = ui_layout_id_to_clay_id(FL_ID("srail_0"));
    const u32 row9_id = ui_layout_id_to_clay_id(FL_ID("row_wide_09"));

    reset_scroll_state(ctx, FL_ID("srail_area"));
    scroll_rail_frame(ctx, k_rows, 10, false, false);
    scroll_rail_frame(ctx, k_rows, 10, false, false);

    ui_scroll_to_widget_ex(ID("row_wide_09"), (FlScrollToOptions) { .immediate = true });
    ctx->focused_id = row9_id;
    ctx->last_focused_id = row9_id;
    scroll_rail_frame(ctx, k_rows, 10, false, false);
    ASSERT_FALSE_MSG(ui_is_widget_visible(ID("r0")), "r0 is scrolled off-screen");

    scroll_rail_frame(ctx, k_rows, 10, true, false);
    ASSERT_EQ_MSG(ui_layout_id_to_clay_id(FL_ID("srail_2")), fl_focused_id(), "nav_left exits onto aligned rail item");

    ctx->focused_id = rail0_id;
    ctx->last_focused_id = rail0_id;
    scroll_rail_frame(ctx, k_rows, 10, false, false);
    scroll_rail_frame(ctx, k_rows, 10, false, true);
    ASSERT_NE_MSG(ui_layout_id_to_clay_id(FL_ID("r0")), fl_focused_id(), "nav_right skips scrolled-off row");
    ASSERT_TRUE_MSG(ui_get_element_state_by_id(fl_focused_id()).visible, "nav_right lands on visible row");

    ctx->focused_id = 0;
    ctx->last_focused_id = 0;
}

typedef struct FloatFrameInput {
    f32 mx;
    f32 my;
    bool pressed;
    bool released;
    f32 wheel_y;
    FlFloatingPointerCapture capture;
    FlFloatingClipTo clip_to;
} FloatFrameInput;

static void apply_float_frame_input(FlUiCtx* ctx, FloatFrameInput in) {
    ctx->delta_time = 1.0f / 60.0f;
    ctx->input_state.mouse.x = in.mx;
    ctx->input_state.mouse.y = in.my;
    ctx->input_state.mouse.wheel_x_cached = 0.0f;
    ctx->input_state.mouse.wheel_y_cached = in.wheel_y;
    ctx->mouse_pressed_this_frame = in.pressed;
    ctx->mouse_released_this_frame = in.released;
    ctx->mouse_buttons_pressed_this_frame[FlMouseButton_Left] = in.pressed;
    ctx->mouse_buttons_released_this_frame[FlMouseButton_Left] = in.released;
    ctx->input_state.mouse.buttons[FlMouseButton_Left] = in.pressed;
}

static void clear_float_frame_input(FlUiCtx* ctx) {
    ctx->hot_id = 0;
    ctx->active_id = 0;
    ctx->input_state.mouse.wheel_y_cached = 0.0f;
    ctx->mouse_pressed_this_frame = false;
    ctx->mouse_released_this_frame = false;
    ctx->mouse_buttons_pressed_this_frame[FlMouseButton_Left] = false;
    ctx->mouse_buttons_released_this_frame[FlMouseButton_Left] = false;
    ctx->input_state.mouse.buttons[FlMouseButton_Left] = false;
}

typedef struct OcclusionFrameResult {
    bool bg_clicked;
    bool drawer_clicked;
} OcclusionFrameResult;

static OcclusionFrameResult run_float_occlusion_frame(FlUiCtx* ctx, FloatFrameInput in) {
    OcclusionFrameResult res = { 0 };
    apply_float_frame_input(ctx, in);

    ui_update_begin(ctx);
    ui_layout_area(.sizing = { sizing_fixed(320), sizing_fixed(240) }) {
        fl_scroll_area_id(FL_ID("occ_bg_scroll"), .sizing = { sizing_fixed(320), sizing_fixed(240) },
                          .direction = FlLayoutDirection_TopToBottom) {
            res.bg_clicked = ui_button(FL_S("occ_bg_btn")).clicked;
            ui_layout_area(.sizing = { sizing_fixed(200), sizing_fixed(600) }) {}
        }
        fl_floating_area_id(FL_ID("occ_drawer"), .attach_to = FlFloatingAttachTo_Parent,
                            .parent_attach = FlFloatingAttachPoint_RightTop,
                            .element_attach = FlFloatingAttachPoint_RightTop, .pointer_capture = in.capture,
                            .z_index = 500, .sizing = { sizing_fixed(180), sizing_fixed(240) }) {
            ui_layout_area(.sizing = { sizing_grow(), sizing_grow() }, .direction = FlLayoutDirection_TopToBottom,
                           .padding = padding_all(12), .color = ui_color(30, 35, 45, 255)) {
                ui_layout_area(.sizing = { sizing_grow(), sizing_fixed(60) }) {}
                res.drawer_clicked = ui_button(FL_S("occ_drawer_btn")).clicked;
                fl_scroll_area_id(FL_ID("occ_drawer_scroll"), .sizing = { sizing_grow(), sizing_fixed(100) },
                                  .direction = FlLayoutDirection_TopToBottom) {
                    ui_layout_area(.sizing = { sizing_fixed(120), sizing_fixed(400) }) {}
                }
            }
        }
    }
    ui_update_end(ctx, 1.0f / 60.0f);
    return res;
}

static f32 scroll_offset_of(FlUiCtx* ctx, FlLayoutId id) {
    ScrollAreaState* area = hashmap_get(&ctx->shared->scroll_states, ui_layout_id_to_clay_id(id));
    return area != nullptr ? area->scroll_offset.y : 0.0f;
}

UTEST(render, capturing_float_occludes_clicks_and_wheel) {
    FlUiCtx* ctx = render_fixture_get();
    ASSERT_TRUE_MSG(ctx != nullptr, "render fixture creation failed");
    render_set_layout(ctx, 320.0f, 240.0f);
    render_use_default_font(ctx, 1);

    reset_scroll_state(ctx, FL_ID("occ_bg_scroll"));
    reset_scroll_state(ctx, FL_ID("occ_drawer_scroll"));
    clear_float_frame_input(ctx);

    const FlFloatingPointerCapture cap = FlFloatingPointerCapture_Capture;
    const FlFloatingPointerCapture pass = FlFloatingPointerCapture_Passthrough;
    run_float_occlusion_frame(ctx, (FloatFrameInput) { .capture = cap });
    run_float_occlusion_frame(ctx, (FloatFrameInput) { .capture = cap });

    run_float_occlusion_frame(ctx, (FloatFrameInput) { .mx = 160.0f, .my = 20.0f, .capture = cap });
    run_float_occlusion_frame(ctx, (FloatFrameInput) { .mx = 160.0f, .my = 20.0f, .pressed = true, .capture = cap });
    OcclusionFrameResult click_pad = run_float_occlusion_frame(
        ctx, (FloatFrameInput) { .mx = 160.0f, .my = 20.0f, .released = true, .wheel_y = -2.0f, .capture = cap });
    ASSERT_FALSE_MSG(click_pad.bg_clicked, "blank drawer padding must occlude background button clicks");
    ASSERT_LT_MSG(scroll_offset_of(ctx, FL_ID("occ_bg_scroll")), 0.5f,
                  "blank drawer padding must occlude background scroll wheel");
    ASSERT_LT_MSG(scroll_offset_of(ctx, FL_ID("occ_drawer_scroll")), 0.5f,
                  "drawer padding outside drawer scroll area must not scroll it");

    run_float_occlusion_frame(ctx, (FloatFrameInput) { .mx = 220.0f, .my = 160.0f, .wheel_y = -2.0f, .capture = cap });
    ASSERT_GT_MSG(scroll_offset_of(ctx, FL_ID("occ_drawer_scroll")), 0.0f,
                  "scroll area inside capturing drawer must receive wheel");
    ASSERT_LT_MSG(scroll_offset_of(ctx, FL_ID("occ_bg_scroll")), 0.5f,
                  "background scroll area under drawer scroll area must stay occluded");

    const f32 drawer_btn_y = ui_get_element_state(ID("occ_drawer_btn")).pos.y + 4.0f;
    run_float_occlusion_frame(ctx, (FloatFrameInput) { .mx = 200.0f, .my = drawer_btn_y, .capture = cap });
    run_float_occlusion_frame(ctx,
                              (FloatFrameInput) { .mx = 200.0f, .my = drawer_btn_y, .pressed = true, .capture = cap });
    OcclusionFrameResult click_drawer = run_float_occlusion_frame(
        ctx, (FloatFrameInput) { .mx = 200.0f, .my = drawer_btn_y, .released = true, .capture = cap });
    ASSERT_TRUE_MSG(click_drawer.drawer_clicked, "button inside capturing drawer must receive click");
    ASSERT_FALSE_MSG(click_drawer.bg_clicked, "button under capturing drawer must not receive click");

    run_float_occlusion_frame(ctx, (FloatFrameInput) { .mx = 160.0f, .my = 20.0f, .capture = pass });
    run_float_occlusion_frame(ctx, (FloatFrameInput) { .mx = 160.0f, .my = 20.0f, .wheel_y = -2.0f, .capture = pass });
    ASSERT_GT_MSG(scroll_offset_of(ctx, FL_ID("occ_bg_scroll")), 0.0f,
                  "passthrough float must allow wheel to reach background scroll area");

    clear_float_frame_input(ctx);
}

static void run_nested_float_z_frame(FlUiCtx* ctx, FlTextInputState* ti_state) {
    ctx->delta_time = 0.05f;
    ui_update_begin(ctx);
    ui_layout_area(.sizing = { sizing_fixed(320), sizing_fixed(240) }) {
        fl_floating_area_id(FL_ID("nz_drawer"), .attach_to = FlFloatingAttachTo_Parent,
                            .parent_attach = FlFloatingAttachPoint_RightTop,
                            .element_attach = FlFloatingAttachPoint_RightTop, .z_index = 500,
                            .sizing = { sizing_fixed(220), sizing_fixed(200) }) {
            ui_layout_area_id(FL_ID("nz_drawer_bg"), .sizing = { sizing_grow(), sizing_grow() },
                              .direction = FlLayoutDirection_TopToBottom, .color = ui_color(20, 40, 80, 255)) {
                ui_text_input(FL_S("nz_input"), ti_state, (FlTextInputConfig) { 0 });
                fl_scroll_area_id(FL_ID("nz_scroll"), .sizing = { sizing_fixed(200), sizing_fixed(120) },
                                  .direction = FlLayoutDirection_TopToBottom, .show_scrollbar = true,
                                  .scrollbar_mode = FlScrollbarDisplayMode_Always) {
                    ui_layout_area(.sizing = { sizing_fixed(160), sizing_fixed(400) }) {}
                }
            }
        }
    }
    ui_update_end(ctx, 0.05f);
}

typedef struct NestedFloatCmds {
    i32 bg_idx;
    i32 sb_idx;
    i32 caret_idx;
    i32 bg_z;
    i32 sb_z;
    i32 caret_z;
    UiRenderCommand sb_cmd;
} NestedFloatCmds;

static void record_nested_float_cmd(NestedFloatCmds* found, i32 idx, const UiRenderCommand* cmd, u32 bg_id, u32 sb_id) {
    const bool is_rect = cmd->type == UiRenderCmd_Rectangle;
    if (cmd->id == bg_id && is_rect) {
        found->bg_idx = idx;
        found->bg_z = cmd->z_index;
    } else if (cmd->id == sb_id && found->sb_idx < 0) {
        found->sb_idx = idx;
        found->sb_z = cmd->z_index;
        found->sb_cmd = *cmd;
    } else if ((cmd->id & 0xFFFF0000u) == 0xFFFF0000u && is_rect) {
        found->caret_idx = idx;
        found->caret_z = cmd->z_index;
    }
}

static NestedFloatCmds find_nested_float_cmds(u32 bg_id, u32 sb_id) {
    NestedFloatCmds found = { .bg_idx = -1, .sb_idx = -1, .caret_idx = -1, .bg_z = -1, .sb_z = -1, .caret_z = -1 };
    const i32 count = ui_get_render_command_count();
    for_count(i, count) {
        UiRenderCommand cmd = { 0 };
        if (ui_get_render_command(i, &cmd)) {
            record_nested_float_cmd(&found, i, &cmd, bg_id, sb_id);
        }
    }
    return found;
}

static bool column_differs_from_color(const FlPixelReadback* buf, const UiRenderCommand* cmd, FlColor bg) {
    const int probe_x = (int)(cmd->x + cmd->width * 0.5f);
    const int probe_y0 = (int)cmd->y;
    const int probe_h = (int)cmd->height;
    for_count(y, probe_h) {
        if (!px_near(buf, probe_x, probe_y0 + (int)y, bg, 4)) {
            return true;
        }
    }
    return false;
}

UTEST(render, nested_floats_inherit_parent_z_index) {
    FlUiCtx* ctx = render_fixture_get();
    ASSERT_TRUE_MSG(ctx != nullptr, "render fixture creation failed");
    render_set_layout(ctx, 320.0f, 240.0f);
    render_use_default_font(ctx, 1);

    FlTextInputState* ti_state = ui_text_input_create(64);
    ASSERT_TRUE_MSG(ti_state != nullptr, "text input creation failed");
    ui_text_input_set_text(ti_state, FL_S("abc"));
    const u32 bg_id = ui_layout_id_to_clay_id(FL_ID("nz_drawer_bg"));
    char sb_name_buf[32];
    snprintf(sb_name_buf, sizeof(sb_name_buf), "_sb_%u", ui_layout_id_to_clay_id(FL_ID("nz_scroll")));
    const u32 sb_id = ui_layout_id_to_clay_id((FlLayoutId) { .name = string_from_cstr(sb_name_buf) });

    reset_scroll_state(ctx, FL_ID("nz_scroll"));
    ctx->focused_id = ui_layout_id_to_clay_id(FL_ID("nz_input"));
    run_nested_float_z_frame(ctx, ti_state);
    ti_state->cursor_blink_t = 0.0f;
    run_nested_float_z_frame(ctx, ti_state);

    NestedFloatCmds cmds = find_nested_float_cmds(bg_id, sb_id);
    ASSERT_EQ_MSG(cmds.bg_z, 500, "drawer background renders at z=500");
    ASSERT_TRUE_MSG(cmds.sb_idx > cmds.bg_idx && cmds.sb_z >= 500,
                    "scrollbar overlay must render above drawer background");
    ASSERT_TRUE_MSG(cmds.caret_idx > cmds.bg_idx && cmds.caret_z == 510,
                    "text input caret must inherit parent z (500 + 10 = 510)");

    FlPixelReadback buf;
    ASSERT_TRUE_MSG(render_seam_read_pixels(&ctx->shared->renderer, ctx->surface, &buf), "read_pixels failed");
    ASSERT_TRUE_MSG(column_differs_from_color(&buf, &cmds.sb_cmd, ui_color(20, 40, 80, 255)),
                    "scrollbar thumb must be visible over the drawer background");

    ctx->focused_id = 0;
    ui_text_input_destroy(ti_state);
}

static bool run_clipped_float_frame(FlUiCtx* ctx, FloatFrameInput in) {
    bool left_clicked = false;
    apply_float_frame_input(ctx, in);

    ui_update_begin(ctx);
    ui_layout_area(.sizing = { sizing_fixed(220), sizing_fixed(200) }, .direction = FlLayoutDirection_LeftToRight) {
        fl_scroll_area_id(FL_ID("clip_left_scroll"), .sizing = { sizing_fixed(100), sizing_fixed(200) },
                          .direction = FlLayoutDirection_TopToBottom) {
            left_clicked = ui_button(FL_S("clip_left_btn")).clicked;
            ui_layout_area(.sizing = { sizing_fixed(100), sizing_fixed(400) }, .color = ui_color(20, 180, 40, 255)) {}
        }
        ui_layout_area(.sizing = { sizing_fixed(120), sizing_fixed(200) },
                       .clip = { .horizontal = true, .vertical = true, .manual_scroll = true },
                       .color = ui_color(40, 40, 180, 255)) {
            fl_floating_area_id(FL_ID("clip_drawer"), .attach_to = FlFloatingAttachTo_Parent,
                                .parent_attach = FlFloatingAttachPoint_RightTop,
                                .element_attach = FlFloatingAttachPoint_RightTop,
                                .pointer_capture = FlFloatingPointerCapture_Capture, .z_index = 500,
                                .clip_to = in.clip_to, .sizing = { sizing_fixed(180), sizing_fixed(200) }) {
                ui_layout_area(.sizing = { sizing_grow(), sizing_grow() }, .color = ui_color(200, 30, 30, 255)) {}
            }
        }
    }
    ui_update_end(ctx, 1.0f / 60.0f);
    return left_clicked;
}

UTEST(render, floating_clip_to_attached_parent_clips_paint_and_hit) {
    FlUiCtx* ctx = render_fixture_get();
    ASSERT_TRUE_MSG(ctx != nullptr, "render fixture creation failed");
    render_set_layout(ctx, 220.0f, 200.0f);
    render_use_default_font(ctx, 1);

    const FlColor neighbor_green = ui_color(20, 180, 40, 255);
    const FlColor drawer_red = ui_color(200, 30, 30, 255);
    const FlFloatingClipTo clip = FlFloatingClipTo_AttachedParent;

    reset_scroll_state(ctx, FL_ID("clip_left_scroll"));
    clear_float_frame_input(ctx);

    run_clipped_float_frame(ctx, (FloatFrameInput) { .clip_to = clip });
    run_clipped_float_frame(ctx, (FloatFrameInput) { .clip_to = clip });

    FlPixelReadback buf;
    ASSERT_TRUE_MSG(render_seam_read_pixels(&ctx->shared->renderer, ctx->surface, &buf), "read_pixels failed");
    ASSERT_TRUE_MSG(px_near(&buf, 60, 100, neighbor_green, 2),
                    "clipped drawer overhang must not paint over left neighbor tile");
    ASSERT_TRUE_MSG(px_near(&buf, 160, 100, drawer_red, 2),
                    "drawer must still paint inside its attached parent clip rect");

    const f32 left_btn_y = ui_get_element_state(ID("clip_left_btn")).pos.y + 4.0f;
    run_clipped_float_frame(ctx, (FloatFrameInput) { .mx = 60.0f, .my = left_btn_y, .clip_to = clip });
    run_clipped_float_frame(ctx, (FloatFrameInput) { .mx = 60.0f, .my = left_btn_y, .pressed = true, .clip_to = clip });
    bool left_clicked = run_clipped_float_frame(
        ctx, (FloatFrameInput) { .mx = 60.0f, .my = left_btn_y, .released = true, .clip_to = clip });
    ASSERT_TRUE_MSG(left_clicked, "clipped-away drawer overhang must not block clicks on left neighbor");

    run_clipped_float_frame(ctx, (FloatFrameInput) { .mx = 60.0f, .my = 100.0f, .wheel_y = -2.0f, .clip_to = clip });
    ASSERT_GT_MSG(scroll_offset_of(ctx, FL_ID("clip_left_scroll")), 0.0f,
                  "clipped-away drawer overhang must not occlude wheel on left neighbor");

    clear_float_frame_input(ctx);
}

typedef struct FocusScrollSpec {
    FlLayoutId area_id;
    FlLayoutDirection dir;
    const char* prefix;
    FlLayoutId focus_target;
} FocusScrollSpec;

static void run_programmatic_focus_scroll_frame(FlUiCtx* ctx, const FocusScrollSpec* spec, bool do_focus) {
    ctx->delta_time = 1.0f / 60.0f;
    ui_update_begin(ctx);
    fl_scroll_area_id(spec->area_id, .sizing = { sizing_fixed(200), sizing_fixed(120) }, .direction = spec->dir,
                      .smooth_scroll = true) {
        for_count(i, 8) {
            FlLayoutId item_id = { .name = fl_sprintf_arena(ctx->render_frame_allocator, "%s_%u", spec->prefix, i) };
            ui_layout_area_id(item_id, .sizing = { sizing_fixed(80), sizing_fixed(40) },
                              .color = ui_color(50, 70, 90, 255)) {
                fl_item_behavior(item_id, FlItemFlags_focusable);
            }
        }
        if (do_focus) {
            fl_set_focus(spec->focus_target);
        }
    }
    ui_update_end(ctx, 1.0f / 60.0f);
}

UTEST(render, programmatic_focus_scrolls_vertical_and_horizontal_areas) {
    FlUiCtx* ctx = render_fixture_get();
    ASSERT_TRUE_MSG(ctx != nullptr, "render fixture creation failed");
    render_set_layout(ctx, 320.0f, 240.0f);

    // Vertical scroll area: fl_set_focus during frame must survive until ui_scroll_auto_to_focused runs.
    const FocusScrollSpec v_spec = {
        .area_id = FL_ID("pf_v_area"),
        .dir = FlLayoutDirection_TopToBottom,
        .prefix = "pfv",
        .focus_target = ID("pfv_7"),
    };
    reset_scroll_state(ctx, v_spec.area_id);
    run_programmatic_focus_scroll_frame(ctx, &v_spec, false);
    ASSERT_FALSE_MSG(ui_is_widget_visible(v_spec.focus_target), "last vertical item starts offscreen");

    run_programmatic_focus_scroll_frame(ctx, &v_spec, true);
    ScrollAreaState* v_state = hashmap_get(&ctx->shared->scroll_states, ui_layout_id_to_clay_id(v_spec.area_id));
    ASSERT_TRUE_MSG(v_state != nullptr && v_state->scroll_target.y > 0.0f,
                    "fl_set_focus must set vertical scroll_target");
    for_count(i, 60) {
        run_programmatic_focus_scroll_frame(ctx, &v_spec, false);
    }
    ASSERT_TRUE_MSG(ui_is_widget_visible(v_spec.focus_target),
                    "vertical offscreen target becomes visible after fl_set_focus");

    // Horizontal scroll area: ui_is_widget_visible and scroll_to_widget handle LeftToRight areas.
    const FocusScrollSpec h_spec = {
        .area_id = FL_ID("pf_h_area"),
        .dir = FlLayoutDirection_LeftToRight,
        .prefix = "pfh",
        .focus_target = ID("pfh_7"),
    };
    const FlLayoutId h_first = ID("pfh_0");
    reset_scroll_state(ctx, h_spec.area_id);
    run_programmatic_focus_scroll_frame(ctx, &h_spec, false);
    ASSERT_TRUE_MSG(ui_is_widget_visible(h_first), "first horizontal item starts visible");
    ASSERT_FALSE_MSG(ui_is_widget_visible(h_spec.focus_target), "last horizontal item starts offscreen");

    run_programmatic_focus_scroll_frame(ctx, &h_spec, true);
    ScrollAreaState* h_state = hashmap_get(&ctx->shared->scroll_states, ui_layout_id_to_clay_id(h_spec.area_id));
    ASSERT_TRUE_MSG(h_state != nullptr && h_state->scroll_target.x > 0.0f,
                    "fl_set_focus must set horizontal scroll_target");
    for_count(i, 60) {
        run_programmatic_focus_scroll_frame(ctx, &h_spec, false);
    }
    ASSERT_TRUE_MSG(ui_is_widget_visible(h_spec.focus_target),
                    "horizontal offscreen target becomes visible after fl_set_focus");
    ASSERT_FALSE_MSG(ui_is_widget_visible(h_first), "first horizontal item scrolls offscreen");
}

static void run_slider_in_scroll_area_frame(FlUiCtx* ctx, f32 mx, f32 my, f32 wheel_y, float* value) {
    ui_input_set_mouse_position(ctx, mx, my);
    ui_input_update(ctx, 1.0f / 60.0f);
    ctx->input_state.mouse.wheel_x_cached = 0.0f;
    ctx->input_state.mouse.wheel_y_cached = wheel_y;

    ui_update_begin(ctx);
    fl_scroll_area_id(FL_ID("ws_slider_area"), .sizing = { sizing_fixed(300), sizing_fixed(180) },
                      .direction = FlLayoutDirection_TopToBottom) {
        ui_slider_float(FL_S("ws_inner_slider"), value, 0.0f, 100.0f, .step = 5.0f);
        ui_layout_area(.sizing = { sizing_fixed(260), sizing_fixed(600) }) {}
    }
    ui_update_end(ctx, 1.0f / 60.0f);
}

UTEST(render, wheel_over_scroll_target_inside_scroll_area_does_not_scroll_container) {
    FlUiCtx* ctx = render_fixture_get();
    ASSERT_TRUE_MSG(ctx != nullptr, "render fixture creation failed");
    render_set_layout(ctx, 320.0f, 240.0f);
    render_use_default_font(ctx, 1);

    reset_scroll_state(ctx, FL_ID("ws_slider_area"));
    float value = 50.0f;
    run_slider_in_scroll_area_frame(ctx, -10.0f, -10.0f, 0.0f, &value);
    run_slider_in_scroll_area_frame(ctx, -10.0f, -10.0f, 0.0f, &value);

    const FlElementState slider_state = ui_get_element_state(ID("ws_inner_slider"));
    ASSERT_TRUE_MSG(slider_state.found, "slider inside scroll area was laid out");
    const f32 sx = slider_state.pos.x + slider_state.size.x * 0.5f;
    const f32 sy = slider_state.pos.y + slider_state.size.y * 0.5f;

    run_slider_in_scroll_area_frame(ctx, sx, sy, 0.0f, &value);
    run_slider_in_scroll_area_frame(ctx, sx, sy, 0.0f, &value);
    run_slider_in_scroll_area_frame(ctx, sx, sy, -1.0f, &value);

    ASSERT_NEAR_MSG((double)value, 45.0, 0.01, "wheel over slider adjusts slider value");
    ASSERT_NEAR_MSG((double)scroll_offset_of(ctx, FL_ID("ws_slider_area")), 0.0, 0.01,
                    "enclosing scroll area must not scroll when wheeling over a child scroll_target");
    clear_float_frame_input(ctx);
}

UTEST(render, dynamic_scroll_and_widget_ids_are_pruned_each_epoch) {
    FlUiCtx* ctx = render_fixture_get();
    ASSERT_TRUE_MSG(ctx != nullptr, "render fixture creation failed");
    render_set_layout(ctx, 320.0f, 240.0f);

    for_count(i, 40) {
        ui_update_begin(ctx);
        FlLayoutId sa_id = { .name = fl_sprintf_arena(ctx->render_frame_allocator, "dyn_sa_%u", i) };
        FlLayoutId w_id = { .name = fl_sprintf_arena(ctx->render_frame_allocator, "dyn_w_%u", i) };
        fl_scroll_area_id(sa_id, .sizing = { sizing_fixed(200), sizing_fixed(100) },
                          .direction = FlLayoutDirection_TopToBottom) {
            ui_layout_area_id(w_id, .sizing = { sizing_fixed(100), sizing_fixed(40) },
                              .color = ui_color(40, 80, 120, 255)) {
                fl_item_behavior(w_id, FlItemFlags_clickable);
            }
        }
        ui_update_end(ctx, 1.0f / 60.0f);
    }

    ASSERT_LE_MSG(hashmap_count(&ctx->shared->scroll_states), (u64)2, "stale scroll_states entries are pruned");
    ASSERT_LE_MSG(hashmap_count(&ctx->shared->widget_scroll_map), (u64)2, "stale widget_scroll_map entries are pruned");
    ASSERT_LE_MSG(hashmap_count(&ctx->shared->wheel_scopes), (u64)2, "stale wheel_scopes entries are pruned");
}

static void run_growing_scroll_focus_frame(FlUiCtx* ctx, FlLayoutId area_id, u32 count, FlLayoutId focus_target,
                                           bool do_focus) {
    ctx->delta_time = 1.0f / 60.0f;
    ui_update_begin(ctx);
    fl_scroll_area_id(area_id, .sizing = { sizing_fixed(200), sizing_fixed(120) },
                      .direction = FlLayoutDirection_TopToBottom, .smooth_scroll = true) {
        for_count(i, count) {
            FlLayoutId item_id = { .name = fl_sprintf_arena(ctx->render_frame_allocator, "grow_item_%u", i) };
            ui_layout_area_id(item_id, .sizing = { sizing_fixed(160), sizing_fixed(40) },
                              .color = ui_color(50, 70, 90, 255)) {
                fl_item_behavior(item_id, FlItemFlags_focusable);
            }
        }
        if (do_focus) {
            fl_set_focus(focus_target);
        }
    }
    ui_update_end(ctx, 1.0f / 60.0f);
}

UTEST(render, programmatic_focus_scrolls_to_newly_appended_item_in_same_frame) {
    FlUiCtx* ctx = render_fixture_get();
    ASSERT_TRUE_MSG(ctx != nullptr, "render fixture creation failed");
    render_set_layout(ctx, 320.0f, 240.0f);

    const FlLayoutId area = FL_ID("grow_focus_area");
    const FlLayoutId appended = ID("grow_item_9");
    reset_scroll_state(ctx, area);

    // Frame 1-2: area fits 3 items (120px content in 120px viewport, cached max_scroll == 0).
    run_growing_scroll_focus_frame(ctx, area, 3u, appended, false);
    run_growing_scroll_focus_frame(ctx, area, 3u, appended, false);

    // Frame 3: grow to 10 items (400px content) and focus the new last item on the same frame.
    run_growing_scroll_focus_frame(ctx, area, 10u, appended, true);
    ScrollAreaState* st = hashmap_get(&ctx->shared->scroll_states, ui_layout_id_to_clay_id(area));
    ASSERT_TRUE_MSG(st != nullptr && st->scroll_target.y > 200.0f,
                    "focusing a newly appended item uses the current frame's resolved content extent");

    for_count(i, 60) {
        run_growing_scroll_focus_frame(ctx, area, 10u, appended, false);
    }
    ASSERT_TRUE_MSG(ui_is_widget_visible(appended), "newly appended focused item becomes visible");
}
