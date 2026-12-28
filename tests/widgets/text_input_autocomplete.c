// Autocomplete support: caret/selection UTF-8 byte offsets, programmatic text+cursor replacement,
// retain_focus_on_nav, single-frame blur (deferred on anchored overlays), overlap routing, and multi-window hit
// testing.

#include "widgets/common.h"
#include <flowi/ui/popup.h>
#include <ui/ui_text_edit.h>

static const FlKey s_ac_nav_keys[] = { FlKey_Tab, FlKey_Up, FlKey_Down, FlKey_Page_Up, FlKey_Page_Down };

typedef struct AutocompleteState {
    FlTextInputState* input;
    FlTextInputState* above;
    FlTextInputState* below;
    FlSignal signal;
    FlSignal above_signal;
    FlSignal below_signal;
    FlSignal overlay_btn_signal;
    bool retain_focus_on_nav;
    bool show_siblings;
    bool attach_overlay;
    bool password_mode;
    bool hide_input;
    bool in_popup;
    bool popup_open;
    bool popup_was_closed;
    bool attach_passthrough_cover;
    bool show_bg_button;
    FlSignal cover_btn_signal;
    FlElementState cover_btn_elem;
    FlSignal bg_btn_signal;
    FlElementState bg_btn_elem;
    f32 min_width;
    f32 ui_scale;
    bool nav_pressed[sizeof_array(s_ac_nav_keys)];
    FlElementState input_elem;
    FlElementState overlay_btn_elem;
    FlFontId font;
    f32 w_a;
    f32 w_ae;
    f32 w_bullet;
} AutocompleteState;

static void ac_prepare_font(AutocompleteState* st, FlUiCtx* ctx) {
    if (st->ui_scale > 0.0f) {
        ui_set_scale(st->ui_scale, st->ui_scale);
    }
    if (st->font == 0) {
        st->font = fl_font_load(FL_S(FLOWI_TEST_DATA_DIR "/Roboto-Regular.ttf"), 16);
        fl_font_ensure_loaded();
    }
    fl_font_set(st->font);

    st->w_a = ui_text_edit_measure(ctx, FL_S("a")).x;
    st->w_ae = ui_text_edit_measure(ctx, FL_S("a\xC3\xA9")).x;
    st->w_bullet = ui_text_edit_measure(ctx, FL_S("\xE2\x80\xA2")).x;
}

static void ac_render_overlay(AutocompleteState* st, FlLayoutId input_id) {
    FlLayoutId overlay_id = { .name = FL_S("ac_overlay"), .id = 0 };
    fl_floating_start(overlay_id);
    fl_floating_configure((FlFloatingConfig) {
        .attach_to = FlFloatingAttachTo_Element,
        .parent_id = fl_input_hashed_id(input_id),
        .element_attach = FlFloatingAttachPoint_LeftTop,
        .parent_attach = FlFloatingAttachPoint_LeftBottom,
        .z_index = 20,
        .pointer_capture = FlFloatingPointerCapture_Capture,
        .sizing = { sizing_fixed(200.0f), sizing_fixed(80.0f) },
    });
    st->overlay_btn_signal = fl_button(FL_S("ac_suggestion"));
    st->overlay_btn_elem = fl_input_get_element_state((FlLayoutId) { .name = FL_S("ac_suggestion"), .id = 0 });
    fl_layout_end();
}

static void ac_render_fields(AutocompleteState* st, FlLayoutId input_id, f32 width) {
    if (st->show_siblings && st->above) {
        st->above_signal = fl_text_input_show(FL_S("ac_above"), st->above, .min_width = width);
    }
    if (!st->hide_input) {
        st->signal
            = fl_text_input_show(input_id.name, st->input, .min_width = width, .revert_on_cancel = true,
                                 .retain_focus_on_nav = st->retain_focus_on_nav, .password_mode = st->password_mode);
        st->input_elem = fl_input_get_element_state(input_id);
    }
    if (st->attach_overlay) {
        ac_render_overlay(st, input_id);
    }
    if (st->attach_passthrough_cover) {
        fl_floating_start((FlLayoutId) { .name = FL_S("ac_cover"), .id = 0 });
        fl_floating_configure((FlFloatingConfig) {
            .attach_to = FlFloatingAttachTo_Element,
            .parent_id = fl_input_hashed_id(input_id),
            .element_attach = FlFloatingAttachPoint_LeftTop,
            .parent_attach = FlFloatingAttachPoint_LeftTop,
            .z_index = 25,
            .pointer_capture = FlFloatingPointerCapture_Passthrough,
            .sizing = { sizing_fixed(80.0f), sizing_fixed(32.0f) },
        });
        st->cover_btn_signal = fl_button(FL_S("ac_cover_btn"));
        st->cover_btn_elem = fl_input_get_element_state((FlLayoutId) { .name = FL_S("ac_cover_btn"), .id = 0 });
        fl_layout_end();
    }
    if (st->show_siblings && st->below) {
        st->below_signal = fl_text_input_show(FL_S("ac_below"), st->below, .min_width = width);
    }
}

