// Single-line CR/LF rejection, keep-snapshot updates, and independent last_synced tracking tests.

#include "widgets/common.h"
#include <ui/ui_text_edit.h>
#include <limits.h>
#include <math.h>

typedef enum LiveSyncMode {
    LiveSyncMode_Focused,
    LiveSyncMode_UnfocusedOnly,
    LiveSyncMode_IfArmed,
    LiveSyncMode_Skip,
} LiveSyncMode;

typedef struct LiveSyncState {
    FlTextInputState* input;
    FlString external;
    FlSignal signal;
    LiveSyncMode mode;
    bool show_blur_target;
} LiveSyncState;

static void empty_frame(void* user_data) {
    (void)user_data;
}

static void live_sync_frame(void* user_data) {
    LiveSyncState* st = (LiveSyncState*)user_data;
    g_ui_ctx->physical_keyboard_available = true;
    switch (st->mode) {
        case LiveSyncMode_Focused:
            fl_text_input_sync_text_focused(st->input, st->external);
            break;
        case LiveSyncMode_UnfocusedOnly:
            fl_text_input_sync_text(st->input, st->external);
            break;
        case LiveSyncMode_IfArmed:
            fl_text_input_sync_text_if_armed(st->input, st->external);
            break;
        case LiveSyncMode_Skip:
            break;
    }
    ui_layout_area(.sizing = { sizing_grow(), sizing_grow() }) {
        st->signal = fl_text_input_show(FL_S("live_sync_input"), st->input, .revert_on_cancel = true);
        if (st->show_blur_target) {
            fl_button(FL_S("blur_target"));
        }
    }
}

static void live_sync_start(int* utest_result, LiveSyncState* st, FlApp** out_app) {
    ASSERT_TRUE_MSG(render_fixture_get() != nullptr, "render fixture creation failed");
    FlAppSettings settings = { .window_title = FL_S("live sync"), .width = 400, .height = 200, .headless = true };
    FlApp* app = fl_app_create(&settings);
    ASSERT_TRUE_MSG(app != nullptr, "fl_app_create(headless) failed");
    st->input = fl_text_input_create(64);
    ASSERT_TRUE_MSG(st->input != nullptr, "fl_text_input_create failed");
    *out_app = app;
}

static void live_sync_focus(FlApp* app, LiveSyncState* st) {
    fl_text_input_request_focus(st->input, false);
    for_count(f, 3) {
        fl_app_tick(app, st, live_sync_frame);
    }
}

static void live_sync_tap_key(FlApp* app, LiveSyncState* st, FlKey key) {
    fl_app_inject_key(app, key, true);
    fl_app_tick(app, st, live_sync_frame);
    fl_app_inject_key(app, key, false);
    fl_app_tick(app, st, live_sync_frame);
}

static void live_sync_type(FlApp* app, LiveSyncState* st, FlString text) {
    fl_app_inject_text(app, text);
    fl_app_tick(app, st, live_sync_frame);
}

static void live_sync_escape(FlApp* app, LiveSyncState* st) {
    fl_app_inject_key(app, FlKey_Escape, true);
    fl_app_tick(app, st, live_sync_frame);
    fl_app_inject_key(app, FlKey_Escape, false);
}

UTEST(text_input, paste_rejects_cr_and_lf_in_single_line_mode) {
    FlTextInputState state;
    ui_text_input_init(&state, s_arena);
    FlTextInputConfig cfg = { 0 };

    ASSERT_TRUE(ui_text_input_paste(&state, &cfg, FL_S("a\nb")));
    ASSERT_TRUE_MSG(fl_string_equals(ui_text_input_get_text(&state), FL_S("ab")),
                    "LF is stripped from single-line paste");

    ASSERT_TRUE(ui_text_input_paste(&state, &cfg, FL_S("c\r\nd")));
    ASSERT_TRUE_MSG(fl_string_equals(ui_text_input_get_text(&state), FL_S("abcd")),
                    "CRLF is stripped from single-line paste");

    ASSERT_FALSE_MSG(ui_text_input_paste(&state, &cfg, FL_S("\r\n")), "CR/LF-only paste inserts nothing");
    ASSERT_TRUE(fl_string_equals(ui_text_input_get_text(&state), FL_S("abcd")));
}

