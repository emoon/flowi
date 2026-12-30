#include "ui_text_input.h"
#include <core/arena.h>
#include <core/core.h>
#include <core/utf8.h>
#include <flowi/ui/text_input.h>
#include <platform/clipboard.h>
#include <core/sprintf.h>
#include "external/clay/clay.h"
#include "input_actions.h"
#include "scroll_core.h"
#include <ui/ui_theme.h>
#include <ui/ui_types.h>
#include "ui.h"
#include "ui_popup.h"
#include "ui_private.h"
#include "ui_text_buffer.h"
#include "ui_text_edit.h"
#include "ui_tokens.h"
#include "ui_variant_helpers.h"
#include "ui_virtual_keyboard.h"
#include "ui_widget_internal.h"
#include <math.h>

// Authored lengths of the field's chrome.
static const float s_widget_height = (float)FlWidgetHeight_SM;
static const float s_border_width = (float)FlBorderWidth_Medium;
static const float s_inner_padding = (float)FlSpacing_SM;

// One text input for the duration of a frame.
typedef struct TextField {
    FlTextInputState* state;
    FlUiCtx* ctx;
    const FlTextInputConfig* cfg;
} TextField;

// Insert the frame's typed characters that the config accepts, respecting selection replacement and UTF-8 boundaries.
static bool insert_typed(const TextField* f) {
    return ui_text_input_paste(f->state, f->cfg, f->ctx->text_input_this_frame);
}

typedef enum NavDir {
    NavDir_None,
    NavDir_Left,
    NavDir_Right,
} NavDir;

// An action that feeds one key to the editor.
typedef struct KeyBinding {
    FlAction action;
    u32 key;
    // Fires on software repeat while held, not only on the press.
    bool repeats;
    // Changes the text. The other keys move the cursor, and extend the selection while shift is held.
    bool edits;
    // The arrow keys also drive widget navigation; a move takes that direction for itself so focus stays put.
    NavDir nav;
} KeyBinding;

static const KeyBinding s_key_bindings[] = {
    { FlAction_Text_Move_Left, STB_TEXTEDIT_K_LEFT, .repeats = true, .nav = NavDir_Left },
    { FlAction_Text_Move_Right, STB_TEXTEDIT_K_RIGHT, .repeats = true, .nav = NavDir_Right },
    { FlAction_Text_Move_Word_Left, STB_TEXTEDIT_K_WORDLEFT, .repeats = true, .nav = NavDir_Left },
    { FlAction_Text_Move_Word_Right, STB_TEXTEDIT_K_WORDRIGHT, .repeats = true, .nav = NavDir_Right },
    { FlAction_Text_Home, STB_TEXTEDIT_K_LINESTART },
    { FlAction_Text_End, STB_TEXTEDIT_K_LINEEND },
    { FlAction_Text_Backspace, STB_TEXTEDIT_K_BACKSPACE, .repeats = true, .edits = true },
    { FlAction_Text_Delete, STB_TEXTEDIT_K_DELETE, .repeats = true, .edits = true },
    { FlAction_Text_Undo, STB_TEXTEDIT_K_UNDO, .edits = true },
    { FlAction_Text_Redo, STB_TEXTEDIT_K_REDO, .edits = true },
};

static bool binding_fired(FlUiCtx* ctx, const KeyBinding* binding) {
    return binding->repeats ? ui_action_pressed_or_repeated(ctx, binding->action)
                            : ui_action_pressed(ctx, binding->action);
}

static void consume_nav(FlUiCtx* ctx, NavDir dir) {
    if (dir == NavDir_Left) {
        ctx->nav_frame.nav_left = false;
    } else if (dir == NavDir_Right) {
        ctx->nav_frame.nav_right = false;
    }
}