static void autocomplete_frame(void* user_data) {
    AutocompleteState* st = (AutocompleteState*)user_data;
    FlUiCtx* ctx = g_ui_ctx;
    ctx->physical_keyboard_available = true;
    ac_prepare_font(st, ctx);

    FlLayoutId input_id = { .name = FL_S("ac_input"), .id = 0 };
    const f32 width = st->min_width > 0.0f ? st->min_width : 240.0f;

    ui_layout_area(.sizing = { sizing_grow(), sizing_grow() }, .direction = FlLayoutDirection_TopToBottom,
                   .child_gap = 12) {
        if (st->in_popup) {
            if (fl_popup_was_closed()) {
                st->popup_was_closed = true;
                st->popup_open = false;
            }
            if (st->popup_open) {
                fl_popup_begin((FlLayoutId) { .name = FL_S("ac_popup"), .id = 0 },
                               (FlPopupConfig) { .anchor = FlPopupAnchor_Point,
                                                 .point = { 20.0f, 20.0f },
                                                 .capture_input = true,
                                                 .auto_close = true,
                                                 .z_index = 10 });
                ui_layout_area(.sizing = { sizing_fixed(260.0f), sizing_fixed(44.0f) }) {
                    ac_render_fields(st, input_id, width);
                }
                fl_popup_end();
            }
            if (st->show_bg_button) {
                ui_layout_area(.sizing = { sizing_grow(), sizing_fixed(120.0f) }) {}
                st->bg_btn_signal = fl_button(FL_S("ac_bg_btn"));
                st->bg_btn_elem = fl_input_get_element_state((FlLayoutId) { .name = FL_S("ac_bg_btn"), .id = 0 });
            }
        } else {
            ac_render_fields(st, input_id, width);
        }
    }

    // Read key_pressed AFTER showing the TextInput to confirm the widget did not swallow them.
    for_count(i, sizeof_array(s_ac_nav_keys)) {
        st->nav_pressed[i] = fl_input_key_pressed(s_ac_nav_keys[i]);
    }
}

static FlApp* ac_start(FlString title, i32 height) {
    if (render_fixture_get() == nullptr) {
        return nullptr;
    }
    FlAppSettings settings = { .window_title = title, .width = 400, .height = height, .headless = true };
    return fl_app_create(&settings);
}

static void ac_focus(FlApp* app, AutocompleteState* st) {
    fl_text_input_request_focus(st->input, false);
    for_count(f, 3) {
        fl_app_tick(app, st, autocomplete_frame);
    }
}

static void ac_tap_key(FlApp* app, AutocompleteState* st, FlKey key) {
    fl_app_inject_key(app, key, true);
    fl_app_tick(app, st, autocomplete_frame);
    fl_app_inject_key(app, key, false);
    fl_app_tick(app, st, autocomplete_frame);
}

static void ac_click(FlApp* app, AutocompleteState* st, i32 x, i32 y) {
    fl_app_inject_mouse_move(app, x, y);
    fl_app_tick(app, st, autocomplete_frame);
    fl_app_tick(app, st, autocomplete_frame);
    fl_app_inject_mouse_button(app, FlMouseButton_Left, true);
    fl_app_tick(app, st, autocomplete_frame);
    fl_app_inject_mouse_button(app, FlMouseButton_Left, false);
    fl_app_tick(app, st, autocomplete_frame);
}

static bool ac_selection_eq(FlTextInputState* input, u32 start, u32 end) {
    FlTextInputSelection sel = fl_text_input_selection_byte_range(input);
    return sel.start == start && sel.end == end;
}

static bool ac_focused_steady(const AutocompleteState* st) {
    return st->signal.focused && !fl_text_input_blurred(st->input);
}

