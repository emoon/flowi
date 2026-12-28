#include "ui_text_edit.h"
#include <core/arena.h>
#include <core/memory.h>
#include <core/utf8.h>
#include <flowi/ui/text_input.h>
#include "font_cache.h"
#include "ui_private.h"
#include "ui_text_buffer.h"
#include "ui_virtual_keyboard.h"
#include <ctype.h>
#include <string.h>

// All required macros and callbacks must be defined before including stb_textedit.h; see that header for
// their full documentation. The key codes live in ui_text_edit.h.

#define STB_TEXTEDIT_UNDOSTATECOUNT 99
#define STB_TEXTEDIT_UNDOCHARCOUNT 999
#define STB_TEXTEDIT_STRING FlTextInputState
#define STB_TEXTEDIT_KEYTYPE u32

#define STB_TEXTEDIT_NEWLINE '\n'
#define STB_TEXTEDIT_IS_SPACE(ch) isspace((unsigned char)(ch))

static int STB_TEXTEDIT_STRINGLEN(const FlTextInputState* state) {
    return (int)state->buffer_length;
}

static STB_TEXTEDIT_CHARTYPE STB_TEXTEDIT_GETCHAR(const FlTextInputState* state, int pos) {
    if (pos < 0 || pos >= (int)state->buffer_length) {
        return 0;
    }
    return state->buffer[pos];
}

// Font size in physical px: the cursor overlay and scroll offset are tracked in screen coordinates, so
// text_scale is applied to the font handle's authored size.
static u16 font_size_px(FlUiCtx* ctx) {
    if (!ctx->shared->font_cache) {
        return 16;
    }
    int size = font_cache_get_size(ctx->shared->font_cache, ctx->active_font);
    if (size <= 0) {
        size = 16;
    }
    return ui_scale_font_px((u16)size, ctx->text_scale);
}

Vec2 ui_text_edit_measure(FlUiCtx* ctx, FlString text) {
    return font_cache_get_text_size(ctx->shared->font_cache, text, ctx->active_font, font_size_px(ctx));
}

static bool can_measure(FlUiCtx* ctx) {
    return ctx->shared->font_cache != nullptr;
}

static float prefix_width(FlUiCtx* ctx, const FlTextInputState* state, int length) {
    FlString prefix = { .data = state->buffer, .length = (size_t)length, .is_static = 0 };
    return ui_text_edit_measure(ctx, prefix).x;
}

static float STB_TEXTEDIT_GETWIDTH(FlTextInputState* state, int line_start, int char_idx) {
    (void)line_start; // Single-line input, line_start unused
    if (char_idx < 0 || char_idx >= (int)state->buffer_length) {
        return 0.0f;
    }

    FlUiCtx* ctx = g_ui_ctx;
    if (!can_measure(ctx)) {
        return 8.0f; // Fallback width
    }

    return prefix_width(ctx, state, char_idx + 1) - prefix_width(ctx, state, char_idx);
}

static void STB_TEXTEDIT_LAYOUTROW(StbTexteditRow* row, FlTextInputState* state, int line_start) {
    FlUiCtx* ctx = g_ui_ctx;
    const float font_height = can_measure(ctx) ? ui_text_edit_measure(ctx, S("M")).y : 16.0f;

    row->x0 = 0.0f;
    row->baseline_y_delta = font_height * 0.8f;
    row->ymin = 0.0f;
    row->ymax = font_height;
    row->num_chars = state->buffer_length - line_start;

    if (can_measure(ctx)) {
        row->x1 = prefix_width(ctx, state, (int)state->buffer_length) - prefix_width(ctx, state, line_start);
    } else {
        row->x1 = 8.0f * (float)row->num_chars;
    }
}

static bool insert_args_valid(const FlTextInputState* state, int pos, int len) {
    if (pos < 0 || len < 0) {
        return false;
    }
    return pos <= (int)state->buffer_length;
}

