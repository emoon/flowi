// UI virtual keyboard tests

#include "widgets/common.h"
#include <ui/ui_virtual_keyboard_grid.h>
#include <math.h>

// The virtual keyboard lives across many frames while the caller's title and allowed_chars storage may not, so
// ui_virtual_keyboard_create copies the caller's strings into its own arena, which is rewound for each cycle.

UTEST(virtual_keyboard, create_owns_strings_and_does_not_leak) {
    FlArena* arena = arena_new();
    ASSERT_TRUE(arena != nullptr);

    // Caller strings that are not static, in mutable stack buffers.
    char title_buf[] = "Enter name";
    char chars_buf[] = "abc";
    VirtualKeyboardConfig config = { .max_length = 0,
                                     .allowed_chars = string_from_cstr_len(chars_buf, sizeof(chars_buf) - 1),
                                     .title = string_from_cstr_len(title_buf, sizeof(title_buf) - 1),
                                     .initial_text = string_empty(),
                                     .show_character_count = false,
                                     .initial_page = VK_PAGE_LOWERCASE };

    VirtualKeyboard* vk = ui_virtual_keyboard_create(arena, config);
    // The strings are copies and do not point at the caller's buffers.
    ASSERT_TRUE(vk->config.title.data != title_buf);
    ASSERT_TRUE(vk->config.allowed_chars.data != chars_buf);
    ASSERT_EQ((u64)vk->config.title.length, (u64)(sizeof(title_buf) - 1));
    ASSERT_EQ((u64)vk->config.allowed_chars.length, (u64)(sizeof(chars_buf) - 1));

    // Overwrite the caller's buffers. The keyboard's copies are unaffected.
    memory_set(title_buf, sizeof(title_buf), 'X', sizeof(title_buf));
    memory_set(chars_buf, sizeof(chars_buf), 'X', sizeof(chars_buf));
    ASSERT_EQ(memory_compare(vk->config.title.data, "Enter name", 10), 0);
    ASSERT_EQ(memory_compare(vk->config.allowed_chars.data, "abc", 3), 0);

    // Static (FL_S("...")) strings are already stable storage, so fl_string_copy returns them unchanged without
    // allocating.
    VirtualKeyboardConfig static_cfg = config;
    static_cfg.title = FL_S("Static title");
    VirtualKeyboard* vk_static = ui_virtual_keyboard_create(arena, static_cfg);
    ASSERT_TRUE(vk_static->config.title.data == FL_S("Static title").data);

    // With a rewind before each create, as the focus-gain path does, the arena position after N cycles equals the
    // position after a single create.
    fl_arena_rewind(arena);
    ui_virtual_keyboard_create(arena, config);
    void* pos_after_one = fl_arena_current_pos(arena);
    for (int i = 0; i < 50; ++i) {
        fl_arena_rewind(arena);
        ui_virtual_keyboard_create(arena, config);
    }
    ASSERT_TRUE(fl_arena_current_pos(arena) == pos_after_one);

    fl_arena_destroy(arena);
}

typedef struct VkFocusRig {
    FlUiCtx* ctx;
    FlTextInputState state;
    u32 input_clay_id;
} VkFocusRig;

static void vk_focus_input_frame(VkFocusRig* rig) {
    rig->ctx->mouse_pressed_this_frame = false;
    rig->ctx->mouse_released_this_frame = false;
    ui_update_begin(rig->ctx);
    ui_layout_area(.sizing = { sizing_grow(), sizing_grow() }) {
        fl_text_input_show_impl(FL_S("vk_focus_input"), &rig->state, (FlTextInputConfig) { 0 });
    }
    ui_update_end(rig->ctx, 1.0f / 60.0f);
}

// Focus takes effect one frame after focused_id is set (item->state.focused is written from focused_id in the
// command pass), and focus_gained needs an unfocused frame before it, so a short bounded loop gets there.
static void vk_focus_until_keyboard_spawns(VkFocusRig* rig) {
    rig->ctx->focused_id = rig->input_clay_id;
    for (int i = 0; i < 8 && rig->ctx->active_virtual_keyboard == nullptr; i++) {
        vk_focus_input_frame(rig);
    }
}