UTEST(input, text_input_caret_and_selection_byte_offsets) {
    FlApp* app = ac_start(FL_S("ac caret"), 240);
    ASSERT_TRUE(app != nullptr);

    EXPECT_EQ(0u, fl_text_input_cursor_byte_offset(nullptr));
    EXPECT_TRUE(ac_selection_eq(nullptr, 0u, 0u));

    AutocompleteState st = { .input = fl_text_input_create(64) };
    ac_focus(app, &st);
    ASSERT_TRUE(st.signal.focused);
    EXPECT_EQ(0u, fl_text_input_cursor_byte_offset(st.input));

    // Type multi-byte UTF-8: "aé+1" (1 + 2 + 1 + 1 = 5 bytes).
    fl_app_inject_text(app, FL_S("a\xC3\xA9+1"));
    fl_app_tick(app, &st, autocomplete_frame);
    EXPECT_EQ(5u, fl_text_input_cursor_byte_offset(st.input));
    EXPECT_TRUE(ac_selection_eq(st.input, 5u, 5u));

    // Move left across '1', '+', and 2-byte 'é'.
    ac_tap_key(app, &st, FlKey_Left);
    EXPECT_EQ(4u, fl_text_input_cursor_byte_offset(st.input));
    ac_tap_key(app, &st, FlKey_Left);
    EXPECT_EQ(3u, fl_text_input_cursor_byte_offset(st.input));
    ac_tap_key(app, &st, FlKey_Left);
    EXPECT_EQ(1u, fl_text_input_cursor_byte_offset(st.input));

    // Shift+Right selects the 2-byte 'é' (bytes 1..3).
    fl_app_inject_key(app, FlKey_Left_Shift, true);
    ac_tap_key(app, &st, FlKey_Right);
    fl_app_inject_key(app, FlKey_Left_Shift, false);
    fl_app_tick(app, &st, autocomplete_frame);
    EXPECT_TRUE(ac_selection_eq(st.input, 1u, 3u));

    // Home and End.
    ac_tap_key(app, &st, FlKey_Home);
    EXPECT_EQ(0u, fl_text_input_cursor_byte_offset(st.input));
    ac_tap_key(app, &st, FlKey_End);
    EXPECT_EQ(5u, fl_text_input_cursor_byte_offset(st.input));

    fl_text_input_destroy(st.input);
    fl_app_destroy(app);
}

UTEST(input, text_input_mouse_click_caret_placement) {
    FlApp* app = ac_start(FL_S("ac click"), 240);
    ASSERT_TRUE(app != nullptr);

    AutocompleteState st = { .input = fl_text_input_create(64) };
    fl_text_input_set_text(st.input, FL_S("a\xC3\xA9+1"));
    ac_focus(app, &st);
    ASSERT_TRUE(st.input_elem.found && st.w_a > 0.0f && st.w_ae > st.w_a && st.w_bullet > 0.0f);

    // Mouse click on left half and right half of multi-byte 'é' inside "aé+1".
    const f32 text_origin_x = st.input_elem.pos.x + (f32)FlSpacing_SM;
    const i32 click_y = (i32)(st.input_elem.pos.y + st.input_elem.size.y * 0.5f);
    ac_click(app, &st, (i32)(text_origin_x + st.w_a + (st.w_ae - st.w_a) * 0.2f), click_y);
    EXPECT_EQ(1u, fl_text_input_cursor_byte_offset(st.input));
    ac_click(app, &st, (i32)(text_origin_x + st.w_a + (st.w_ae - st.w_a) * 0.8f), click_y);
    EXPECT_EQ(3u, fl_text_input_cursor_byte_offset(st.input));

    // Password mode clicks map bullets to UTF-8 codepoint boundaries ('a' -> 1, 'é' -> 3).
    st.password_mode = true;
    fl_app_tick(app, &st, autocomplete_frame);
    ac_click(app, &st, (i32)(text_origin_x + st.w_bullet * 0.8f), click_y);
    EXPECT_EQ(1u, fl_text_input_cursor_byte_offset(st.input));
    ac_click(app, &st, (i32)(text_origin_x + st.w_bullet * 1.8f), click_y);
    EXPECT_EQ(3u, fl_text_input_cursor_byte_offset(st.input));

    // Non-1.0 UI scale (1.5x): clicking right half of 'é' still lands at byte 3.
    st.password_mode = false;
    st.ui_scale = 1.5f;
    for_count(f, 2) {
        fl_app_tick(app, &st, autocomplete_frame);
    }
    const f32 origin_scaled = st.input_elem.pos.x + (f32)FlSpacing_SM * 1.5f;
    const i32 click_y_scaled = (i32)(st.input_elem.pos.y + st.input_elem.size.y * 0.5f);
    ac_click(app, &st, (i32)(origin_scaled + st.w_a + (st.w_ae - st.w_a) * 0.8f), click_y_scaled);
    EXPECT_EQ(3u, fl_text_input_cursor_byte_offset(st.input));

    // Horizontally scrolled field: clicking inside a scrolled long string lands past the scrolled-off prefix.
    st.ui_scale = 1.0f;
    st.min_width = 90.0f;
    fl_app_set_test_dt(app, 1.0f / 30.0f);
    fl_text_input_set_text(st.input, FL_S("0123456789abcdefghijklmnopqrstuvwxyz"));
    for_count(f, 12) {
        fl_app_tick(app, &st, autocomplete_frame);
    }
    ASSERT_TRUE(st.input->scroll_offset_x > 10.0f);
    const i32 scroll_y = (i32)(st.input_elem.pos.y + st.input_elem.size.y * 0.5f);
    ac_click(app, &st, (i32)(st.input_elem.pos.x + (f32)FlSpacing_SM + 4.0f), scroll_y);
    const u32 scrolled_caret = fl_text_input_cursor_byte_offset(st.input);
    EXPECT_TRUE(scrolled_caret > 0u && scrolled_caret < 36u);

    fl_text_input_destroy(st.input);
    fl_app_destroy(app);
}