static int STB_TEXTEDIT_INSERTCHARS(FlTextInputState* state, int pos, const STB_TEXTEDIT_CHARTYPE* new_text, int len) {
    if (!insert_args_valid(state, pos, len)) {
        return 0;
    }
    if (len == 0) {
        return 1;
    }
    const u64 new_length = (u64)state->buffer_length + (u64)len;
    if (new_length > TEXT_BUFFER_MAX_LENGTH) {
        return 0;
    }
    text_buffer_grow(state->arena, &state->buffer, &state->buffer_capacity, state->buffer_length, (u32)new_length + 1);

    if (pos < (int)state->buffer_length) {
        memmove(state->buffer + pos + len, state->buffer + pos, state->buffer_length - (u32)pos);
    }
    memory_copy(state->buffer + pos, state->buffer_capacity - (u32)pos, new_text, (size_t)len);
    state->buffer_length = (u32)new_length;
    state->buffer[state->buffer_length] = '\0';
    state->buffer_mutated = true;

    return 1;
}

static bool delete_args_valid(const FlTextInputState* state, int pos, int len) {
    if (pos < 0 || len <= 0) {
        return false;
    }
    if (pos > (int)state->buffer_length) {
        return false;
    }
    return len <= (int)state->buffer_length - pos;
}

static void STB_TEXTEDIT_DELETECHARS(FlTextInputState* state, int pos, int len) {
    if (!delete_args_valid(state, pos, len)) {
        return;
    }

    const u32 tail = state->buffer_length - (u32)pos - (u32)len;
    if (tail > 0) {
        memmove(state->buffer + pos, state->buffer + pos + len, tail);
    }
    state->buffer_length -= (u32)len;
    state->buffer[state->buffer_length] = '\0';
    state->buffer_mutated = true;
}

// Convert keyboard input to character (-1 if not a character)
static int STB_TEXTEDIT_KEYTOTEXT(int key) {
    if (key & 0x10000) { // special-key marker bit
        return -1;
    }
    return key;
}
#define STB_TEXTEDIT_KEYTOTEXT STB_TEXTEDIT_KEYTOTEXT // stb only calls the hook when it is a macro

#define STB_TEXTEDIT_IMPLEMENTATION
// Suppress warnings from unmodified upstream stb code: unused functions/variables and the const-casting paste wrapper.
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-variable"
#pragma GCC diagnostic ignored "-Wcast-qual"
#include "stb_textedit.h"
#pragma GCC diagnostic pop

void ui_text_input_init(FlTextInputState* state, FlArena* arena) {
    memory_zero(state, sizeof(*state));
    state->arena = arena;
    state->buffer_capacity = 256;
    state->buffer = arena_alloc_array(arena, char, state->buffer_capacity);
    state->buffer_length = 0;
    state->buffer[0] = '\0';

    state->stb_state = (void*)arena_alloc_zero(arena, STB_TexteditState);
    stb_textedit_initialize_state(STB_STATE(state), 1); // 1 = single-line mode
}

FlTextInputState* fl_text_input_create(uint32_t capacity) {
    FlArena* arena = arena_new();
    FlTextInputState* state = arena_alloc_zero(arena, FlTextInputState);
    ui_text_input_init(state, arena);
    // Honour a larger requested capacity; ui_text_input_init's default is a floor for small values.
    if (capacity > state->buffer_capacity) {
        state->buffer = arena_alloc_array(arena, char, capacity);
        state->buffer[0] = '\0';
        state->buffer_capacity = capacity;
        state->buffer_length = 0;
    }
    return state;
}

void fl_text_input_destroy(FlTextInputState* state) {
    if (state) {
        ui_virtual_keyboard_detach_target(state->vk_ctx, state);
        fl_arena_destroy(state->arena);
    }
}

static void collapse_cursor(FlTextInputState* state, int pos) {
    if (!state->stb_state) {
        return;
    }
    STB_STATE(state)->cursor = pos;
    STB_STATE(state)->select_start = pos;
    STB_STATE(state)->select_end = pos;
}

// Reset stb undo/redo history and collapse the cursor and selection to one position.
static void reset_editor_state(FlTextInputState* state, int pos) {
    if (!state->stb_state) {
        return;
    }
    stb_textedit_initialize_state(STB_STATE(state), 1);
    collapse_cursor(state, pos);
}