// Run the cursor and editing keys that fired this frame. Returns true when one of them changes the text.
static bool apply_key_bindings(FlTextInputState* state, FlUiCtx* ctx) {
    const bool shift = (ctx->input_state.keyboard.modifiers & FlKeyModifier_Shift) != 0;
    const u32 shift_flag = shift ? STB_TEXTEDIT_K_SHIFT : 0;
    bool changed = false;

    for_count(i, sizeof_array(s_key_bindings)) {
        const KeyBinding* binding = &s_key_bindings[i];
        if (!binding_fired(ctx, binding)) {
            continue;
        }
        const bool edited = ui_text_edit_key(state, binding->edits ? binding->key : binding->key | shift_flag);
        consume_nav(ctx, binding->nav);
        changed |= edited;
    }
    return changed;
}

// Put the selection on the clipboard. Returns false when nothing is selected.
static bool copy_selection(const FlTextInputState* state) {
    const FlString selected = ui_text_edit_selection(state);
    if (selected.length == 0) {
        return false;
    }
    backend_set_clipboard_text(selected);
    return true;
}

// Select all, copy, cut and paste. Returns true when the text changes.
static bool apply_clipboard_actions(const TextField* f) {
    FlTextInputState* state = f->state;
    FlUiCtx* ctx = f->ctx;
    bool changed = false;

    if (ui_action_pressed(ctx, FlAction_Text_Select_All)) {
        ui_text_edit_select_all(state);
    }
    if (ui_action_pressed(ctx, FlAction_Text_Copy)) {
        copy_selection(state);
    }
    if (ui_action_pressed(ctx, FlAction_Text_Cut) && copy_selection(state)) {
        ui_text_edit_cut(state);
        changed = true;
    }
    if (ui_action_pressed(ctx, FlAction_Text_Paste)) {
        const FlString clipboard_text = backend_get_clipboard_text(ctx->render_frame_allocator);
        changed |= ui_text_input_paste(state, f->cfg, clipboard_text);
    }
    return changed;
}

static void handle_keyboard(const TextField* f, FlSignal* signal) {
    const bool typed = insert_typed(f);
    const bool keyed = apply_key_bindings(f->state, f->ctx);
    const bool clipped = apply_clipboard_actions(f);

    signal->text_changed = typed || keyed || clipped;
    signal->submitted = fl_input_key_pressed(FlKey_Enter) || fl_input_key_pressed(FlKey_Kp_Enter);
    signal->cancelled = ui_action_pressed(f->ctx, FlAction_Cancel);
}

// Distance from the start of the displayed text to the cursor, in screen px.
static float cursor_offset(const TextField* f, FlString display) {
    const int clamped = clamp(STB_STATE(f->state)->cursor, 0, (int)f->state->buffer_length);
    if (clamped == 0 || display.length == 0) {
        return 0.0f;
    }
    const FlString raw_before = { .data = f->state->buffer, .length = (u64)clamped, .is_static = 0 };
    const u64 display_len = f->cfg->password_mode ? min(utf8_codepoint_count(raw_before) * 3, display.length)
                                                  : min((u64)clamped, display.length);
    const FlString before = { .data = display.data, .length = display_len, .is_static = 0 };
    return ui_text_edit_measure(f->ctx, before).x;
}

static const float s_scroll_ease_speed = 18.0f;

// Keep the cursor inside the visible width: retarget the horizontal scroll when the cursor leaves either edge,
// then ease toward the target.
static void scroll_to_cursor(const TextField* f, FlString display, float cursor_x, float visible_width) {
    FlTextInputState* state = f->state;
    if (!state->stb_state) {
        return;
    }
    if (display.length == 0) {
        state->scroll_offset_x = 0.0f;
        state->target_scroll_x = 0.0f;
        return;
    }

    // The scroll offset and cursor_x are in screen coordinates, so the authored viewport width and margin are
    // scaled into the same space.
    const float scale_x = ui_scale_x(f->ctx);
    const float visible_px = visible_width * scale_x;
    const float margin_px = 10.0f * scale_x;
    const float cursor_screen_x = cursor_x - state->scroll_offset_x;

    if (cursor_screen_x > visible_px - margin_px) {
        state->target_scroll_x = cursor_x - visible_px + margin_px;
    } else if (cursor_screen_x < 0.0f) {
        state->target_scroll_x = cursor_x;
    }

    const float max_scroll = max(ui_text_edit_measure(f->ctx, display).x - visible_px, 0.0f);
    state->target_scroll_x = min(max(state->target_scroll_x, 0.0f), max_scroll);

    state->scroll_offset_x = (f32)scroll_smooth_step(state->scroll_offset_x, state->target_scroll_x, max_scroll,
                                                     s_scroll_ease_speed, f->ctx->delta_time);
}