UTEST(input, text_input_single_line_paste_and_keep_snapshot_preserve_revert) {
    LiveSyncState st = { .external = FL_S("orig") };
    FlApp* app = nullptr;
    live_sync_start(utest_result, &st, &app);
    RETURN_IF_TEST_FAILED();

    fl_app_tick(app, &st, live_sync_frame);
    live_sync_focus(app, &st);
    ASSERT_TRUE_MSG(st.signal.focused, "field is focused");

    live_sync_type(app, &st, FL_S("a\r\nb"));
    EXPECT_TRUE_MSG(fl_string_equals(fl_text_input_get_text(st.input), FL_S("origab")),
                    "single-line input strips CR and LF");

    live_sync_escape(app, &st);
    EXPECT_TRUE_MSG(fl_string_equals(fl_text_input_get_text(st.input), FL_S("orig")),
                    "Escape still restores pre-edit snapshot after CR/LF strip");

    // Non-submit host sanitization/truncation updates the live buffer without clobbering snapshot or last_synced.
    live_sync_focus(app, &st);
    live_sync_type(app, &st, FL_S("_long"));
    ASSERT_TRUE_MSG(fl_string_equals(fl_text_input_get_text(st.input), FL_S("orig_long")), "draft edited");

    FlString cur = fl_text_input_get_text(st.input);
    FlString truncated = { .data = cur.data, .length = 6, .is_static = 0 }; // "orig_l"
    fl_text_input_set_text_keep_snapshot(st.input, truncated);
    fl_app_tick(app, &st, live_sync_frame);
    EXPECT_TRUE_MSG(fl_string_equals(fl_text_input_get_text(st.input), FL_S("orig_l")),
                    "sanitized draft is preserved while external value is unchanged");

    live_sync_escape(app, &st);
    EXPECT_TRUE_MSG(fl_string_equals(fl_text_input_get_text(st.input), FL_S("orig")),
                    "Escape restores pre-edit snapshot after set_text_keep_snapshot");
    const u32 input_clay_id = ui_layout_id_to_clay_id(ID("live_sync_input"));
    const ItemState* item = hashmap_get(&g_ui_ctx->shared->item_state, input_clay_id);
    EXPECT_TRUE_MSG(item != nullptr && !item->state.focused && fabsf(item->state.focused_t) < 1e-6f,
                    "Escape revert clears both focused and focused_t");

    fl_text_input_destroy(st.input);
    fl_app_destroy(app);
}

UTEST(input, text_input_sync_focused_live_edit_step_back_and_escape_revert) {
    LiveSyncState st = { .external = FL_S("$000100") };
    FlApp* app = nullptr;
    live_sync_start(utest_result, &st, &app);
    RETURN_IF_TEST_FAILED();

    fl_app_tick(app, &st, live_sync_frame);
    live_sync_focus(app, &st);
    ASSERT_TRUE_MSG(st.signal.focused, "field is focused");

    // Live-edit $000100 -> $000102 and echo via sync_text_focused: last_synced updates, snapshot stays $000100.
    live_sync_tap_key(app, &st, FlKey_Backspace);
    live_sync_type(app, &st, FL_S("2"));
    ASSERT_TRUE_MSG(fl_string_equals(fl_text_input_get_text(st.input), FL_S("$000102")), "live edit applied");
    st.external = FL_S("$000102");
    fl_app_tick(app, &st, live_sync_frame);

    // Arrow step back to $000100 must update the buffer instead of no-oping against the revert snapshot.
    st.external = FL_S("$000100");
    fl_app_tick(app, &st, live_sync_frame);
    EXPECT_TRUE_MSG(fl_string_equals(fl_text_input_get_text(st.input), FL_S("$000100")),
                    "sync_text_focused back to initial value updates buffer instead of no-oping");

    // Echoed live-edit followed by Escape restores the pre-edit snapshot ($000100).
    live_sync_tap_key(app, &st, FlKey_Backspace);
    live_sync_type(app, &st, FL_S("4"));
    st.external = FL_S("$000104");
    fl_app_tick(app, &st, live_sync_frame);
    live_sync_escape(app, &st);
    EXPECT_TRUE_MSG(fl_string_equals(fl_text_input_get_text(st.input), FL_S("$000100")),
                    "Escape after echoed live edit restores pre-edit snapshot");

    fl_text_input_destroy(st.input);
    fl_app_destroy(app);
}