// Blurs until the input reports unfocused.
static void vk_blur_until_unfocused(VkFocusRig* rig) {
    rig->ctx->focused_id = 0;
    for (int i = 0; i < 8 && rig->state.was_focused_last_frame; i++) {
        vk_focus_input_frame(rig);
    }
}

static bool pointer_within(const void* ptr, const void* low, const void* high) {
    return (const u8*)ptr >= (const u8*)low && (const u8*)ptr < (const u8*)high;
}

// Runs a real fl_text_input_show_impl through the focus-gain path and checks that the keyboard is allocated from
// ctx->vk_arena and not the persistent arena, and that repeated focus-gain cycles do not grow it.
UTEST(virtual_keyboard, focus_gain_uses_vk_arena_and_does_not_grow) {
    FlUiCtx* ctx = render_fixture_get();
    ASSERT_TRUE_MSG(ctx != nullptr, "render fixture creation failed");
    ASSERT_TRUE_MSG(ctx->vk_arena != nullptr, "ui_create wired ctx->vk_arena");

    ctx->layout_width = 1920.0f;
    ctx->layout_height = 1080.0f;
    ui_set_scale(1.0f, 1.0f);

    // With no physical keyboard, a text input that gains focus opens the virtual keyboard.
    ctx->physical_keyboard_available = false;
    ctx->active_virtual_keyboard = nullptr;
    ctx->vk_target_text_input = nullptr;

    VkFocusRig rig
        = { .ctx = ctx, .input_clay_id = fl_input_hashed_id((FlLayoutId) { .name = FL_S("vk_focus_input"), .id = 0 }) };

    vk_focus_until_keyboard_spawns(&rig);
    ASSERT_TRUE_MSG(ctx->active_virtual_keyboard != nullptr, "focus-gain with no physical keyboard spawns a VK");

    // The keyboard is in vk_arena and not the persistent arena.
    ASSERT_TRUE_MSG(
        pointer_within(ctx->active_virtual_keyboard, ctx->vk_arena->ptr, fl_arena_current_pos(ctx->vk_arena)),
        "VK allocated from ctx->vk_arena, not ctx->persistant");

    void* pos_cycle1 = fl_arena_current_pos(ctx->vk_arena);

    // Dismiss and run a second full focus-gain cycle. The fl_arena_rewind per cycle keeps the growth at zero.
    ctx->active_virtual_keyboard = nullptr;
    ctx->vk_target_text_input = nullptr;
    vk_blur_until_unfocused(&rig);
    vk_focus_until_keyboard_spawns(&rig);
    ASSERT_TRUE_MSG(ctx->active_virtual_keyboard != nullptr, "second focus-gain re-spawns a VK");
    ASSERT_TRUE_MSG(fl_arena_current_pos(ctx->vk_arena) == pos_cycle1, "vk_arena does not grow across focus cycles");
    ui_virtual_keyboard_detach_target(ctx, &rig.state);
}

// A keyboard that closed itself is retired by ui_virtual_keyboard_finish_if_inactive (called from ui_update_end).
// A submit commits its buffer to the target input and a cancel discards it. Both clear the two context slots.