// The authored lengths of one field's chrome.
typedef struct FieldBox {
    FlLayoutSizingAxis outer_width;
    FlLayoutSizingAxis outer_height;
    FlLayoutSizingAxis inner_width;
    FlLayoutSizingAxis inner_height;
    float border;
    float padding_h;
    float padding_v;
    float radius;
    float content_height; // height of the box the text is centered in
    float visible_width;  // width the text scrolls in
    FlLayoutAlignmentY text_align;
} FieldBox;

static FlString format_char_counter(const TextField* f) {
    const FlTextInputConfig* cfg = f->cfg;
    if (!cfg->show_character_count || cfg->max_length == 0) {
        return (FlString) { 0 };
    }
    const u32 count = (u32)utf8_codepoint_count(fl_text_input_get_text(f->state));
    return fl_sprintf_arena(f->ctx->render_frame_allocator, "%u/%u", count, cfg->max_length);
}

static float text_viewport_px(const TextField* f, const FieldBox* box, FlString counter) {
    const float visible_px = max(box->visible_width * ui_scale_x(f->ctx), 0.0f);
    if (counter.length == 0) {
        return visible_px;
    }
    return max(visible_px - ui_text_edit_measure(f->ctx, counter).x, 0.0f);
}

static float right_align_offset_x(const TextField* f, float viewport_px, FlString display) {
    if (!f->cfg->align_right) {
        return 0.0f;
    }
    if (display.length == 0) {
        return viewport_px;
    }
    return max(viewport_px - ui_text_edit_measure(f->ctx, display).x, 0.0f);
}

static FlLayoutAlignmentX content_align_x(const TextField* f, float viewport_px, FlString display) {
    if (!f->cfg->align_right) {
        return LayoutAlignmentX_Left;
    }
    const FlString shown = display.length > 0 ? display : f->cfg->placeholder;
    if (shown.length == 0) {
        return LayoutAlignmentX_Right;
    }
    return ui_text_edit_measure(f->ctx, shown).x < viewport_px ? LayoutAlignmentX_Right : LayoutAlignmentX_Left;
}

// The text, or the placeholder while empty, followed by the optional character counter.
static void render_content(const TextField* f, const FieldBox* box, FlString display, FlString counter,
                           FlLayoutAlignmentX align_x) {
    const FlTextInputConfig* cfg = f->cfg;
    const struct FlThemeColors* theme = ui_get_theme_colors(f->ctx);

    if (display.length > 0) {
        // TODO: Render selection highlight as a colored rectangle behind text

        // Wrap text in a growing container to prevent it from affecting parent layout
        ui_layout_area(.sizing = { sizing_grow(), sizing_grow() },
                       .child_alignment = { .x = align_x, .y = box->text_align }) {
            fl_text_styled(display, (FlTextConfig) { .color = theme->text.primary, .valign = FlTextVAlign_Center });
        }
    } else if (cfg->placeholder.length > 0) {
        const FlString placeholder = fl_string_copy(f->ctx->render_frame_allocator, cfg->placeholder);
        fl_text_styled(placeholder, (FlTextConfig) { .color = theme->text.secondary, .valign = FlTextVAlign_Center });
    }

    if (counter.length > 0) {
        fl_text_styled(counter, (FlTextConfig) { .color = theme->text.secondary, .valign = FlTextVAlign_Center });
    }
}

static Clay_SizingAxis clay_fixed(float size) {
    return (Clay_SizingAxis) { .type = CLAY__SIZING_TYPE_FIXED, .size = { .minMax = { .min = size, .max = size } } };
}