UTEST(input, text_input_sync_focused_unparseable_draft_and_keep_snapshot_step) {
    LiveSyncState st = { .external = FL_S("$C01234") };
    FlApp* app = nullptr;
    live_sync_start(utest_result, &st, &app);
    RETURN_IF_TEST_FAILED();

    // Unparseable draft: focus at $C01234, backspace to $C0 (echoed), backspace to $ (external stays $C0).
    fl_app_tick(app, &st, live_sync_frame);
    live_sync_focus(app, &st);
    for_count(i, 4) {
        live_sync_tap_key(app, &st, FlKey_Backspace);
    }
    ASSERT_TRUE_MSG(fl_string_equals(fl_text_input_get_text(st.input), FL_S("$C0")), "draft at $C0");
    st.external = FL_S("$C0");
    fl_app_tick(app, &st, live_sync_frame);

    live_sync_tap_key(app, &st, FlKey_Backspace);
    live_sync_tap_key(app, &st, FlKey_Backspace);
    ASSERT_TRUE_MSG(fl_string_equals(fl_text_input_get_text(st.input), FL_S("$")), "unparseable draft $");
    fl_app_tick(app, &st, live_sync_frame);
    EXPECT_TRUE_MSG(fl_string_equals(fl_text_input_get_text(st.input), FL_S("$")),
                    "unparseable draft is preserved when external value is unchanged");

    live_sync_escape(app, &st);
    EXPECT_TRUE_MSG(fl_string_equals(fl_text_input_get_text(st.input), FL_S("$C01234")),
                    "Escape from unparseable draft restores pre-edit snapshot");

    // Accepted step from an unparseable draft via set_text_keep_snapshot + sync_text_focused retains $C01234.
    st.external = FL_S("$C01234");
    fl_app_tick(app, &st, live_sync_frame);
    live_sync_focus(app, &st);
    for_count(i, 6) {
        live_sync_tap_key(app, &st, FlKey_Backspace);
    }
    ASSERT_TRUE_MSG(fl_string_equals(fl_text_input_get_text(st.input), FL_S("$")), "unparseable draft before step");
    fl_text_input_set_text_keep_snapshot(st.input, FL_S("$C01236"));
    st.external = FL_S("$C01236");
    fl_app_tick(app, &st, live_sync_frame);
    EXPECT_TRUE_MSG(fl_string_equals(fl_text_input_get_text(st.input), FL_S("$C01236")),
                    "accepted step updates buffer from unparseable draft");

    live_sync_tap_key(app, &st, FlKey_Backspace);
    fl_app_tick(app, &st, live_sync_frame);
    EXPECT_TRUE_MSG(fl_string_equals(fl_text_input_get_text(st.input), FL_S("$C0123")),
                    "unchanged external value preserves post-step edit");
    live_sync_escape(app, &st);
    EXPECT_TRUE_MSG(st.signal.cancelled, "Escape reports cancelled after accepted step");
    EXPECT_TRUE_MSG(fl_string_equals(fl_text_input_get_text(st.input), FL_S("$C01234")),
                    "Escape retains pre-edit snapshot across accepted step");

    fl_text_input_destroy(st.input);
    fl_app_destroy(app);
}