UTEST(input, text_input_set_text_with_cursor_clamps_utf8_keeps_focus_and_snapshot) {
    FlApp* app = ac_start(FL_S("ac splice"), 240);
    ASSERT_TRUE(app != nullptr);

    AutocompleteState st = { .input = fl_text_input_create(64) };
    fl_text_input_set_text(st.input, FL_S("orig"));
    ac_focus(app, &st);
    ASSERT_TRUE(st.signal.focused);

    // Replace text with cursor in the middle of a multi-byte char: "aé+1", byte 2 -> snaps back to byte 1.
    fl_text_input_set_text_with_cursor(st.input, FL_S("a\xC3\xA9+1"), 2);
    EXPECT_EQ(1u, fl_text_input_cursor_byte_offset(st.input));
    EXPECT_TRUE(fl_string_equals(fl_text_input_get_text(st.input), FL_S("a\xC3\xA9+1")));

    // Out-of-range offset clamps to text length.
    fl_text_input_set_text_with_cursor(st.input, FL_S("s_chunky_buf + 0x40"), 999);
    EXPECT_EQ(19u, fl_text_input_cursor_byte_offset(st.input));

    // Place caret at byte 12 (right after "s_chunky_buf"), verify focus stays and snapshot is still "orig".
    fl_text_input_set_text_with_cursor(st.input, FL_S("s_chunky_buf + 0x40"), 12);
    fl_app_tick(app, &st, autocomplete_frame);
    ASSERT_TRUE_CHECKS(TRUE_CHECK(ac_focused_steady(&st), "post-splice keeps focus without blur"),
                       TRUE_CHECK(fl_text_input_cursor_byte_offset(st.input) == 12u, "post-splice caret at byte 12"),
                       TRUE_CHECK(fl_string_equals(fl_text_input_get_text(st.input), FL_S("s_chunky_buf + 0x40")),
                                  "post-splice text matches"), );

    // Escape restores the pre-edit snapshot "orig" and fires single-frame blur.
    EXPECT_FALSE(fl_text_input_blurred(nullptr));
    fl_app_inject_key(app, FlKey_Escape, true);
    fl_app_tick(app, &st, autocomplete_frame);
    ASSERT_TRUE_CHECKS(
        TRUE_CHECK(st.signal.cancelled && !st.signal.focused, "Escape cancels and blurs"),
        TRUE_CHECK(fl_text_input_blurred(st.input), "Escape sets single-frame blurred"),
        TRUE_CHECK(fl_string_equals(fl_text_input_get_text(st.input), FL_S("orig")), "Escape restores snapshot"), );

    // Hiding the field on the next frame (e.g. a blur handler leaving edit mode) still clears blurred().
    st.hide_input = true;
    fl_app_inject_key(app, FlKey_Escape, false);
    fl_app_tick(app, &st, autocomplete_frame);
    EXPECT_FALSE(fl_text_input_blurred(st.input));

    fl_text_input_destroy(st.input);
    fl_app_destroy(app);
}