UTEST(virtual_keyboard, close_out_commits_on_submit_and_discards_on_cancel) {
    FlUiCtx* ctx = render_fixture_get();
    ASSERT_TRUE_MSG(ctx != nullptr, "render fixture creation failed");

    ctx->layout_width = 1920.0f;
    ctx->layout_height = 1080.0f;
    ui_set_scale(1.0f, 1.0f);
    const float dt = 1.0f / 60.0f;

    ctx->physical_keyboard_available = false;
    ctx->active_virtual_keyboard = nullptr;
    ctx->vk_target_text_input = nullptr;

    FlTextInputState state = { 0 };
    const u32 ti_clay = fl_input_hashed_id((FlLayoutId) { .name = FL_S("vk_closeout_input"), .id = 0 });

#define VK_TI_FRAME()                                                                              \
    do {                                                                                           \
        ctx->mouse_pressed_this_frame = false;                                                     \
        ctx->mouse_released_this_frame = false;                                                    \
        ui_update_begin(ctx);                                                                      \
        ui_layout_area(.sizing = { sizing_grow(), sizing_grow() }) {                               \
            fl_text_input_show_impl(FL_S("vk_closeout_input"), &state, (FlTextInputConfig) { 0 }); \
        }                                                                                          \
        ui_update_end(ctx, dt);                                                                    \
    } while (0)

    // Submit: the keyboard's buffer is written to the target input.
    ctx->focused_id = ti_clay;
    for (int i = 0; i < 8 && ctx->active_virtual_keyboard == nullptr; i++) {
        VK_TI_FRAME();
    }
    ASSERT_TRUE_MSG(ctx->active_virtual_keyboard != nullptr, "focus-gain spawns a VK to close out");

    VirtualKeyboard* vk = ctx->active_virtual_keyboard;
    ASSERT_TRUE_MSG(vk->buffer_capacity >= 6, "VK buffer holds the test string");
    memcpy(vk->buffer, "hello", 5);
    vk->buffer_length = 5;
    vk->submitted = true;
    vk->cancelled = false;
    vk->active = false; // the keyboard closed itself this frame

    VK_TI_FRAME();

    FlString committed = fl_text_input_get_text(&state);
    ASSERT_EQ_MSG(5u, (u32)committed.length, "submitted text length reaches the input");
    ASSERT_TRUE_MSG(memcmp(committed.data, "hello", 5) == 0, "submitted text content reaches the input");
    ASSERT_TRUE_MSG(ctx->active_virtual_keyboard == nullptr, "submit clears active_virtual_keyboard");
    ASSERT_TRUE_MSG(ctx->vk_target_text_input == nullptr, "submit clears vk_target_text_input");

    // Cancel: the input keeps the text the submit above committed.
    ctx->focused_id = 0;
    for (int i = 0; i < 8 && state.was_focused_last_frame; i++) {
        VK_TI_FRAME();
    }
    ctx->focused_id = ti_clay;
    for (int i = 0; i < 8 && ctx->active_virtual_keyboard == nullptr; i++) {
        VK_TI_FRAME();
    }
    ASSERT_TRUE_MSG(ctx->active_virtual_keyboard != nullptr, "second focus-gain re-spawns a VK");

    vk = ctx->active_virtual_keyboard;
    memcpy(vk->buffer, "DISCARD", 7);
    vk->buffer_length = 7;
    vk->submitted = false;
    vk->cancelled = true;
    vk->active = false;

    VK_TI_FRAME();

    FlString after_cancel = fl_text_input_get_text(&state);
    ASSERT_EQ_MSG(5u, (u32)after_cancel.length, "cancel leaves the input text untouched");
    ASSERT_TRUE_MSG(memcmp(after_cancel.data, "hello", 5) == 0, "cancel discards the keyboard buffer");
    ASSERT_TRUE_MSG(ctx->active_virtual_keyboard == nullptr, "cancel clears active_virtual_keyboard");
    ASSERT_TRUE_MSG(ctx->vk_target_text_input == nullptr, "cancel clears vk_target_text_input");

#undef VK_TI_FRAME
}

static bool is_matching_text_cmd(const UiRenderCommand* cmd, const char* text, size_t length) {
    if (cmd->type != UiRenderCmd_Text || cmd->text.length != length) {
        return false;
    }
    return memory_compare(cmd->text.data, text, length) == 0;
}

static bool vk_has_text_run(const char* text) {
    const size_t length = strlen(text);
    const int n = ui_get_render_command_count();
    for_count(i, n) {
        UiRenderCommand cmd;
        if (ui_get_render_command(i, &cmd) && is_matching_text_cmd(&cmd, text, length)) {
            return true;
        }
    }
    return false;
}