UTEST(input, text_input_mark_synced_non_canonical_draft_and_step_back) {
    LiveSyncState st = { .external = FL_S("$C01234") };
    FlApp* app = nullptr;
    live_sync_start(utest_result, &st, &app);
    RETURN_IF_TEST_FAILED();

    fl_app_tick(app, &st, live_sync_frame);
    live_sync_focus(app, &st);
    for_count(i, 6) {
        live_sync_tap_key(app, &st, FlKey_Backspace);
    }
    live_sync_type(app, &st, FL_S("0"));
    ASSERT_TRUE_MSG(fl_string_equals(fl_text_input_get_text(st.input), FL_S("$0")), "non-canonical draft $0");

    ui_text_edit_key(st.input, STB_TEXTEDIT_K_LEFT | STB_TEXTEDIT_K_SHIFT);
    const int cursor_before = STB_STATE(st.input)->cursor;
    const int sel_start_before = STB_STATE(st.input)->select_start;
    const int sel_end_before = STB_STATE(st.input)->select_end;
    const short undo_before = STB_STATE(st.input)->undostate.undo_point;
    const short redo_before = STB_STATE(st.input)->undostate.redo_point;
    ASSERT_TRUE_MSG(sel_start_before != sel_end_before, "selection is non-empty");
    ASSERT_TRUE_MSG(undo_before > 0, "undo history is non-empty");

    fl_text_input_mark_synced(nullptr, FL_S("$000000"));
    fl_text_input_mark_synced(st.input, (FlString) { .data = nullptr, .length = 1, .is_static = 0 });

    st.external = FL_S("$000000");
    fl_text_input_mark_synced(st.input, st.external);
    EXPECT_TRUE_MSG(fl_string_equals(fl_text_input_get_text(st.input), FL_S("$0")), "mark_synced preserves buffer");
    EXPECT_EQ(STB_STATE(st.input)->cursor, cursor_before);
    EXPECT_EQ(STB_STATE(st.input)->select_start, sel_start_before);
    EXPECT_EQ(STB_STATE(st.input)->select_end, sel_end_before);
    EXPECT_EQ(STB_STATE(st.input)->undostate.undo_point, undo_before);
    EXPECT_EQ(STB_STATE(st.input)->undostate.redo_point, redo_before);

    live_sync_tap_key(app, &st, FlKey_Backspace);
    ASSERT_TRUE_MSG(fl_string_equals(fl_text_input_get_text(st.input), FL_S("$")), "draft backspaced to $");
    fl_app_tick(app, &st, live_sync_frame);
    EXPECT_TRUE_MSG(fl_string_equals(fl_text_input_get_text(st.input), FL_S("$")),
                    "sync_text_focused no-ops against mark_synced value");

    live_sync_escape(app, &st);
    EXPECT_TRUE_MSG(fl_string_equals(fl_text_input_get_text(st.input), FL_S("$C01234")),
                    "Escape restores original snapshot after mark_synced");

    st.external = FL_S("$000100");
    fl_app_tick(app, &st, live_sync_frame);
    live_sync_focus(app, &st);
    for_count(i, 6) {
        live_sync_tap_key(app, &st, FlKey_Backspace);
    }
    live_sync_type(app, &st, FL_S("102"));
    ASSERT_TRUE_MSG(fl_string_equals(fl_text_input_get_text(st.input), FL_S("$102")), "short-form draft $102");
    st.external = FL_S("$000102");
    fl_text_input_mark_synced(st.input, st.external);
    fl_app_tick(app, &st, live_sync_frame);
    EXPECT_TRUE_MSG(fl_string_equals(fl_text_input_get_text(st.input), FL_S("$102")),
                    "mark_synced leaves short-form draft intact");

    st.external = FL_S("$000100");
    fl_app_tick(app, &st, live_sync_frame);
    EXPECT_TRUE_MSG(fl_string_equals(fl_text_input_get_text(st.input), FL_S("$000100")),
                    "sync_text_focused back to original snapshot updates buffer");

    fl_text_input_destroy(st.input);
    fl_app_destroy(app);
}

UTEST(input, text_input_arm_focused_sync_gates_live_updates) {
    LiveSyncState st = { .external = FL_S("$000100"), .mode = LiveSyncMode_IfArmed };
    FlApp* app = nullptr;
    live_sync_start(utest_result, &st, &app);
    RETURN_IF_TEST_FAILED();

    fl_text_input_arm_focused_sync(nullptr);
    fl_text_input_sync_text_if_armed(nullptr, FL_S("ignored"));

    // Unfocused sync_text_if_armed updates without arming.
    fl_app_tick(app, &st, live_sync_frame);
    EXPECT_TRUE_MSG(fl_string_equals(fl_text_input_get_text(st.input), FL_S("$000100")),
                    "unfocused sync_text_if_armed populates initial value");
    st.external = FL_S("$000102");
    fl_app_tick(app, &st, live_sync_frame);
    EXPECT_TRUE_MSG(fl_string_equals(fl_text_input_get_text(st.input), FL_S("$000102")),
                    "unfocused sync_text_if_armed tracks external updates");

    // Arming before gaining focus is cleared on focus gain (skip sync during focus transition).
    fl_text_input_arm_focused_sync(st.input);
    st.mode = LiveSyncMode_Skip;
    live_sync_focus(app, &st);
    st.mode = LiveSyncMode_IfArmed;
    EXPECT_FALSE_MSG(st.input->focused_sync_armed, "focus gain clears focused_sync_armed");
    live_sync_tap_key(app, &st, FlKey_Backspace);
    ASSERT_TRUE_MSG(fl_string_equals(fl_text_input_get_text(st.input), FL_S("$00010")), "draft edited");

    st.external = FL_S("$000200");
    fl_app_tick(app, &st, live_sync_frame);
    EXPECT_TRUE_MSG(fl_string_equals(fl_text_input_get_text(st.input), FL_S("$00010")),
                    "live update without arm does not overwrite focused draft");

    // Arming applies one external update and rebases snapshot, then disarms.
    fl_text_input_arm_focused_sync(st.input);
    st.external = FL_S("$000204");
    fl_app_tick(app, &st, live_sync_frame);
    EXPECT_TRUE_MSG(fl_string_equals(fl_text_input_get_text(st.input), FL_S("$000204")),
                    "armed sync updates focused draft");

    live_sync_tap_key(app, &st, FlKey_Backspace);
    ASSERT_TRUE_MSG(fl_string_equals(fl_text_input_get_text(st.input), FL_S("$00020")), "post-step edit");
    st.external = FL_S("$000300");
    fl_app_tick(app, &st, live_sync_frame);
    EXPECT_TRUE_MSG(fl_string_equals(fl_text_input_get_text(st.input), FL_S("$00020")),
                    "subsequent unarmed live update leaves draft intact");

    // Armed sync is consumed even when the external value equals the previous frame's value.
    fl_text_input_arm_focused_sync(st.input);
    st.external = FL_S("$000300");
    fl_app_tick(app, &st, live_sync_frame);
    EXPECT_TRUE_MSG(fl_string_equals(fl_text_input_get_text(st.input), FL_S("$00020")),
                    "armed sync with unchanged external value keeps draft");
    st.external = FL_S("$000400");
    fl_app_tick(app, &st, live_sync_frame);
    EXPECT_TRUE_MSG(fl_string_equals(fl_text_input_get_text(st.input), FL_S("$00020")),
                    "consumed arm does not apply on later live update");

    // Live drift ($000204 -> $000400) advances last_synced so an armed step back to $000204 still updates.
    fl_text_input_arm_focused_sync(st.input);
    st.external = FL_S("$000204");
    fl_app_tick(app, &st, live_sync_frame);
    EXPECT_TRUE_MSG(fl_string_equals(fl_text_input_get_text(st.input), FL_S("$000204")),
                    "armed step back to initial snapshot after live drift updates draft");

    fl_text_input_destroy(st.input);
    fl_app_destroy(app);
}

