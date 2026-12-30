#include "widgets/common.h"

typedef struct AlignState {
    FlTextInputState* left;
    FlTextInputState* right;
    FlTextInputState* overflow;
    FlTextInputState* placeholder_fit;
    FlTextInputState* placeholder_ov;
    FlTextInputState* counter;
    FlUiCtx* ctx;
} AlignState;

static void align_frame(void* user_data) {
    AlignState* st = (AlignState*)user_data;
    st->ctx = g_ui_ctx;
    ui_layout_area(.sizing = { .width = sizing_grow(), .height = sizing_grow() },
                   .direction = LayoutDirection_TopToBottom, .child_gap = 8.0f) {
        fl_text_input_show_impl(FL_S("Left"), st->left, (FlTextInputConfig) { .min_width = 200.0f });
        fl_text_input_show_impl(FL_S("Right"), st->right,
                                (FlTextInputConfig) { .min_width = 200.0f, .align_right = true });
        fl_text_input_show_impl(FL_S("Overflow"), st->overflow,
                                (FlTextInputConfig) { .min_width = 100.0f, .align_right = true });
        fl_text_input_show_impl(
            FL_S("PhFit"), st->placeholder_fit,
            (FlTextInputConfig) { .min_width = 200.0f, .align_right = true, .placeholder = FL_S("hi") });
        fl_text_input_show_impl(FL_S("PhOv"), st->placeholder_ov,
                                (FlTextInputConfig) { .min_width = 100.0f,
                                                      .align_right = true,
                                                      .placeholder = FL_S("very_long_placeholder_text_here") });
        fl_text_input_show_impl(
            FL_S("Counter"), st->counter,
            (FlTextInputConfig) {
                .min_width = 200.0f, .align_right = true, .max_length = 16, .show_character_count = true });
    }
}

static bool text_eq(FlString a, FlString b) {
    return a.length == b.length && memcmp(a.data, b.data, (size_t)a.length) == 0;
}

static bool matches_text_cmd(const UiRenderCommand* cmd, FlString target, f32 min_x) {
    if (cmd->text.length == 0 || cmd->x < min_x) {
        return false;
    }
    return text_eq(cmd->text, target);
}

static bool find_text_cmd(FlString target, f32 min_x, UiRenderCommand* out) {
    const i32 count = ui_get_render_command_count();
    for (i32 i = 0; i < count; i++) {
        UiRenderCommand cmd = { 0 };
        if (ui_get_render_command(i, &cmd) && matches_text_cmd(&cmd, target, min_x)) {
            *out = cmd;
            return true;
        }
    }
    return false;
}

static bool find_caret_cmd(const FlUiCtx* ctx, UiRenderCommand* out) {
    const u32 caret_id = 0xFFFF0000 + (u32)(ctx->frame_counter & 0xFFFF);
    const i32 count = ui_get_render_command_count();
    for (i32 i = 0; i < count; i++) {
        UiRenderCommand cmd = { 0 };
        if (ui_get_render_command(i, &cmd) && cmd.id == caret_id) {
            *out = cmd;
            return true;
        }
    }
    return false;
}

static Clay_BoundingBox element_box(FlString name) {
    const u32 id = fl_input_hashed_id((FlLayoutId) { .name = name, .id = 0 });
    return Clay_GetElementData((Clay_ElementId) { .id = id }).boundingBox;
}

static void click_at(FlApp* app, AlignState* st, i32 x, i32 y) {
    fl_app_inject_mouse_move(app, x, y);
    fl_app_tick(app, st, align_frame);
    fl_app_inject_mouse_button(app, FlMouseButton_Left, true);
    fl_app_tick(app, st, align_frame);
    fl_app_inject_mouse_button(app, FlMouseButton_Left, false);
    fl_app_tick(app, st, align_frame);
}

static void ticks(FlApp* app, AlignState* st, int count) {
    for_count(i, count) {
        fl_app_tick(app, st, align_frame);
    }
}