static bool text_input_has_buffer(const FlTextInputState* state) {
    return state && state->buffer;
}

static bool text_fits_editor(FlString text) {
    if (text.length > TEXT_BUFFER_MAX_LENGTH) {
        return false;
    }
    return text.length == 0 || text.data != nullptr;
}

static FlString saved_text_view(const TextInputSavedText* saved) {
    return (FlString) { .data = saved->data, .length = saved->length, .is_static = 0 };
}

static void saved_text_store(FlArena* arena, TextInputSavedText* saved, FlString text) {
    if (saved->valid && fl_string_equals(saved_text_view(saved), text)) {
        return;
    }
    if (text.length > 0) {
        const u32 needed = (u32)text.length + 1;
        text_buffer_grow(arena, &saved->data, &saved->capacity, 0, needed);
        memmove(saved->data, text.data, text.length);
        saved->data[text.length] = '\0';
    }
    saved->length = (u32)text.length;
    saved->valid = true;
}

void fl_text_input_commit_snapshot(FlTextInputState* state) {
    if (!text_input_has_buffer(state)) {
        return;
    }
    saved_text_store(state->arena, &state->snapshot, fl_text_input_get_text(state));
}

bool ui_text_input_set_text(FlTextInputState* state, FlString text) {
    if (!text_input_has_buffer(state) || !text_fits_editor(text)) {
        return false;
    }

    if (text.length >= state->buffer_capacity) {
        u32 new_capacity = (u32)text.length + 64;
        char* new_buffer = arena_alloc_array(state->arena, char, new_capacity);
        state->buffer = new_buffer;
        state->buffer_capacity = new_capacity;
    }

    if (text.length > 0) {
        // text may overlap state->buffer.
        memmove(state->buffer, text.data, text.length);
    }
    state->buffer_length = (u32)text.length;
    state->buffer[state->buffer_length] = '\0';

    reset_editor_state(state, (int)text.length);
    return true;
}

static bool is_state_focused(const FlTextInputState* state) {
    if (!state->was_focused_last_frame) {
        return false;
    }
    return state->has_shown && (g_ui_ctx->frame_counter <= state->last_shown_frame + 1);
}

static bool can_sync_text(const FlTextInputState* state, FlString text) {
    return text_input_has_buffer(state) && text_fits_editor(text);
}

static void sync_baselines_to_buffer(FlTextInputState* state) {
    const FlString text = fl_text_input_get_text(state);
    saved_text_store(state->arena, &state->last_synced, text);
    if (state->snapshot.valid) {
        saved_text_store(state->arena, &state->snapshot, text);
    }
}

static void apply_synced_text(FlTextInputState* state, FlString text) {
    if (!ui_text_input_set_text(state, text)) {
        return;
    }
    state->scroll_offset_x = 0.0f;
    state->target_scroll_x = 0.0f;
    sync_baselines_to_buffer(state);
}

static void sync_buffer_to_text(FlTextInputState* state, FlString text) {
    if (fl_string_equals(fl_text_input_get_text(state), text)) {
        saved_text_store(state->arena, &state->last_synced, text);
        return;
    }
    apply_synced_text(state, text);
}

void fl_text_input_set_text(FlTextInputState* state, FlString text) {
    if (!ui_text_input_set_text(state, text)) {
        return;
    }
    sync_baselines_to_buffer(state);
}

void fl_text_input_set_text_keep_snapshot(FlTextInputState* state, FlString text) {
    ui_text_input_set_text(state, text);
}

void fl_text_input_clear(FlTextInputState* state) {
    if (!text_input_has_buffer(state)) {
        return;
    }
    ui_text_input_clear(state);
    sync_baselines_to_buffer(state);
}

static void sync_focused_buffer(FlTextInputState* state, FlString text) {
    const FlString baseline
        = state->last_synced.valid ? saved_text_view(&state->last_synced) : saved_text_view(&state->snapshot);
    if (fl_string_equals(baseline, text)) {
        return;
    }
    sync_buffer_to_text(state, text);
}