UTEST(input, text_input_arm_focused_sync_clears_on_reject_escape_and_blur) {
    LiveSyncState st = { .external = FL_S("$000204"), .mode = LiveSyncMode_IfArmed };
    FlApp* app = nullptr;
    live_sync_start(utest_result, &st, &app);
    RETURN_IF_TEST_FAILED();

    fl_app_tick(app, &st, live_sync_frame);
    live_sync_focus(app, &st);
    live_sync_tap_key(app, &st, FlKey_Backspace);
    ASSERT_TRUE_MSG(fl_string_equals(fl_text_input_get_text(st.input), FL_S("$00020")), "draft before rejected sync");

    // Rejected sync input still consumes the arm so the next live value cannot overwrite the draft.
    fl_text_input_arm_focused_sync(st.input);
    st.external = (FlString) { .data = nullptr, .length = 1, .is_static = 0 };
    fl_app_tick(app, &st, live_sync_frame);
    st.external = FL_S("$000500");
    fl_app_tick(app, &st, live_sync_frame);
    EXPECT_TRUE_MSG(fl_string_equals(fl_text_input_get_text(st.input), FL_S("$00020")),
                    "rejected sync consumes arm before later live update");

    // Escape restores the snapshot ($000204), not the unarmed live update ($000500).
    live_sync_escape(app, &st);
    EXPECT_TRUE_MSG(fl_string_equals(fl_text_input_get_text(st.input), FL_S("$000204")),
                    "Escape restores rebased snapshot after unarmed live updates");

    // Escape revert itself clears a pending focused_sync_armed (even without a prior sync call).
    live_sync_focus(app, &st);
    fl_text_input_arm_focused_sync(st.input);
    st.mode = LiveSyncMode_Skip;
    live_sync_escape(app, &st);
    st.mode = LiveSyncMode_IfArmed;
    EXPECT_TRUE_MSG(st.signal.cancelled, "Escape reports cancelled");
    EXPECT_FALSE_MSG(st.input->focused_sync_armed, "Escape revert clears focused_sync_armed");

    // Calling sync_text consumes a pending arm.
    live_sync_focus(app, &st);
    live_sync_tap_key(app, &st, FlKey_Backspace);
    fl_text_input_arm_focused_sync(st.input);
    st.mode = LiveSyncMode_UnfocusedOnly;
    fl_app_tick(app, &st, live_sync_frame);
    st.mode = LiveSyncMode_IfArmed;
    EXPECT_FALSE_MSG(st.input->focused_sync_armed, "sync_text consumes focused_sync_armed");

    // Blurring while still shown clears a pending arm via update_focused.
    st.show_blur_target = true;
    fl_app_tick(app, &st, live_sync_frame);
    fl_text_input_arm_focused_sync(st.input);
    st.mode = LiveSyncMode_Skip;
    fl_app_inject_key(app, FlKey_Tab, true);
    bool saw_blur = false;
    for_count(f, 4) {
        fl_app_tick(app, &st, live_sync_frame);
        fl_app_inject_key(app, FlKey_Tab, false);
        if (!st.signal.focused) {
            saw_blur = true;
            break;
        }
    }
    st.mode = LiveSyncMode_IfArmed;
    st.show_blur_target = false;
    EXPECT_TRUE_MSG(saw_blur, "Tab blurred the text input");
    EXPECT_FALSE_MSG(st.input->focused_sync_armed, "in-frame blur clears focused_sync_armed");

    // Losing focus (frame gap) clears a pending arm.
    live_sync_focus(app, &st);
    fl_text_input_arm_focused_sync(st.input);
    fl_app_tick(app, &st, empty_frame);
    fl_app_tick(app, &st, empty_frame);
    st.mode = LiveSyncMode_Skip;
    fl_app_tick(app, &st, live_sync_frame);
    st.mode = LiveSyncMode_IfArmed;
    EXPECT_FALSE_MSG(st.input->focused_sync_armed, "frame gap clears focused_sync_armed");

    fl_text_input_destroy(st.input);
    fl_app_destroy(app);
}