static void check_text_and_placeholder_alignment(int* utest_result, FlApp* app, AlignState* st, FlString short_val) {
    const Clay_BoundingBox left_inner = element_box(FL_S("Left"));
    const Clay_BoundingBox right_inner = element_box(FL_S("Right"));
    const Clay_BoundingBox ph_fit_box = element_box(FL_S("PhFit"));
    const Clay_BoundingBox ph_ov_box = element_box(FL_S("PhOv"));

    UiRenderCommand left_text = { 0 };
    UiRenderCommand right_text = { 0 };
    UiRenderCommand ph_fit = { 0 };
    UiRenderCommand ph_ov = { 0 };
    ASSERT_TRUE_MSG(find_text_cmd(short_val, -1.0f, &left_text), "left text command found");
    ASSERT_TRUE_MSG(find_text_cmd(short_val, left_text.x + 100.0f, &right_text),
                    "right-aligned text sits near right edge");
    ASSERT_TRUE_MSG(right_text.x + right_text.width <= right_inner.x + right_inner.width + 1.0f,
                    "right-aligned text stays inside right inner box");
    ASSERT_TRUE_MSG(left_text.x < left_inner.x + 20.0f, "left-aligned text stays at left edge");
    ASSERT_TRUE_MSG(find_text_cmd(FL_S("hi"), ph_fit_box.x + 100.0f, &ph_fit), "fitting placeholder aligns right");
    ASSERT_TRUE_MSG(find_text_cmd(FL_S("very_long_placeholder_text_here"), -1.0f, &ph_ov),
                    "overflowing placeholder found");
    ASSERT_TRUE_MSG(ph_ov.x >= ph_ov_box.x - 1.0f && ph_ov.x < ph_ov_box.x + 20.0f,
                    "overflowing placeholder falls back to left");

    const i32 mid_y = (i32)(right_inner.y + right_inner.height * 0.5f);
    click_at(app, st, (i32)(right_inner.x + 10.0f), mid_y);
    ASSERT_EQ_MSG(fl_text_input_cursor_byte_offset(st->right), 0u, "clicking empty left area places caret at start");
    click_at(app, st, (i32)(right_text.x + right_text.width * 0.5f), mid_y);
    ASSERT_EQ_MSG(fl_text_input_cursor_byte_offset(st->right), 1u,
                  "clicking between right-aligned glyphs places caret at byte 1");
    click_at(app, st, (i32)(right_inner.x + right_inner.width - 2.0f), mid_y);
    ASSERT_EQ_MSG(fl_text_input_cursor_byte_offset(st->right), 2u, "clicking right edge places caret at end");

    st->right->cursor_blink_t = 0.0f;
    fl_app_tick(app, st, align_frame);
    UiRenderCommand caret = { 0 };
    ASSERT_TRUE_MSG(find_caret_cmd(st->ctx, &caret), "right-aligned caret rendered");
    ASSERT_TRUE_MSG(caret.x > left_text.x + 100.0f, "caret renders near right edge of text");
}

static void check_counter_and_clear_scroll_reset(int* utest_result, FlApp* app, AlignState* st) {
    const Clay_BoundingBox cnt_box = element_box(FL_S("Counter"));
    const i32 cnt_y = (i32)(cnt_box.y + cnt_box.height * 0.5f);
    click_at(app, st, (i32)(cnt_box.x + cnt_box.width - 2.0f), cnt_y);
    UiRenderCommand counter_cmd = { 0 };
    UiRenderCommand caret = { 0 };
    st->counter->cursor_blink_t = 0.0f;
    fl_app_tick(app, st, align_frame);
    ASSERT_TRUE_MSG(find_text_cmd(FL_S("2/16"), -1.0f, &counter_cmd), "counter rendered");
    ASSERT_TRUE_MSG(find_caret_cmd(st->ctx, &caret), "counter field caret rendered");
    ASSERT_TRUE_MSG(caret.x <= counter_cmd.x + 1.0f, "caret stays left of character counter");

    st->overflow->scroll_offset_x = 80.0f;
    st->overflow->target_scroll_x = 80.0f;
    fl_text_input_set_text(st->overflow, FL_S(""));
    fl_text_input_request_focus(st->overflow, false);
    ticks(app, st, 2);
    ASSERT_TRUE_MSG(st->overflow->scroll_offset_x == 0.0f && st->overflow->target_scroll_x == 0.0f,
                    "clearing an overflowing input resets horizontal scroll offsets");
}

UTEST(text_input, align_right_positions_text_cursor_click_and_overflow) {
    ASSERT_TRUE_MSG(render_fixture_get() != nullptr, "render fixture creation failed");
    FlAppSettings settings = { .window_title = FL_S("ti_align"), .width = 600, .height = 500, .headless = true };
    FlApp* app = fl_app_create(&settings);
    ASSERT_TRUE_MSG(app != nullptr, "fl_app_create(headless) failed");

    AlignState st = {
        .left = fl_text_input_create(64),
        .right = fl_text_input_create(64),
        .overflow = fl_text_input_create(128),
        .placeholder_fit = fl_text_input_create(64),
        .placeholder_ov = fl_text_input_create(64),
        .counter = fl_text_input_create(64),
    };
    const FlString short_val = FL_S("42");
    fl_text_input_set_text(st.left, short_val);
    fl_text_input_set_text(st.right, short_val);
    fl_text_input_set_text(st.overflow, FL_S("0123456789012345678901234567890123456789"));
    fl_text_input_set_text(st.counter, short_val);
    ticks(app, &st, 3);

    check_text_and_placeholder_alignment(utest_result, app, &st, short_val);
    check_counter_and_clear_scroll_reset(utest_result, app, &st);

    fl_text_input_destroy(st.left);
    fl_text_input_destroy(st.right);
    fl_text_input_destroy(st.overflow);
    fl_text_input_destroy(st.placeholder_fit);
    fl_text_input_destroy(st.placeholder_ov);
    fl_text_input_destroy(st.counter);
    fl_app_destroy(app);
}