static void sync_text_with_policy(FlTextInputState* state, FlString text, bool allow_focused, bool record_unarmed) {
    if (!text_input_has_buffer(state)) {
        return;
    }
    state->focused_sync_armed = false;
    if (!text_fits_editor(text)) {
        return;
    }
    if (is_state_focused(state)) {
        if (allow_focused) {
            sync_focused_buffer(state, text);
        } else if (record_unarmed) {
            saved_text_store(state->arena, &state->last_synced, text);
        }
        return;
    }
    sync_buffer_to_text(state, text);
}

void fl_text_input_sync_text(FlTextInputState* state, FlString text) {
    sync_text_with_policy(state, text, false, false);
}

void fl_text_input_sync_text_focused(FlTextInputState* state, FlString text) {
    sync_text_with_policy(state, text, true, false);
}

void fl_text_input_arm_focused_sync(FlTextInputState* state) {
    if (!text_input_has_buffer(state)) {
        return;
    }
    state->focused_sync_armed = true;
}

void fl_text_input_sync_text_if_armed(FlTextInputState* state, FlString text) {
    sync_text_with_policy(state, text, state && state->focused_sync_armed, true);
}

void fl_text_input_mark_synced(FlTextInputState* state, FlString text) {
    if (!can_sync_text(state, text)) {
        return;
    }
    saved_text_store(state->arena, &state->last_synced, text);
}

FlString fl_text_input_get_text(FlTextInputState* state) {
    if (!state || !state->buffer) {
        return (FlString) { .data = nullptr, .length = 0, .is_static = 0 };
    }
    return (FlString) { .data = state->buffer, .length = state->buffer_length, .is_static = 0 };
}

void ui_text_input_clear(FlTextInputState* state) {
    if (!state || !state->buffer) {
        return;
    }
    state->buffer_length = 0;
    state->buffer[0] = '\0';
    state->scroll_offset_x = 0.0f;
    state->target_scroll_x = 0.0f;
    reset_editor_state(state, 0);
}

static bool is_utf8_cont(char c) {
    return ((u8)c & 0xC0u) == 0x80u;
}

static int utf8_prev_boundary(const char* buf, int pos) {
    if (pos <= 0) {
        return 0;
    }
    int p = pos - 1;
    while (p > 0 && is_utf8_cont(buf[p])) {
        p--;
    }
    return p;
}

static int utf8_next_boundary(const char* buf, int len, int pos) {
    if (pos >= len) {
        return len;
    }
    int p = pos + 1;
    while (p < len && is_utf8_cont(buf[p])) {
        p++;
    }
    return p;
}

static bool utf8_second_byte_valid(u8 b0, u8 b1) {
    if (b0 == 0xE0u) {
        return b1 >= 0xA0u;
    }
    if (b0 == 0xEDu) {
        return b1 <= 0x9Fu;
    }
    if (b0 == 0xF0u) {
        return b1 >= 0x90u;
    }
    if (b0 == 0xF4u) {
        return b1 <= 0x8Fu;
    }
    return true;
}

static u32 utf8_lead_len(u8 b0) {
    if (b0 >= 0xC2u && b0 <= 0xDFu) {
        return 2;
    }
    if (b0 >= 0xE0u && b0 <= 0xEFu) {
        return 3;
    }
    if (b0 >= 0xF0u && b0 <= 0xF4u) {
        return 4;
    }
    return 0;
}

static bool utf8_has_cont_bytes(const char* data, u32 len) {
    for (u32 i = 1; i < len; i++) {
        if (!is_utf8_cont(data[i])) {
            return false;
        }
    }
    return true;
}

static u32 utf8_valid_seq_len(const char* data, u64 remaining) {
    const u8 b0 = (u8)data[0];
    const u32 len = utf8_lead_len(b0);
    if (len == 0 || remaining < len) {
        return 0;
    }
    if (!utf8_second_byte_valid(b0, (u8)data[1]) || !utf8_has_cont_bytes(data, len)) {
        return 0;
    }
    return len;
}

static void select_if_multibyte(STB_TexteditState* st, int start, int end) {
    if (end - start > 1) {
        st->select_start = start;
        st->select_end = end;
    }
}