static bool ti_cmd_matches_text(const UiRenderCommand* cmd, const char* text, size_t length) {
    if (cmd->type != UiRenderCmd_Text || cmd->text.length != length) {
        return false;
    }
    return memory_compare(cmd->text.data, text, length) == 0;
}

static bool ti_text_run_rendered(const char* text) {
    const size_t length = strlen(text);
    const int count = ui_get_render_command_count();
    for_count(i, count) {
        UiRenderCommand cmd;
        if (ui_get_render_command(i, &cmd) && ti_cmd_matches_text(&cmd, text, length)) {
            return true;
        }
    }
    return false;
}

static bool ti_find_caret_x(float expected_width, float* out_x) {
    const int count = ui_get_render_command_count();
    for_count(i, count) {
        UiRenderCommand cmd;
        if (!ui_get_render_command(i, &cmd) || cmd.type != UiRenderCmd_Rectangle) {
            continue;
        }
        if (fabsf(cmd.width - expected_width) < 0.51f) {
            *out_x = cmd.x;
            return true;
        }
    }
    return false;
}

static void drop_after_show_frame(void* user_data) {
    (void)user_data;
    g_ui_ctx->physical_keyboard_available = true;
    FlTextInputState* transient = fl_text_input_create(16);
    fl_text_input_set_text(transient, FL_S("a\xC3\xA9"));

    ui_layout_area(.sizing = { sizing_grow(), sizing_grow() }) {
        fl_text_input_show(FL_S("transient_input"), transient, .max_length = 5, .show_character_count = true,
                           .min_width = 200.0f);
    }

    // Overwrite scratch memory and destroy the input before ui_update_end lays out Clay text.
    arena_scratch_auto(churn);
    char* noise = arena_alloc_array(churn.arena, char, 128);
    memory_set(noise, 128, 'Z', 128);
    fl_text_input_destroy(transient);
}

UTEST(input, text_input_drop_after_show_and_counter_survive_frame_layout) {
    ASSERT_TRUE_MSG(render_fixture_get() != nullptr, "render fixture creation failed");
    FlAppSettings settings = { .window_title = FL_S("drop after show"), .width = 400, .height = 200, .headless = true };
    FlApp* app = fl_app_create(&settings);
    ASSERT_TRUE_MSG(app != nullptr, "fl_app_create(headless) failed");

    fl_app_tick(app, nullptr, drop_after_show_frame);

    ASSERT_TRUE_CHECKS(
        TRUE_CHECK(ti_text_run_rendered("a\xC3\xA9"), "displayed text survives destroying TextInput before end_frame"),
        TRUE_CHECK(ti_text_run_rendered("2/5"),
                   "character counter counts UTF-8 codepoints and survives scratch rewind"), );

    fl_app_destroy(app);
}

typedef struct PasswordFrameState {
    FlTextInputState* input;
    FlSignal signal;
} PasswordFrameState;

static void password_mode_frame(void* user_data) {
    PasswordFrameState* st = (PasswordFrameState*)user_data;
    g_ui_ctx->physical_keyboard_available = true;
    ui_layout_area(.sizing = { sizing_grow(), sizing_grow() }) {
        st->signal = fl_text_input_show(FL_S("pwd_input"), st->input, .password_mode = true, .min_width = 260.0f,
                                        .widget = { .focusable = FlFocusable_Yes, .auto_focus = true });
    }
}