static FieldBox bordered_box(const FlTextInputConfig* cfg) {
    const float max_pad = 65535.0f;
    const float min_width = ui_clamp_positive_or(cfg->min_width, 200.0f, max_pad);
    const float custom_height = ui_clamp_positive_or(cfg->height, 0.0f, max_pad);
    const float height = custom_height > 0.0f ? custom_height : s_widget_height;
    const float border = (float)(u16)ui_clamp_positive_or(cfg->border_width, s_border_width, max_pad);
    const float inner_width = max(min_width - (border * 2.0f), 0.0f);
    const float inner_height = max(height - (border * 2.0f), 0.0f);
    const float padding_h = (float)(u16)ui_clamp_positive_or(cfg->padding_h, s_inner_padding, max_pad);
    const float padding_v = custom_height > 0.0f ? 0.0f : s_inner_padding;
    const float radius = ui_clamp_positive_or(cfg->corner_radius, (float)FlRadius_MD, max_pad);
    return (FieldBox) {
        .outer_width = sizing_fixed(min_width),
        .outer_height = sizing_fixed(height),
        .inner_width = sizing_fixed(inner_width),
        .inner_height = sizing_fixed(inner_height),
        .border = border,
        .padding_h = padding_h,
        .padding_v = padding_v,
        .radius = radius,
        .content_height = inner_height,
        .visible_width = max(inner_width - (padding_h * 2.0f), 0.0f),
    };
}

// No chrome: the field takes the size of the box it is in, as measured on the previous frame.
static FieldBox borderless_box(const FlUiCtx* ctx, u32 clay_id) {
    const FlElementState last = fl_input_get_element_state_by_id(clay_id);
    const FlVec2 logical = ui_to_logical(ctx, last.size.x, last.size.y);
    return (FieldBox) {
        .outer_width = sizing_grow(),
        .outer_height = sizing_grow(),
        .inner_width = sizing_grow(),
        .inner_height = sizing_grow(),
        .content_height = logical.y,
        .visible_width = logical.x,
        .text_align = LayoutAlignmentY_Center,
    };
}

static FieldBox field_box(const TextField* f, u32 clay_id) {
    return f->cfg->borderless ? borderless_box(f->ctx, clay_id) : bordered_box(f->cfg);
}

// Render the blinking text cursor as a floating element attached to the input container.
// Caller is responsible for the focus/stb_state guard before invoking.
static void render_cursor(const TextField* f, const FieldBox* box, u32 clay_id, float cursor_x) {
    FlTextInputState* state = f->state;
    FlUiCtx* ctx = f->ctx;

    // 1.0 second blink period, on for the first half.
    state->cursor_blink_t += ctx->delta_time;
    if (fmodf(state->cursor_blink_t, 1.0f) >= 0.5f) {
        return;
    }

    // Everything below is screen coordinates. The cursor offset and the font metrics are measured at the scaled
    // size; the chrome lengths and the hairline constants are authored lengths and are scaled here.
    const float scale = ui_scale_y(ctx);
    const float scale_x = ui_scale_x(ctx);
    const float text_height = ui_text_edit_measure(ctx, S("M")).y;
    const float text_top = (box->content_height * scale - text_height) / 2.0f;
    const bool compact = f->cfg->height > 0.0f && isfinite(f->cfg->height);
    const float cursor_h
        = compact ? min(text_height + 4.0f * scale, max(box->content_height * scale - 2.0f * scale, text_height))
                  : text_height + 4.0f * scale;
    const float cursor_top = compact ? (box->content_height * scale - cursor_h) / 2.0f : text_top - 1.0f * scale;
    const FlColor color = ui_get_theme_colors(ctx)->text.primary;

    // Unique per-frame id for the cursor element.
    const float caret_w = 2.0f * scale_x;
    float caret_x = box->padding_h * scale_x + cursor_x - state->scroll_offset_x;
    if (f->cfg->align_right && box->padding_h == 0.0f) {
        caret_x = min(caret_x, max(box->visible_width * scale_x - caret_w, 0.0f));
    }
    Clay__OpenElementWithId((Clay_ElementId) { .id = 0xFFFF0000 + (u32)(ctx->frame_counter & 0xFFFF) });

    Clay_ElementDeclaration cursor_decl = {
        .layout = { .sizing = { .width = clay_fixed(caret_w), .height = clay_fixed(cursor_h) } },
        .backgroundColor = (Clay_Color) { color.r, color.g, color.b, color.a },
        .floating = { .attachTo = CLAY_ATTACH_TO_ELEMENT_WITH_ID,
                      .parentId = clay_id,
                      .attachPoints = { .element = CLAY_ATTACH_POINT_LEFT_TOP, .parent = CLAY_ATTACH_POINT_LEFT_TOP },
                      .offset = { .x = caret_x, .y = cursor_top },
                      .pointerCaptureMode = CLAY_POINTER_CAPTURE_MODE_PASSTHROUGH,
                      .zIndex = 10 },
    };

    Clay__ConfigureOpenElement(cursor_decl);
    Clay__CloseElement();
}