UTEST(input, text_input_retain_focus_on_nav_and_overlay_blur_deferral) {
    FlApp* app = ac_start(FL_S("ac nav blur"), 320);
    ASSERT_TRUE(app != nullptr);

    AutocompleteState st = {
        .input = fl_text_input_create(64),
        .above = fl_text_input_create(64),
        .below = fl_text_input_create(64),
        .retain_focus_on_nav = true,
        .show_siblings = true,
        .attach_overlay = true,
    };
    ac_focus(app, &st);
    ASSERT_TRUE(st.signal.focused);

    // Tab, Up, Down, PageUp, PageDown keep focus while key_pressed reports each key after show().
    for_count(i, sizeof_array(s_ac_nav_keys)) {
        fl_app_inject_key(app, s_ac_nav_keys[i], true);
        fl_app_tick(app, &st, autocomplete_frame);
        EXPECT_TRUE(ac_focused_steady(&st));
        EXPECT_TRUE(st.nav_pressed[i]);
        fl_app_inject_key(app, s_ac_nav_keys[i], false);
        fl_app_tick(app, &st, autocomplete_frame);
        EXPECT_TRUE(st.signal.focused && !st.above_signal.focused && !st.below_signal.focused);
    }

    // Shift+Tab also keeps focus on the input.
    fl_app_inject_key(app, FlKey_Left_Shift, true);
    fl_app_inject_key(app, FlKey_Tab, true);
    fl_app_tick(app, &st, autocomplete_frame);
    EXPECT_TRUE(ac_focused_steady(&st));
    EXPECT_TRUE(st.nav_pressed[0]);
    fl_app_inject_key(app, FlKey_Tab, false);
    fl_app_inject_key(app, FlKey_Left_Shift, false);
    fl_app_tick(app, &st, autocomplete_frame);
    EXPECT_TRUE(st.signal.focused && !st.above_signal.focused);

    // Clicking a button inside the real Floating anchored overlay does NOT blur on press or release,
    // and the overlay button still receives its click.
    ASSERT_TRUE(st.overlay_btn_elem.found);
    const i32 ox = (i32)(st.overlay_btn_elem.pos.x + st.overlay_btn_elem.size.x * 0.5f);
    const i32 oy = (i32)(st.overlay_btn_elem.pos.y + st.overlay_btn_elem.size.y * 0.5f);
    fl_app_inject_mouse_move(app, ox, oy);
    fl_app_tick(app, &st, autocomplete_frame);
    fl_app_tick(app, &st, autocomplete_frame);
    fl_app_inject_mouse_button(app, FlMouseButton_Left, true);
    fl_app_tick(app, &st, autocomplete_frame);
    EXPECT_TRUE(ac_focused_steady(&st));
    fl_app_inject_mouse_button(app, FlMouseButton_Left, false);
    fl_app_tick(app, &st, autocomplete_frame);
    EXPECT_TRUE(ac_focused_steady(&st));
    EXPECT_TRUE(st.overlay_btn_signal.clicked);

    // Clicking outside both input and overlay blurs for a single frame.
    fl_app_inject_mouse_move(app, 380, 300);
    fl_app_tick(app, &st, autocomplete_frame);
    fl_app_inject_mouse_button(app, FlMouseButton_Left, true);
    fl_app_tick(app, &st, autocomplete_frame);
    EXPECT_TRUE(!st.signal.focused && fl_text_input_blurred(st.input));
    fl_app_inject_mouse_button(app, FlMouseButton_Left, false);
    fl_app_tick(app, &st, autocomplete_frame);
    EXPECT_FALSE(fl_text_input_blurred(st.input));

    fl_text_input_destroy(st.input);
    fl_text_input_destroy(st.above);
    fl_text_input_destroy(st.below);
    fl_app_destroy(app);
}

UTEST(input, text_input_tab_blur_and_same_tick_move_press) {
    FlApp* app = ac_start(FL_S("ac tab press"), 320);
    ASSERT_TRUE(app != nullptr);

    AutocompleteState st = {
        .input = fl_text_input_create(64),
        .below = fl_text_input_create(64),
        .show_siblings = true,
    };
    fl_text_input_set_text(st.input, FL_S("init"));
    ac_focus(app, &st);
    ASSERT_TRUE(st.signal.focused && st.input_elem.found);

    // Tab with retain_focus_on_nav=false blurs on the very next callback and ignores text injected on that tick.
    fl_app_inject_key(app, FlKey_Tab, true);
    fl_app_tick(app, &st, autocomplete_frame);
    fl_app_inject_key(app, FlKey_Tab, false);
    fl_app_inject_text(app, FL_S("z"));
    fl_app_tick(app, &st, autocomplete_frame);
    EXPECT_TRUE(!st.signal.focused && fl_text_input_blurred(st.input));
    EXPECT_TRUE(fl_string_equals(fl_text_input_get_text(st.input), FL_S("init")));
    fl_app_tick(app, &st, autocomplete_frame);
    EXPECT_TRUE(!fl_text_input_blurred(st.input) && st.below_signal.focused);

    // Same-tick move INSIDE + press on a focused field keeps focus and preserves the Escape snapshot.
    fl_text_input_set_text(st.input, FL_S("orig"));
    ac_focus(app, &st);
    fl_app_inject_text(app, FL_S("1"));
    fl_app_inject_mouse_move(app, 380, 300);
    fl_app_tick(app, &st, autocomplete_frame);
    const i32 in_x = (i32)(st.input_elem.pos.x + 12.0f);
    const i32 in_y = (i32)(st.input_elem.pos.y + st.input_elem.size.y * 0.5f);
    fl_app_inject_mouse_move(app, in_x, in_y);
    fl_app_inject_mouse_button(app, FlMouseButton_Left, true);
    fl_app_tick(app, &st, autocomplete_frame);
    EXPECT_TRUE(ac_focused_steady(&st));
    fl_app_inject_mouse_button(app, FlMouseButton_Left, false);
    fl_app_tick(app, &st, autocomplete_frame);
    ac_tap_key(app, &st, FlKey_Escape);
    EXPECT_TRUE(fl_string_equals(fl_text_input_get_text(st.input), FL_S("orig")));

    // Same-tick move OUTSIDE + press while previously hovered blurs immediately and leaves the caret untouched.
    fl_text_input_set_text(st.input, FL_S("abcdef"));
    ac_focus(app, &st);
    fl_app_inject_mouse_move(app, in_x, in_y);
    fl_app_tick(app, &st, autocomplete_frame);
    fl_app_tick(app, &st, autocomplete_frame);
    EXPECT_EQ(6u, fl_text_input_cursor_byte_offset(st.input));
    fl_app_inject_mouse_move(app, 380, 300);
    fl_app_inject_mouse_button(app, FlMouseButton_Left, true);
    fl_app_tick(app, &st, autocomplete_frame);
    EXPECT_TRUE(!st.signal.focused && fl_text_input_blurred(st.input));
    EXPECT_EQ(6u, fl_text_input_cursor_byte_offset(st.input));

    fl_text_input_destroy(st.input);
    fl_text_input_destroy(st.below);
    fl_app_destroy(app);
}