static void vk_open_for_input(FlUiCtx* ctx, FlString name, FlTextInputState* state, FlTextInputConfig cfg) {
    ctx->focused_id = fl_input_hashed_id((FlLayoutId) { .name = name, .id = 0 });
    for (int i = 0; i < 8 && ctx->active_virtual_keyboard == nullptr; i++) {
        ctx->mouse_pressed_this_frame = false;
        ctx->mouse_released_this_frame = false;
        ui_update_begin(ctx);
        ui_layout_area(.sizing = { sizing_grow(), sizing_grow() }) {
            fl_text_input_show_impl(name, state, cfg);
        }
        arena_scratch_auto(churn);
        char* noise = arena_alloc_array(churn.arena, char, 128);
        memory_set(noise, 128, 'Z', 128);
        ui_update_end(ctx, 1.0f / 60.0f);
    }
}

static void vk_press_confirm(FlUiCtx* ctx, VirtualKeyboard* vk, int times) {
    ctx->input_state.keyboard.keys_pressed[FlKey_Enter] = true;
    ui_actions_update(ctx);
    for_count(i, times) {
        ui_virtual_keyboard_update(vk, ctx);
    }
    ctx->input_state.keyboard.keys_pressed[FlKey_Enter] = false;
    ui_actions_update(ctx);
}

UTEST(virtual_keyboard, destroying_target_text_input_detaches_active_keyboard) {
    FlUiCtx* ctx = render_fixture_get();
    ASSERT_TRUE_MSG(ctx != nullptr, "render fixture creation failed");

    ctx->layout_width = 1920.0f;
    ctx->layout_height = 1080.0f;
    ui_set_scale(1.0f, 1.0f);
    ctx->physical_keyboard_available = false;
    ctx->active_virtual_keyboard = nullptr;
    ctx->vk_target_text_input = nullptr;

    FlTextInputState* state = fl_text_input_create(64);
    ASSERT_TRUE(state != nullptr);
    vk_open_for_input(ctx, FL_S("vk_detach_input"), state, (FlTextInputConfig) { 0 });
    ASSERT_TRUE_CHECKS(TRUE_CHECK(ctx->active_virtual_keyboard != nullptr, "VK opened for target TextInput"),
                       TRUE_CHECK(ctx->vk_target_text_input == state, "VK targets the created TextInput"), );

    VirtualKeyboard* vk = ctx->active_virtual_keyboard;
    fl_text_input_destroy(state);

    ASSERT_TRUE_CHECKS(
        TRUE_CHECK(ctx->active_virtual_keyboard == nullptr, "destroying target clears active_virtual_keyboard"),
        TRUE_CHECK(ctx->vk_target_text_input == nullptr, "destroying target clears vk_target_text_input"),
        TRUE_CHECK(!vk->active && !vk->submitted, "detached VK is inactive and not submitted"), );

    // Ending a subsequent frame must not dereference the destroyed TextInput.
    ui_update_begin(ctx);
    ui_layout_area(.sizing = { sizing_grow(), sizing_grow() }) {}
    ui_update_end(ctx, 1.0f / 60.0f);
}

UTEST(virtual_keyboard, cross_context_reattach_and_destroy_detaches_cleanly) {
    FlUiCtx* ctx = render_fixture_get();
    ASSERT_TRUE_MSG(ctx != nullptr, "render fixture creation failed");
    ctx->layout_width = 1920.0f;
    ctx->layout_height = 1080.0f;
    ui_set_scale(1.0f, 1.0f);
    ctx->physical_keyboard_available = false;
    ctx->active_virtual_keyboard = nullptr;
    ctx->vk_target_text_input = nullptr;

    FlTextInputState* cross = fl_text_input_create(64);
    ASSERT_TRUE(cross != nullptr);
    vk_open_for_input(ctx, FL_S("vk_cross_ctx_input"), cross, (FlTextInputConfig) { 0 });
    ASSERT_TRUE_MSG(ctx->active_virtual_keyboard != nullptr, "VK opened on primary context");

    FlArena* other_arena = arena_new();
    ASSERT_TRUE(other_arena != nullptr);
    FlUiCtx* other = ui_create(other_arena, ctx->shared);
    ASSERT_TRUE(other != nullptr);
    other->layout_width = 1920.0f;
    other->layout_height = 1080.0f;
    other->physical_keyboard_available = false;
    ui_make_current(other);
    ui_set_scale(1.0f, 1.0f);

    // Focusing the same field in a second context detaches the first context's VK before attaching the second.
    cross->was_focused_last_frame = false;
    vk_open_for_input(other, FL_S("vk_cross_ctx_input"), cross, (FlTextInputConfig) { 0 });
    ASSERT_TRUE_CHECKS(TRUE_CHECK(other->active_virtual_keyboard != nullptr, "second context opens VK for same field"),
                       TRUE_CHECK(ctx->active_virtual_keyboard == nullptr, "reattach detaches first context VK"),
                       TRUE_CHECK(ctx->vk_target_text_input == nullptr, "reattach clears first vk_target"), );

    // Destroying the field while the first context is current detaches the second context's VK.
    ui_make_current(ctx);
    fl_text_input_destroy(cross);
    ASSERT_TRUE_CHECKS(
        TRUE_CHECK(other->active_virtual_keyboard == nullptr, "cross-context destroy detaches second context VK"),
        TRUE_CHECK(other->vk_target_text_input == nullptr,
                   "cross-context destroy clears second vk_target_text_input"), );

    ui_destroy(other);
    fl_arena_destroy(other_arena);
}

