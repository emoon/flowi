// Single-line CR/LF rejection, keep-snapshot updates, and independent last_synced tracking tests.

#include "widgets/common.h"
#include <ui/ui_text_edit.h>

typedef struct LiveSyncState {
    FlTextInputState* input;
    FlString external;
    FlSignal signal;
} LiveSyncState;

static void live_sync_frame(void* user_data) {
    LiveSyncState* st = (LiveSyncState*)user_data;
    g_ui_ctx->physical_keyboard_available = true;
    fl_text_input_sync_text_focused(st->input, st->external);
    ui_layout_area(.sizing = { sizing_grow(), sizing_grow() }) {
        st->signal = fl_text_input_show(FL_S("live_sync_input"), st->input, .revert_on_cancel = true);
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