// Show the virtual keyboard for a field that just gained focus when no physical keyboard is available.
static void open_virtual_keyboard(const TextField* f, FlString label) {
    FlUiCtx* ctx = f->ctx;
    if (ctx->physical_keyboard_available || ctx->active_virtual_keyboard) {
        return;
    }

    VirtualKeyboardConfig vk_config = { .max_length = f->cfg->max_length,
                                        .allowed_chars = f->cfg->allowed_chars,
                                        .title = label,
                                        .initial_text = fl_text_input_get_text(f->state),
                                        .show_character_count = f->cfg->max_length > 0,
                                        .password_mode = f->cfg->password_mode,
                                        .initial_page = VK_PAGE_LOWERCASE };
    if (f->state->vk_ctx && f->state->vk_ctx != ctx) {
        ui_virtual_keyboard_detach_target(f->state->vk_ctx, f->state);
    }
    // No keyboard is active here (guarded above), so the dedicated keyboard arena holds nothing live; rewind it
    // to reclaim the previous cycle's keyboard and string copies.
    fl_arena_rewind(ctx->vk_arena);
    ctx->active_virtual_keyboard = ui_virtual_keyboard_create(ctx->vk_arena, vk_config);
    ctx->vk_target_text_input = f->state;
    f->state->vk_ctx = ctx;
}

static bool pointer_hits_field(const FlUiCtx* ctx, u32 clay_id) {
    if (clay_id == 0 || ctx->press_hit_id != clay_id) {
        return false;
    }
    const ItemState* item = hashmap_get(&ctx->shared->item_state, clay_id);
    if (item == nullptr || !item->state.found) {
        return false;
    }
    return ctx->popup_focus_scope_id == 0 || item->popup_scope_id == ctx->popup_focus_scope_id;
}

static bool outside_click_blurs(const TextField* f, u32 clay_id, bool pressed_inside) {
    if (!f->ctx->mouse_pressed_this_frame || pressed_inside) {
        return false;
    }
    if (f->ctx->active_virtual_keyboard != nullptr) {
        return false;
    }
    return !ui_anchored_overlay_click_inside(f->ctx, clay_id);
}

static void record_blur(FlTextInputState* state, u64 frame_counter) {
    state->has_blurred = true;
    state->blurred_frame = frame_counter;
}

static void release_focus_on_blur(const TextField* f, u32 clay_id, FlSignal* signal) {
    ui_item_release_focus(f->ctx, clay_id);
    signal->focused = false;
    record_blur(f->state, f->ctx->frame_counter);
    f->state->was_focused_last_frame = false;
    f->state->snapshot.valid = false;
    f->state->focused_sync_armed = false;
}

// Restore the latest snapshot and release keyboard focus on Escape while preserving signal->cancelled.
static void revert_and_unfocus(const TextField* f, FlLayoutId input_id, FlSignal* signal) {
    FlTextInputState* state = f->state;
    if (state->snapshot.valid) {
        const FlString snapshot = { .data = state->snapshot.data, .length = state->snapshot.length, .is_static = 0 };
        state->snapshot.valid = false;
        state->last_synced.valid = false;
        ui_text_input_set_text(state, snapshot);
        state->scroll_offset_x = 0.0f;
        state->target_scroll_x = 0.0f;
    }

    signal->text_changed = false;
    release_focus_on_blur(f, fl_input_hashed_id(input_id), signal);
}