UTEST(virtual_keyboard, password_mode_and_status_lines_survive_frame_layout) {
    FlUiCtx* ctx = render_fixture_get();
    ASSERT_TRUE_MSG(ctx != nullptr, "render fixture creation failed");

    ctx->layout_width = 1920.0f;
    ctx->layout_height = 1080.0f;
    ui_set_scale(1.0f, 1.0f);
    ctx->physical_keyboard_available = false;
    ctx->active_virtual_keyboard = nullptr;
    ctx->vk_target_text_input = nullptr;

    FlTextInputState state = { 0 };
    ui_text_input_init(&state, ctx->persistant);
    ui_text_input_set_text(&state, FL_S("a\xC3\xA9"
                                        "b"));
    vk_open_for_input(ctx, FL_S("vk_pwd_input"), &state,
                      (FlTextInputConfig) { .max_length = 8, .password_mode = true });

    ASSERT_TRUE_CHECKS(
        TRUE_CHECK(ctx->active_virtual_keyboard != nullptr, "VK spawned in password_mode"),
        TRUE_CHECK(vk_has_text_run("\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2"), "VK renders masked bullets"),
        TRUE_CHECK(!vk_has_text_run("a\xC3\xA9"
                                    "b"),
                   "VK does not render cleartext in password_mode"),
        TRUE_CHECK(vk_has_text_run("3/8"), "VK character counter uses UTF-8 codepoints and survives scratch rewind"),
        TRUE_CHECK(vk_has_text_run("Page: abc (LB/RB to switch)"), "VK page status survives scratch rewind"), );

    // Enabling password_mode while a VK is already open masks the VK text on the next render.
    ctx->active_virtual_keyboard->config.password_mode = false;
    ui_update_begin(ctx);
    ui_layout_area(.sizing = { sizing_grow(), sizing_grow() }) {
        fl_text_input_show_impl(FL_S("vk_pwd_input"), &state,
                                (FlTextInputConfig) { .max_length = 8, .password_mode = true });
    }
    ui_update_end(ctx, 1.0f / 60.0f);
    ASSERT_TRUE_MSG(vk_has_text_run("\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2"),
                    "enabling password_mode updates already-open VK");

    ui_virtual_keyboard_detach_target(ctx, &state);
}