UTEST(input, text_input_popup_overlay_padding_click_keeps_popup_and_focus) {
    FlApp* app = ac_start(FL_S("ac popup overlay"), 320);
    ASSERT_TRUE(app != nullptr);

    AutocompleteState st = {
        .input = fl_text_input_create(64),
        .attach_overlay = true,
        .in_popup = true,
        .popup_open = true,
    };
    ac_focus(app, &st);
    ASSERT_TRUE(st.signal.focused && st.input_elem.found && st.overlay_btn_elem.found);

    // Click blank padding near the bottom of the 200x80 anchored overlay, below both the 44px popup and button.
    const i32 pad_x = (i32)(st.input_elem.pos.x + 190.0f);
    const i32 pad_y = (i32)(st.input_elem.pos.y + st.input_elem.size.y + 72.0f);
    ASSERT_TRUE(pad_y > (i32)(st.overlay_btn_elem.pos.y + st.overlay_btn_elem.size.y) && pad_y > 64);
    ac_click(app, &st, pad_x, pad_y);
    EXPECT_TRUE(st.popup_open && !st.popup_was_closed && ac_focused_steady(&st));

    // Clicking outside both popup and overlay dismisses the popup.
    ac_click(app, &st, 380, 300);
    EXPECT_TRUE(!st.popup_open && st.popup_was_closed);

    fl_text_input_destroy(st.input);
    fl_app_destroy(app);
}

UTEST(input, text_input_popup_dismiss_fast_tap_does_not_click_background) {
    FlApp* app = ac_start(FL_S("ac popup fast tap"), 320);
    ASSERT_TRUE(app != nullptr);

    AutocompleteState st = {
        .input = fl_text_input_create(64),
        .in_popup = true,
        .popup_open = true,
        .show_bg_button = true,
    };
    ac_focus(app, &st);
    ASSERT_TRUE(st.popup_open && st.input_elem.found && st.bg_btn_elem.found);

    // Same-tick move from the open auto-close popup onto a background button + press and release
    // must dismiss the popup without delivering pressed or clicked to the background button.
    const i32 bg_x = (i32)(st.bg_btn_elem.pos.x + st.bg_btn_elem.size.x * 0.5f);
    const i32 bg_y = (i32)(st.bg_btn_elem.pos.y + st.bg_btn_elem.size.y * 0.5f);
    fl_app_inject_mouse_move(app, (i32)(st.input_elem.pos.x + 12.0f), (i32)(st.input_elem.pos.y + 12.0f));
    fl_app_tick(app, &st, autocomplete_frame);
    fl_app_inject_mouse_move(app, bg_x, bg_y);
    fl_app_inject_mouse_button(app, FlMouseButton_Left, true);
    fl_app_inject_mouse_button(app, FlMouseButton_Left, false);
    fl_app_tick(app, &st, autocomplete_frame);
    ASSERT_TRUE_CHECKS(TRUE_CHECK(!st.popup_open && st.popup_was_closed, "outside fast-tap dismisses popup"),
                       TRUE_CHECK(!st.bg_btn_signal.pressed && !st.bg_btn_signal.clicked,
                                  "dismissing fast-tap does not click background button"), );

    fl_text_input_destroy(st.input);
    fl_app_destroy(app);
}