static void select_utf8_char_for_delete(FlTextInputState* state, u32 base_key) {
    STB_TexteditState* st = STB_STATE(state);
    if (st->select_start != st->select_end) {
        return;
    }
    if (base_key == STB_TEXTEDIT_K_BACKSPACE && st->cursor > 0) {
        select_if_multibyte(st, utf8_prev_boundary(state->buffer, st->cursor), st->cursor);
    } else if (base_key == STB_TEXTEDIT_K_DELETE && st->cursor < (int)state->buffer_length) {
        const int next = utf8_next_boundary(state->buffer, (int)state->buffer_length, st->cursor);
        select_if_multibyte(st, st->cursor, next);
    }
}

static bool cursor_on_utf8_cont(const FlTextInputState* state, const STB_TexteditState* st) {
    return st->cursor > 0 && st->cursor < (int)state->buffer_length && is_utf8_cont(state->buffer[st->cursor]);
}

static void snap_cursor_to_utf8_boundary(FlTextInputState* state, u32 key) {
    STB_TexteditState* st = STB_STATE(state);
    if (!cursor_on_utf8_cont(state, st)) {
        return;
    }
    const u32 base = key & ~(u32)STB_TEXTEDIT_K_SHIFT;
    const bool moving_right = base == STB_TEXTEDIT_K_RIGHT || base == STB_TEXTEDIT_K_WORDRIGHT;
    st->cursor = moving_right ? utf8_next_boundary(state->buffer, (int)state->buffer_length, st->cursor)
                              : utf8_prev_boundary(state->buffer, st->cursor);
    if ((key & STB_TEXTEDIT_K_SHIFT) != 0) {
        st->select_end = st->cursor;
    }
}

bool ui_text_edit_key(FlTextInputState* state, u32 key) {
    state->buffer_mutated = false;
    select_utf8_char_for_delete(state, key & ~(u32)STB_TEXTEDIT_K_SHIFT);
    stb_textedit_key(state, state->stb_state, key);
    snap_cursor_to_utf8_boundary(state, key);
    state->cursor_blink_t = 0.0f;
    return state->buffer_mutated;
}

void ui_text_edit_select_all(FlTextInputState* state) {
    STB_STATE(state)->select_start = 0;
    STB_STATE(state)->select_end = (int)state->buffer_length;
    STB_STATE(state)->cursor = (int)state->buffer_length;
}

typedef struct SelectionBounds {
    int start;
    int end;
} SelectionBounds;

static SelectionBounds clamped_selection(const FlTextInputState* state) {
    const int len = (int)state->buffer_length;
    const int a = clamp(STB_STATE(state)->select_start, 0, len);
    const int b = clamp(STB_STATE(state)->select_end, 0, len);
    return (SelectionBounds) { .start = min(a, b), .end = max(a, b) };
}

FlString ui_text_edit_selection(const FlTextInputState* state) {
    const SelectionBounds sel = clamped_selection(state);
    return (FlString) { .data = state->buffer + sel.start, .length = (u64)(sel.end - sel.start), .is_static = 0 };
}

void ui_text_edit_cut(FlTextInputState* state) {
    stb_textedit_cut(state, state->stb_state);
    state->cursor_blink_t = 0.0f;
}

static int clamp_utf8_boundary(const char* buf, u32 len, u32 byte_offset) {
    if (byte_offset >= len) {
        return (int)len;
    }
    int pos = (int)byte_offset;
    if (pos > 0 && is_utf8_cont(buf[pos])) {
        return utf8_prev_boundary(buf, pos);
    }
    return pos;
}

void fl_text_input_set_text_with_cursor(FlTextInputState* state, FlString text, uint32_t cursor_byte_offset) {
    if (!ui_text_input_set_text(state, text)) {
        return;
    }
    const int pos = clamp_utf8_boundary(state->buffer, state->buffer_length, cursor_byte_offset);
    collapse_cursor(state, pos);
    state->cursor_blink_t = 0.0f;
}