UTEST(virtual_keyboard, utf8_max_length_and_backspace_operate_on_codepoints) {
    FlArena* arena = arena_new();
    ASSERT_TRUE(arena != nullptr);

    VirtualKeyboardConfig config = { .max_length = 2,
                                     .allowed_chars = string_empty(),
                                     .title = FL_S("UTF-8"),
                                     .initial_text = FL_S("a\xC3\xA9\xC3\xA9"),
                                     .show_character_count = true,
                                     .initial_page = VK_PAGE_LOWERCASE };
    VirtualKeyboard* vk = ui_virtual_keyboard_create(arena, config);
    ASSERT_TRUE_CHECKS(TRUE_CHECK(vk->buffer_length == 3u, "initial_text truncates to 2 UTF-8 codepoints (3 bytes)"),
                       TRUE_CHECK(memory_compare(vk->buffer, "a\xC3\xA9", 3) == 0, "truncated prefix matches"), );

    // Move cursor to VK_KEY_BACKSPACE (row 4, col 3) and press confirm.
    FlUiCtx* ctx = render_fixture_get();
    ASSERT_TRUE(ctx != nullptr);
    vk->cursor_x = 3;
    vk->cursor_y = 4;
    ASSERT_EQ(vk_key_under_cursor(vk), VK_KEY_BACKSPACE);
    vk_press_confirm(ctx, vk, 1);

    ASSERT_TRUE_CHECKS(
        TRUE_CHECK(vk->buffer_length == 1u, "VK backspace removes full 2-byte UTF-8 codepoint"),
        TRUE_CHECK(vk->buffer[0] == 'a' && vk->buffer[1] == '\0', "remaining buffer is NUL-terminated 'a'"), );

    // Insert '1' (cursor at (0, 0)): brings codepoint count to 2 (at max_length), next insert is rejected.
    vk->cursor_x = 0;
    vk->cursor_y = 0;
    vk_press_confirm(ctx, vk, 2);
    ASSERT_TRUE_CHECKS(TRUE_CHECK(vk->buffer_length == 2u, "VK enforces max_length by UTF-8 codepoints"),
                       TRUE_CHECK(memory_compare(vk->buffer, "a1", 2) == 0, "inserted char matches"), );

    // An isolated UTF-8 continuation byte is deleted as one replacement unit without erasing the valid char before it.
    vk->buffer[0] = 'a';
    vk->buffer[1] = (char)0x80;
    vk->buffer[2] = '\0';
    vk->buffer_length = 2;
    vk->cursor_x = 3;
    vk->cursor_y = 4;
    vk_press_confirm(ctx, vk, 1);
    ASSERT_TRUE_CHECKS(TRUE_CHECK(vk->buffer_length == 1u, "VK backspace removes only isolated continuation byte"),
                       TRUE_CHECK(vk->buffer[0] == 'a', "valid char before continuation byte is preserved"), );

    fl_arena_destroy(arena);
}

static void vk_pad_frame(FlUiCtx* ctx, FlTextInputState* state) {
    ui_input_update(ctx, 1.0f / 60.0f);
    ui_update_begin(ctx);
    ui_layout_area(.sizing = { sizing_grow(), sizing_grow() }, .direction = LayoutDirection_TopToBottom) {
        fl_button(FL_S("vk_sibling_btn"));
        fl_text_input_show_impl(FL_S("vk_pad_input"), state, (FlTextInputConfig) { 0 });
    }
    ui_update_end(ctx, 1.0f / 60.0f);
}

static void vk_tap_gamepad_button(FlUiCtx* ctx, FlTextInputState* state, FlGamepadButton btn) {
    ctx->input_state.gamepads[0].buttons[btn] = true;
    ctx->input_state.gamepads[0].buttons_pressed[btn] = true;
    vk_pad_frame(ctx, state);
    ctx->input_state.gamepads[0].buttons[btn] = false;
    ctx->input_state.gamepads[0].buttons_released[btn] = true;
    vk_pad_frame(ctx, state);
}