UTEST(input, text_input_overlapping_passthrough_button_wins_press_exclusively) {
    FlApp* app = ac_start(FL_S("ac overlap"), 240);
    ASSERT_TRUE(app != nullptr);

    AutocompleteState st = {
        .input = fl_text_input_create(64),
        .attach_passthrough_cover = true,
    };
    fl_text_input_set_text(st.input, FL_S("abcdef"));
    for_count(f, 3) {
        fl_app_tick(app, &st, autocomplete_frame);
    }
    ASSERT_TRUE(st.input_elem.found && st.cover_btn_elem.found);
    EXPECT_EQ(6u, fl_text_input_cursor_byte_offset(st.input));

    // Clicking the overlapping button in a higher passthrough float clicks the button without focusing
    // the text input underneath or moving its caret.
    const i32 bx = (i32)(st.cover_btn_elem.pos.x + st.cover_btn_elem.size.x * 0.5f);
    const i32 by = (i32)(st.cover_btn_elem.pos.y + st.cover_btn_elem.size.y * 0.5f);
    ac_click(app, &st, bx, by);
    EXPECT_TRUE(st.cover_btn_signal.clicked && !st.signal.focused);
    EXPECT_EQ(6u, fl_text_input_cursor_byte_offset(st.input));

    // Same-tick move from the exposed part of the text field onto the higher passthrough button + press:
    // press/click routing must transfer exclusively to the button and never click or focus the field.
    const i32 exposed_x = (i32)(st.input_elem.pos.x + st.input_elem.size.x - 16.0f);
    ASSERT_TRUE(exposed_x > (i32)(st.cover_btn_elem.pos.x + st.cover_btn_elem.size.x));
    fl_app_inject_mouse_move(app, exposed_x, by);
    for_count(f, 3) {
        fl_app_tick(app, &st, autocomplete_frame);
    }
    ASSERT_TRUE(st.signal.hovered && !st.signal.focused);

    fl_app_inject_mouse_move(app, bx, by);
    fl_app_inject_mouse_button(app, FlMouseButton_Left, true);
    fl_app_tick(app, &st, autocomplete_frame);
    EXPECT_TRUE(!st.signal.focused && !st.signal.clicked);
    EXPECT_EQ(6u, fl_text_input_cursor_byte_offset(st.input));

    fl_app_inject_mouse_button(app, FlMouseButton_Left, false);
    fl_app_tick(app, &st, autocomplete_frame);
    EXPECT_TRUE(st.cover_btn_signal.clicked && !st.signal.focused && !st.signal.clicked);
    EXPECT_EQ(6u, fl_text_input_cursor_byte_offset(st.input));

    fl_app_tick(app, &st, autocomplete_frame);
    EXPECT_FALSE(st.signal.focused);

    fl_text_input_destroy(st.input);
    fl_app_destroy(app);
}

UTEST(input, text_input_one_tick_hover_move_fast_tap_clicks_only_winner) {
    FlApp* app = ac_start(FL_S("ac one tick move"), 240);
    ASSERT_TRUE(app != nullptr);

    AutocompleteState st = {
        .input = fl_text_input_create(64),
        .attach_passthrough_cover = true,
    };
    fl_text_input_set_text(st.input, FL_S("abcdef"));
    for_count(f, 3) {
        fl_app_tick(app, &st, autocomplete_frame);
    }
    ASSERT_TRUE(st.input_elem.found && st.cover_btn_elem.found);

    // Settle hover on the exposed field, move to the overlapping button for one tick (hot_id promotes
    // while stale state.hot remains on the field), then fast-tap (press + release in one tick).
    const i32 bx = (i32)(st.cover_btn_elem.pos.x + st.cover_btn_elem.size.x * 0.5f);
    const i32 by = (i32)(st.cover_btn_elem.pos.y + st.cover_btn_elem.size.y * 0.5f);
    const i32 exposed_x = (i32)(st.input_elem.pos.x + st.input_elem.size.x - 16.0f);
    fl_app_inject_mouse_move(app, exposed_x, by);
    for_count(f, 3) {
        fl_app_tick(app, &st, autocomplete_frame);
    }
    ASSERT_TRUE(st.signal.hovered && !st.signal.focused);

    fl_app_inject_mouse_move(app, bx, by);
    fl_app_tick(app, &st, autocomplete_frame);
    fl_app_inject_mouse_button(app, FlMouseButton_Left, true);
    fl_app_inject_mouse_button(app, FlMouseButton_Left, false);
    fl_app_tick(app, &st, autocomplete_frame);
    ASSERT_TRUE_CHECKS(
        TRUE_CHECK(st.cover_btn_signal.pressed && st.cover_btn_signal.clicked, "button wins one-tick-move fast-tap"),
        TRUE_CHECK(!st.signal.pressed && !st.signal.clicked && !st.signal.focused,
                   "previous hovered field does not also report pressed/clicked/focused"),
        TRUE_CHECK(fl_text_input_cursor_byte_offset(st.input) == 6u, "field caret stays at end"), );

    fl_text_input_destroy(st.input);
    fl_app_destroy(app);
}

typedef struct MultiWinField {
    FlUiCtx* ctx;
    FlString label;
    FlTextInputState* input;
    FlSignal signal;
    FlElementState elem;
    bool press;
    bool release;
} MultiWinField;