uint32_t fl_text_input_cursor_byte_offset(FlTextInputState* state) {
    if (!text_input_has_buffer(state) || !state->stb_state) {
        return 0;
    }
    return (uint32_t)clamp(STB_STATE(state)->cursor, 0, (int)state->buffer_length);
}

FlTextInputSelection fl_text_input_selection_byte_range(FlTextInputState* state) {
    if (!text_input_has_buffer(state) || !state->stb_state) {
        return (FlTextInputSelection) { 0 };
    }
    const STB_TexteditState* st = STB_STATE(state);
    if (st->select_start == st->select_end) {
        const u32 cursor = (u32)clamp(st->cursor, 0, (int)state->buffer_length);
        return (FlTextInputSelection) { .start = cursor, .end = cursor };
    }
    const SelectionBounds sel = clamped_selection(state);
    return (FlTextInputSelection) { .start = (u32)sel.start, .end = (u32)sel.end };
}

bool fl_text_input_blurred(FlTextInputState* state) {
    if (state == nullptr || !state->has_blurred) {
        return false;
    }
    return state->blurred_frame == g_ui_ctx->frame_counter;
}

static int locate_click_fixed_width(const FlTextInputState* state, float x, float cell_w) {
    int pos = 0;
    u32 idx = 0;
    while (pos < (int)state->buffer_length) {
        if (x < ((float)idx + 0.5f) * cell_w) {
            return pos;
        }
        pos = utf8_next_boundary(state->buffer, (int)state->buffer_length, pos);
        idx++;
    }
    return (int)state->buffer_length;
}

static int locate_click_password(const FlTextInputState* state, FlUiCtx* ctx, float x) {
    const float bullet_w = can_measure(ctx) ? ui_text_edit_measure(ctx, S("\xE2\x80\xA2")).x : 0.0f;
    return locate_click_fixed_width(state, x, bullet_w > 0.0f ? bullet_w : 8.0f);
}

static int midpoint_utf8_boundary(const char* buf, int lo, int hi) {
    const int next = utf8_next_boundary(buf, hi, lo);
    if (next >= hi) {
        return hi;
    }
    const int mid = clamp_utf8_boundary(buf, (u32)hi, (u32)(lo + (hi - lo) / 2));
    return mid > lo ? mid : next;
}

static int locate_click_plain(const FlTextInputState* state, FlUiCtx* ctx, float x) {
    const int len = (int)state->buffer_length;
    const float total_w = can_measure(ctx) ? prefix_width(ctx, state, len) : 0.0f;
    if (total_w <= 0.0f) {
        return locate_click_fixed_width(state, x, 8.0f);
    }
    if (x >= total_w) {
        return len;
    }

    int lo = 0;
    int hi = len;
    float w_lo = 0.0f;
    float w_hi = total_w;
    for (;;) {
        const int mid = midpoint_utf8_boundary(state->buffer, lo, hi);
        if (mid >= hi) {
            break;
        }
        const float w_mid = prefix_width(ctx, state, mid);
        if (x < w_mid) {
            hi = mid;
            w_hi = w_mid;
        } else {
            lo = mid;
            w_lo = w_mid;
        }
    }
    return (x - w_lo < w_hi - x) ? lo : hi;
}

void ui_text_edit_click(FlTextInputState* state, const FlTextInputConfig* cfg, float x) {
    if (!text_input_has_buffer(state) || !state->stb_state) {
        return;
    }
    int pos = 0;
    if (x > 0.0f && state->buffer_length > 0) {
        pos = cfg->password_mode ? locate_click_password(state, g_ui_ctx, x) : locate_click_plain(state, g_ui_ctx, x);
    }
    collapse_cursor(state, pos);
    state->cursor_blink_t = 0.0f;
}

typedef struct PasteRoom {
    u32 codepoints;
    u32 bytes;
} PasteRoom;