static void expire_stale_focus(FlTextInputState* state, u64 frame_counter) {
    const bool continuous = state->has_shown && (frame_counter == state->last_shown_frame + 1);
    if (!continuous) {
        state->was_focused_last_frame = false;
        state->snapshot.valid = false;
        state->focused_sync_armed = false;
    }
    state->last_shown_frame = frame_counter;
    state->has_shown = true;
}

static void on_focus_gained(const TextField* f, FlString label) {
    f->state->last_synced.valid = false;
    f->state->focused_sync_armed = false;
    fl_text_input_commit_snapshot(f->state);
    open_virtual_keyboard(f, label);
}

static bool handle_revert_or_submit(const TextField* f, FlLayoutId input_id, FlSignal* signal) {
    if (f->cfg->revert_on_cancel && signal->cancelled) {
        revert_and_unfocus(f, input_id, signal);
        return true;
    }
    if (signal->submitted && !f->cfg->keep_snapshot_on_submit) {
        fl_text_input_commit_snapshot(f->state);
    }
    return false;
}

static void consume_retained_nav(const TextField* f) {
    if (f->cfg->borderless || f->cfg->retain_focus_on_nav) {
        fl_consume_nav_up();
        fl_consume_nav_down();
    }
    if (f->cfg->retain_focus_on_nav) {
        f->ctx->nav_next_pressed = false;
        f->ctx->nav_prev_pressed = false;
    }
}

static void sync_live_focus_loss(const TextField* f, u32 clay_id, FlSignal* signal) {
    if (f->ctx->focused_id != clay_id) {
        signal->focused = false;
    }
}

// Per-frame work of a focused field: snapshot and virtual keyboard on focus gain, then keyboard handling.
static void update_focused(const TextField* f, FlString label, FlLayoutId input_id, bool pressed_inside,
                           FlSignal* signal) {
    FlTextInputState* state = f->state;
    const u32 clay_id = fl_input_hashed_id(input_id);
    expire_stale_focus(state, f->ctx->frame_counter);
    sync_live_focus_loss(f, clay_id, signal);

    const bool was_focused = state->was_focused_last_frame;
    const bool gained = signal->focused && !was_focused;
    state->was_focused_last_frame = signal->focused;
    state->has_blurred = false;

    if (!signal->focused) {
        if (was_focused) {
            record_blur(state, f->ctx->frame_counter);
        }
        state->snapshot.valid = false;
        state->focused_sync_armed = false;
        return;
    }
    if (outside_click_blurs(f, clay_id, pressed_inside)) {
        release_focus_on_blur(f, clay_id, signal);
        return;
    }
    if (gained) {
        on_focus_gained(f, label);
    }

    handle_keyboard(f, signal);
    if (handle_revert_or_submit(f, input_id, signal)) {
        return;
    }

    f->ctx->text_input_focused_this_frame = true;
    consume_retained_nav(f);
}

// clang-format off
// The field: focus ring, clipped scrolling content and the cursor.
static void render_field(const TextField* f, FlLayoutId input_id, bool focused) {
    FlTextInputState* state = f->state;
    const u32 clay_id = fl_input_hashed_id(input_id);
    ItemState* item = hashmap_get(&f->ctx->shared->item_state, clay_id);
    const struct FlThemeColors* theme = ui_get_theme_colors(f->ctx);

    const FlColor none = { 0 };
    const bool chrome = !f->cfg->borderless;
    const FlColor bg_color = chrome ? ui_apply_state_color(theme->surface.elevated, item) : none;
    const FlColor border_color = chrome ? ui_apply_focus_border(theme->border.default_color, item, theme) : none;
    const FieldBox box = field_box(f, clay_id);

    const FlString display = text_buffer_display_copy(f->ctx->render_frame_allocator, fl_text_input_get_text(state),
                                                      f->cfg->password_mode);
    const FlString counter = format_char_counter(f);
    const float viewport_px = text_viewport_px(f, &box, counter);
    const float align_offset_x = right_align_offset_x(f, viewport_px, display);
    const FlLayoutAlignmentX align_x = content_align_x(f, viewport_px, display);
    const float cursor_x = (focused && state->stb_state) ? cursor_offset(f, display) : 0.0f;
    if (focused) {
        scroll_to_cursor(f, display, cursor_x, viewport_px / ui_scale_x(f->ctx));
    }

    // Outer border container (focus ring)
    ui_layout_area(.sizing = { box.outer_width, box.outer_height },
                   .padding = padding_all(box.border), .radius = corner_radius(box.radius),
                   .color = border_color) {
        // Inner content area with clipping for horizontal scroll
        ui_layout_area_id(
            input_id, .sizing = { box.inner_width, box.inner_height },
            .padding = fl_padding_hv(box.padding_h, box.padding_v), .color = bg_color,
            .radius = corner_radius(max(box.radius - box.border, 0.0f)),
            .child_alignment = { .x = align_x, .y = LayoutAlignmentY_Center },
            .clip = { .horizontal = true,
                      .vertical = false,
                      .manual_scroll = true,
                      .scroll_pos = ui_to_logical(f->ctx, -state->scroll_offset_x, 0.0f) }) {
            render_content(f, &box, display, counter, align_x);
        }

        // Render blinking cursor when focused (outside the clipped container so it can attach to it)
        if (focused && state->stb_state) {
            render_cursor(f, &box, clay_id, align_offset_x + cursor_x);
        }
    }
}