static void mw_run_window(MultiWinField* win, FlFontId font) {
    ui_make_current(win->ctx);
    ui_set_scale(1.0f, 1.0f);
    ui_set_display_resolution(400, 200);
    win->ctx->physical_keyboard_available = true;
    win->ctx->mouse_pressed_this_frame = win->press;
    win->ctx->mouse_released_this_frame = win->release;
    win->ctx->input_state.mouse.buttons[FlMouseButton_Left] = win->press;
    ui_update_begin(win->ctx);
    fl_font_set(font);
    ui_layout_area(.sizing = { sizing_grow(), sizing_grow() }) {
        win->signal = fl_text_input_show(win->label, win->input, .min_width = 240.0f);
        win->elem = fl_input_get_element_state((FlLayoutId) { .name = win->label, .id = 0 });
    }
    ui_update_end(win->ctx, 1.0f / 60.0f);
    win->ctx->mouse_pressed_this_frame = false;
    win->ctx->mouse_released_this_frame = false;
    win->press = false;
    win->release = false;
}

static void mw_tick_pair(MultiWinField* a, MultiWinField* b, FlFontId font) {
    ui_app_frame_begin(a->ctx);
    mw_run_window(a, font);
    mw_run_window(b, font);
    ui_app_frame_end(a->ctx);
}

UTEST(input, text_input_multi_window_press_preserves_focus_and_moves_caret) {
    FlUiCtx* ctx_a = render_fixture_get();
    ASSERT_TRUE(ctx_a != nullptr);

    FlArena* arena_b = arena_new();
    ASSERT_TRUE(arena_b != nullptr);
    FlUiCtx* ctx_b = ui_create(arena_b, ctx_a->shared);
    ASSERT_TRUE(ctx_b != nullptr);

    ui_make_current(ctx_a);
    const FlFontId font = fl_font_load(FL_S(FLOWI_TEST_DATA_DIR "/Roboto-Regular.ttf"), 16);
    fl_font_ensure_loaded();

    MultiWinField win_a = { .ctx = ctx_a, .label = FL_S("mw_ti_a"), .input = fl_text_input_create(64) };
    MultiWinField win_b = { .ctx = ctx_b, .label = FL_S("mw_ti_b"), .input = fl_text_input_create(64) };
    fl_text_input_set_text(win_a.input, FL_S("abcdef"));
    fl_text_input_set_text(win_b.input, FL_S("abcdef"));
    fl_text_input_request_focus(win_a.input, false);
    fl_text_input_request_focus(win_b.input, false);

    for_count(f, 3) {
        mw_tick_pair(&win_a, &win_b, font);
    }
    ASSERT_TRUE_CHECKS(
        TRUE_CHECK(win_a.signal.focused && win_a.elem.found, "window A field focused and laid out"),
        TRUE_CHECK(win_b.signal.focused && win_b.elem.found, "window B field focused and laid out"),
        TRUE_CHECK(ctx_a->last_hit_test_pass != ctx_b->last_hit_test_pass, "windows track distinct hit-test passes"),
        TRUE_CHECK(fl_text_input_cursor_byte_offset(win_a.input) == 6u
                       && fl_text_input_cursor_byte_offset(win_b.input) == 6u,
                   "both carets start at end"), );

    // Press near left edge of A's field while B also runs each tick: A's pass filter must match A, not B.
    ctx_a->input_state.mouse.x = win_a.elem.pos.x + 2.0f;
    ctx_a->input_state.mouse.y = win_a.elem.pos.y + win_a.elem.size.y * 0.5f;
    win_a.press = true;
    mw_tick_pair(&win_a, &win_b, font);
    EXPECT_TRUE(win_a.signal.focused && !fl_text_input_blurred(win_a.input));
    EXPECT_EQ(0u, fl_text_input_cursor_byte_offset(win_a.input));

    // Release A and press near left edge of B's field: B's pass filter must match B, not A's newer pass.
    ctx_b->input_state.mouse.x = win_b.elem.pos.x + 2.0f;
    ctx_b->input_state.mouse.y = win_b.elem.pos.y + win_b.elem.size.y * 0.5f;
    win_a.release = true;
    win_b.press = true;
    mw_tick_pair(&win_a, &win_b, font);
    EXPECT_TRUE(win_b.signal.focused && !fl_text_input_blurred(win_b.input));
    EXPECT_EQ(0u, fl_text_input_cursor_byte_offset(win_b.input));

    win_b.release = true;
    mw_tick_pair(&win_a, &win_b, font);

    fl_text_input_destroy(win_a.input);
    fl_text_input_destroy(win_b.input);
    ui_destroy(ctx_b);
    fl_arena_destroy(arena_b);
    ui_make_current(ctx_a);
}