// Codepoints and bytes a paste may add once the clamped selection is replaced.
static PasteRoom paste_room(const FlTextInputState* state, const FlTextInputConfig* cfg) {
    const SelectionBounds sel = clamped_selection(state);
    const u32 kept_bytes = state->buffer_length - (u32)(sel.end - sel.start);
    const u32 byte_room = TEXT_BUFFER_MAX_LENGTH > kept_bytes ? (TEXT_BUFFER_MAX_LENGTH - kept_bytes) : 0;

    if (cfg->max_length == 0) {
        return (PasteRoom) { .codepoints = UINT32_MAX, .bytes = byte_room };
    }
    const FlString prefix = { .data = state->buffer, .length = (u64)sel.start, .is_static = 0 };
    const FlString suffix
        = { .data = state->buffer + sel.end, .length = (u64)(state->buffer_length - (u32)sel.end), .is_static = 0 };
    const u64 kept_cps = utf8_codepoint_count(prefix) + utf8_codepoint_count(suffix);
    const u32 cp_room = cfg->max_length > kept_cps ? (u32)(cfg->max_length - kept_cps) : 0;
    return (PasteRoom) { .codepoints = cp_room, .bytes = byte_room };
}

static bool allow_utf8_seq(const char* seq, u32 seq_len, FlString allowed_chars) {
    if (allowed_chars.length == 0) {
        return true;
    }
    if (allowed_chars.length < seq_len) {
        return false;
    }
    for (u64 i = 0; i + seq_len <= allowed_chars.length; i++) {
        if (memcmp(allowed_chars.data + i, seq, seq_len) == 0) {
            return true;
        }
    }
    return false;
}

typedef struct FilterOut {
    char* data;
    u32 count;
    u32 cp_count;
    PasteRoom room;
} FilterOut;

// Advance past one UTF-8 sequence starting at text[i]; returns 0 to stop when it does not fit in room.
static u64 filter_utf8_step(FlString text, u64 i, FlString allowed_chars, FilterOut* out) {
    const u32 seq_len = utf8_valid_seq_len(text.data + i, text.length - i);
    if (seq_len == 0) {
        return 1;
    }
    if (!allow_utf8_seq(text.data + i, seq_len, allowed_chars)) {
        return seq_len;
    }
    if (out->cp_count >= out->room.codepoints || out->room.bytes - out->count < seq_len) {
        return 0;
    }
    memcpy(out->data + out->count, text.data + i, seq_len);
    out->count += seq_len;
    out->cp_count++;
    return seq_len;
}

static bool filter_has_room(const FilterOut* out) {
    return out->cp_count < out->room.codepoints && out->count < out->room.bytes;
}

// Copy the characters of text that pass the allow-list into out, stopping at room. Returns the bytes copied.
static u32 filter_text(FlString text, FlString allowed_chars, char* out_data, PasteRoom room) {
    FilterOut out = { .data = out_data, .count = 0, .cp_count = 0, .room = room };
    u64 i = 0;
    while (i < text.length && filter_has_room(&out)) {
        if ((u8)text.data[i] < 0x80u) {
            if (text_buffer_filter_char(text.data[i], allowed_chars)) {
                out.data[out.count++] = text.data[i];
                out.cp_count++;
            }
            i++;
            continue;
        }
        const u64 step = filter_utf8_step(text, i, allowed_chars, &out);
        if (step == 0) {
            break;
        }
        i += step;
    }
    return out.count;
}

static void clamp_editor_bounds(FlTextInputState* state) {
    STB_TexteditState* st = STB_STATE(state);
    const int len = (int)state->buffer_length;
    st->cursor = clamp(st->cursor, 0, len);
    st->select_start = clamp(st->select_start, 0, len);
    st->select_end = clamp(st->select_end, 0, len);
}

bool ui_text_input_paste(FlTextInputState* state, const FlTextInputConfig* cfg, FlString text) {
    if (text.length == 0) {
        return false;
    }

    clamp_editor_bounds(state);
    arena_scratch_auto(temp);
    char* accepted = arena_alloc_array(temp.arena, char, text.length);
    const u32 accepted_length = filter_text(text, cfg->allowed_chars, accepted, paste_room(state, cfg));
    if (accepted_length == 0) {
        return false;
    }

    if (stb_textedit_paste(state, state->stb_state, accepted, (int)accepted_length) == 0) {
        return false;
    }
    state->cursor_blink_t = 0.0f;
    return true;
}