void fl_text_input_request_focus(FlTextInputState* state, bool select_all) {
    state->focus_requested = true;
    state->select_all_requested = select_all;
}

static void apply_focus_request(FlTextInputState* state, FlLayoutId input_id) {
    if (!state->focus_requested) {
        return;
    }
    fl_set_focus(input_id);
    if (state->select_all_requested) {
        ui_text_edit_select_all(state);
    }
    state->focus_requested = false;
    state->select_all_requested = false;
}

FlSignal(fl_text_input_show)(FlString label, FlTextInputState* state) {
    return fl_text_input_show_impl(label, state, (FlTextInputConfig) { 0 });
}

FlSignal fl_text_input_show_impl(FlString label, FlTextInputState* state, FlTextInputConfig cfg) {
    FlUiCtx* ctx = g_ui_ctx;
    if (!state) {
        return (FlSignal) { 0 };
    }

    if (!state->buffer) {
        ui_text_input_init(state, ctx->persistant);
    }

    const TextField field = { .state = state, .ctx = ctx, .cfg = &cfg };
    const FlLayoutId input_id = resolve_widget_id(label, cfg.widget.id_override, cfg.widget.id_index);

    apply_focus_request(state, input_id);
    FlItemFlags flags = FlItemFlags_clickable | FlItemFlags_focusable | FlItemFlags_hot_animation | FlItemFlags_focus_animation;
    FlSignal signal = ui_item_behavior(input_id, flags, cfg.widget);

    const u32 clay_id = fl_input_hashed_id(input_id);
    const bool pressed_inside = ctx->mouse_pressed_this_frame && pointer_hits_field(ctx, clay_id);

    // Text input needs explicit focus when clicked (UI doesn't auto-focus clickable widgets)
    if (pressed_inside) {
        ctx->focused_id = clay_id;
        const FieldBox box = field_box(&field, clay_id);
        const FlString display = text_buffer_display_copy(ctx->render_frame_allocator, fl_text_input_get_text(state),
                                                          cfg.password_mode);
        const FlString counter = format_char_counter(&field);
        const float viewport_px = text_viewport_px(&field, &box, counter);
        const float align_offset_x = right_align_offset_x(&field, viewport_px, display);
        const float text_x
            = (signal.mouse_pos.x - box.padding_h) * ui_scale_x(ctx) - align_offset_x + state->scroll_offset_x;
        ui_text_edit_click(state, &cfg, text_x);
    } else if (signal.clicked) {
        ctx->focused_id = clay_id;
    }

    update_focused(&field, label, input_id, pressed_inside, &signal);
    render_field(&field, input_id, signal.focused);

    if (ctx->active_virtual_keyboard && ctx->vk_target_text_input == state) {
        ctx->active_virtual_keyboard->config.password_mode = cfg.password_mode;
        ui_virtual_keyboard_render(ctx->active_virtual_keyboard, ctx);
    }

    return signal;
}
// clang-format on