UTEST(input, text_input_password_mode_masks_text_and_places_caret_on_bullets) {
    ASSERT_TRUE_MSG(render_fixture_get() != nullptr, "render fixture creation failed");
    FlAppSettings settings = { .window_title = FL_S("password mode"), .width = 400, .height = 200, .headless = true };
    FlApp* app = fl_app_create(&settings);
    ASSERT_TRUE_MSG(app != nullptr, "fl_app_create(headless) failed");

    PasswordFrameState st = { .input = fl_text_input_create(64) };
    fl_text_input_set_text(st.input, FL_S("a\xC3\xA9"
                                          "b"));

    float caret_x = 0.0f;
    bool found_caret = false;
    for_count(f, 40) {
        fl_app_tick(app, &st, password_mode_frame);
        if (st.signal.focused && ti_find_caret_x(2.0f, &caret_x)) {
            found_caret = true;
            break;
        }
    }

    const char* bullets = "\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2";
    const float expected_width = ui_text_edit_measure(g_ui_ctx, string_from_cstr_len(bullets, 9)).x;
    const float expected_x = (float)FlBorderWidth_Medium + (float)FlSpacing_SM + expected_width;
    ASSERT_TRUE_CHECKS(
        TRUE_CHECK(ti_text_run_rendered(bullets), "password_mode renders one bullet per UTF-8 codepoint"),
        TRUE_CHECK(!ti_text_run_rendered("a\xC3\xA9"
                                         "b"),
                   "password_mode does not render cleartext"),
        TRUE_CHECK(found_caret, "caret renders in password_mode"),
        TRUE_CHECK(fabsf(caret_x - expected_x) <= 1.0f, "caret x matches masked bullet width"), );

    fl_text_input_destroy(st.input);
    fl_app_destroy(app);
}

UTEST(text_input, insert_delete_keep_nul_termination_and_clamp_selection_bounds) {
    FlTextInputState state;
    ui_text_input_init(&state, s_arena);
    FlTextInputConfig cfg = { .max_length = 10 };
    FlTextInputConfig unlimited = { 0 };

    // Fill to exact initial capacity boundary and verify NUL terminator.
    char chunk[256];
    memory_set(chunk, sizeof(chunk), 'a', sizeof(chunk));
    ASSERT_TRUE_CHECKS(
        TRUE_CHECK(ui_text_input_paste(&state, &unlimited, string_from_cstr_len(chunk, sizeof(chunk))), "paste 256"),
        TRUE_CHECK(state.buffer_length == 256u && state.buffer_capacity >= 257u, "capacity reserves NUL slot"),
        TRUE_CHECK(state.buffer[state.buffer_length] == '\0', "insert maintains NUL terminator"),
        TRUE_CHECK(ui_text_edit_key(&state, STB_TEXTEDIT_K_BACKSPACE), "backspace mutates buffer"),
        TRUE_CHECK(state.buffer_length == 255u && state.buffer[255] == '\0', "delete maintains NUL terminator"), );

    // Out-of-bounds selection indices clamp cleanly in selection and paste_room math.
    ui_text_input_set_text(&state, FL_S("ab"));
    STB_STATE(&state)->select_start = -5;
    STB_STATE(&state)->select_end = 99;
    STB_STATE(&state)->cursor = 99;
    const FlString sel = ui_text_edit_selection(&state);
    ASSERT_TRUE_CHECKS(
        TRUE_CHECK(sel.length == 2u, "selection clamps to buffer length"),
        TRUE_CHECK(ui_text_input_paste(&state, &cfg, FL_S("xyz")), "paste with clamped selection succeeds"),
        TRUE_CHECK(fl_string_equals(ui_text_input_get_text(&state), FL_S("xyz")), "clamped selection replaced"),
        TRUE_CHECK(state.buffer[state.buffer_length] == '\0', "post-paste NUL terminator intact"), );

    // At the INT_MAX - 64 cap, paste and direct key insertion both reject without mutating buffer_length.
    const u32 cap = (u32)(INT_MAX - 64);
    state.buffer_length = cap;
    STB_STATE(&state)->cursor = (int)cap;
    STB_STATE(&state)->select_start = (int)cap;
    STB_STATE(&state)->select_end = (int)cap;
    ASSERT_TRUE_CHECKS(
        TRUE_CHECK(!ui_text_input_paste(&state, &unlimited, FL_S("x")), "paste rejects at INT_MAX - 64 cap"),
        TRUE_CHECK(state.buffer_length == cap, "rejected paste preserves length"),
        TRUE_CHECK(!ui_text_edit_key(&state, 'x'), "direct insert rejects at INT_MAX - 64 cap"),
        TRUE_CHECK(state.buffer_length == cap, "rejected insert preserves length"), );
}

typedef struct NoopKeyFrameState {
    FlTextInputState* input;
    FlSignal signal;
} NoopKeyFrameState;