// LB/RB (Nav_Prev/Nav_Next) switch virtual keyboard pages without moving background focus away from the target
// text input, and Tab navigation resumes once the virtual keyboard closes.
UTEST(virtual_keyboard, shoulder_buttons_switch_pages_without_moving_background_focus) {
    FlUiCtx* ctx = render_fixture_get();
    ASSERT_TRUE_MSG(ctx != nullptr, "render fixture creation failed");

    ctx->layout_width = 1920.0f;
    ctx->layout_height = 1080.0f;
    ui_set_scale(1.0f, 1.0f);
    ctx->physical_keyboard_available = false;
    ctx->active_virtual_keyboard = nullptr;
    ctx->vk_target_text_input = nullptr;
    ctx->input_state.gamepads[0].connected = true;

    FlTextInputState state = { 0 };
    const u32 input_id = fl_input_hashed_id((FlLayoutId) { .name = FL_S("vk_pad_input"), .id = 0 });
    const u32 sibling_id = fl_input_hashed_id((FlLayoutId) { .name = FL_S("vk_sibling_btn"), .id = 0 });

    ctx->focused_id = input_id;
    for_count(i, 8) {
        if (ctx->active_virtual_keyboard != nullptr) {
            break;
        }
        vk_pad_frame(ctx, &state);
    }
    ASSERT_TRUE_MSG(ctx->active_virtual_keyboard != nullptr, "focusing input spawns virtual keyboard");
    ASSERT_TRUE_CHECKS(
        TRUE_CHECK(ctx->active_virtual_keyboard->current_page == VK_PAGE_LOWERCASE, "VK starts on lowercase page"),
        TRUE_CHECK(ctx->focused_id == input_id, "input holds focus"), );

    // RB advances page LOWERCASE -> UPPERCASE -> NUMBERS without moving background focus.
    vk_tap_gamepad_button(ctx, &state, FlGamepadButton_Right_Bumper);
    ASSERT_TRUE_MSG(ctx->active_virtual_keyboard != nullptr, "VK stays active after first RB");
    const VirtualKeyboardPage after_rb1 = ctx->active_virtual_keyboard->current_page;
    const u32 focus_after_rb1 = ctx->focused_id;
    vk_tap_gamepad_button(ctx, &state, FlGamepadButton_Right_Bumper);
    ASSERT_TRUE_MSG(ctx->active_virtual_keyboard != nullptr, "VK stays active after second RB");
    const VirtualKeyboardPage after_rb2 = ctx->active_virtual_keyboard->current_page;
    const u32 focus_after_rb2 = ctx->focused_id;
    ASSERT_TRUE_CHECKS(TRUE_CHECK(after_rb1 == VK_PAGE_UPPERCASE, "RB switches LOWERCASE -> UPPERCASE"),
                       TRUE_CHECK(focus_after_rb1 == input_id, "RB does not move background focus"),
                       TRUE_CHECK(after_rb2 == VK_PAGE_NUMBERS, "second RB switches UPPERCASE -> NUMBERS"),
                       TRUE_CHECK(focus_after_rb2 == input_id, "second RB keeps focus on target input"), );

    // LB reverses NUMBERS -> UPPERCASE -> LOWERCASE -> SYMBOLS (wraps) while keeping focus on target input.
    vk_tap_gamepad_button(ctx, &state, FlGamepadButton_Left_Bumper);
    ASSERT_TRUE_MSG(ctx->active_virtual_keyboard != nullptr, "VK stays active after first LB");
    const VirtualKeyboardPage after_lb1 = ctx->active_virtual_keyboard->current_page;
    vk_tap_gamepad_button(ctx, &state, FlGamepadButton_Left_Bumper);
    vk_tap_gamepad_button(ctx, &state, FlGamepadButton_Left_Bumper);
    ASSERT_TRUE_MSG(ctx->active_virtual_keyboard != nullptr, "VK stays active after LB wrap");
    const VirtualKeyboardPage after_lb_wrap = ctx->active_virtual_keyboard->current_page;
    ASSERT_TRUE_CHECKS(TRUE_CHECK(after_lb1 == VK_PAGE_UPPERCASE, "LB switches NUMBERS -> UPPERCASE"),
                       TRUE_CHECK(after_lb_wrap == VK_PAGE_SYMBOLS, "LB wraps LOWERCASE -> SYMBOLS"),
                       TRUE_CHECK(ctx->focused_id == input_id, "LB keeps focus on target input"), );

    // Once the VK is detached, RB resumes moving focus to the sibling widget.
    ui_virtual_keyboard_detach_target(ctx, &state);
    vk_tap_gamepad_button(ctx, &state, FlGamepadButton_Right_Bumper);
    ASSERT_EQ_MSG((unsigned)ctx->focused_id, (unsigned)sibling_id,
                  "RB moves focus to sibling once virtual keyboard closes");

    ctx->input_state.gamepads[0].connected = false;
    ctx->physical_keyboard_available = true;
}