static void noop_key_frame(void* user_data) {
    NoopKeyFrameState* st = (NoopKeyFrameState*)user_data;
    g_ui_ctx->physical_keyboard_available = true;
    ui_layout_area(.sizing = { sizing_grow(), sizing_grow() }) {
        st->signal = fl_text_input_show(FL_S("noop_input"), st->input, .min_width = 200.0f,
                                        .widget = { .focusable = FlFocusable_Yes, .auto_focus = true });
    }
}

static bool noop_tap_and_check_changed(FlApp* app, NoopKeyFrameState* st, FlKey key) {
    fl_app_inject_key(app, key, true);
    fl_app_tick(app, st, noop_key_frame);
    const bool changed = st->signal.text_changed;
    fl_app_inject_key(app, key, false);
    fl_app_tick(app, st, noop_key_frame);
    return changed;
}

UTEST(input, text_input_noop_edit_keys_do_not_set_text_changed) {
    ASSERT_TRUE_MSG(render_fixture_get() != nullptr, "render fixture creation failed");
    FlAppSettings settings = { .window_title = FL_S("noop keys"), .width = 400, .height = 200, .headless = true };
    FlApp* app = fl_app_create(&settings);
    ASSERT_TRUE_MSG(app != nullptr, "fl_app_create(headless) failed");

    NoopKeyFrameState st = { .input = fl_text_input_create(64) };
    for_count(f, 4) {
        fl_app_tick(app, &st, noop_key_frame);
    }
    fl_app_inject_text(app, FL_S("ab"));
    fl_app_tick(app, &st, noop_key_frame);
    ASSERT_TRUE(st.signal.text_changed);

    const bool del_at_end = noop_tap_and_check_changed(app, &st, FlKey_Delete);
    noop_tap_and_check_changed(app, &st, FlKey_Home);
    const bool bs_at_start = noop_tap_and_check_changed(app, &st, FlKey_Backspace);
    ASSERT_TRUE_CHECKS(TRUE_CHECK(!del_at_end, "Delete at end does not set text_changed"),
                       TRUE_CHECK(!bs_at_start, "Backspace at start does not set text_changed"), );

    fl_text_input_destroy(st.input);
    fl_app_destroy(app);
}

static FlFontId s_scroll_dt_font;

static void scroll_dt_frame(void* user_data) {
    NoopKeyFrameState* st = (NoopKeyFrameState*)user_data;
    g_ui_ctx->physical_keyboard_available = true;
    if (s_scroll_dt_font == 0) {
        s_scroll_dt_font
            = font_cache_load_font_memory(g_ui_ctx->shared->font_cache, k_glyph_test_ttf, k_glyph_test_ttf_size, 16);
    }
    ui_font_set(s_scroll_dt_font);
    ui_layout_area(.sizing = { sizing_grow(), sizing_grow() }) {
        st->signal = fl_text_input_show(FL_S("scroll_dt_input"), st->input, .min_width = 90.0f,
                                        .widget = { .focusable = FlFocusable_Yes, .auto_focus = true });
    }
}

UTEST(input, text_input_scroll_easing_scales_with_delta_time) {
    ASSERT_TRUE_MSG(render_fixture_get() != nullptr, "render fixture creation failed");
    FlAppSettings settings = { .window_title = FL_S("scroll dt"), .width = 800, .height = 200, .headless = true };
    FlApp* app = fl_app_create(&settings);
    ASSERT_TRUE_MSG(app != nullptr, "fl_app_create(headless) failed");

    s_scroll_dt_font = 0;
    NoopKeyFrameState slow = { .input = fl_text_input_create(64) };
    fl_text_input_set_text(slow.input, FL_S("AAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"));
    fl_app_set_test_dt(app, 1.0f / 240.0f);
    for_count(f, 4) {
        fl_app_tick(app, &slow, scroll_dt_frame);
    }
    const float offset_small_dt = slow.input->scroll_offset_x;

    NoopKeyFrameState fast = { .input = fl_text_input_create(64) };
    fl_text_input_set_text(fast.input, FL_S("AAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"));
    fl_app_set_test_dt(app, 1.0f / 30.0f);
    for_count(f, 4) {
        fl_app_tick(app, &fast, scroll_dt_frame);
    }
    const float offset_large_dt = fast.input->scroll_offset_x;

    ASSERT_TRUE_CHECKS(
        TRUE_CHECK(offset_small_dt > 0.0f, "small dt advances scroll offset"),
        TRUE_CHECK(offset_large_dt > offset_small_dt * 2.0f, "larger dt advances scroll easing faster"), );

    fl_text_input_destroy(slow.input);
    fl_text_input_destroy(fast.input);
    fl_app_destroy(app);
}
