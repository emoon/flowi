#include "ui_text_edit.h"
#include <core/arena.h>
#include <core/memory.h>
#include <flowi/ui/text_input.h>
#include "font_cache.h"
#include "ui_private.h"
#include "ui_text_buffer.h"
#include <ctype.h>
#include <limits.h>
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
    const float text_scale = ctx->text_scale > 0.0f ? ctx->text_scale : 1.0f;
    return ui_scale_font_px((u16)size, text_scale);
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

static int STB_TEXTEDIT_INSERTCHARS(FlTextInputState* state, int pos, const STB_TEXTEDIT_CHARTYPE* new_text, int len) {
    u32 new_length = state->buffer_length + len;
    text_buffer_grow(state->arena, &state->buffer, &state->buffer_capacity, state->buffer_length, new_length);

    if (pos < (int)state->buffer_length) {
        memmove(state->buffer + pos + len, state->buffer + pos, state->buffer_length - pos);
    }
    memory_copy(state->buffer + pos, state->buffer_capacity - pos, new_text, len);
    state->buffer_length += len;

    return 1;
}

static void STB_TEXTEDIT_DELETECHARS(FlTextInputState* state, int pos, int len) {
    if (pos < 0 || pos + len > (int)state->buffer_length) {
        return;
    }

    memmove(state->buffer + pos, state->buffer + pos + len, state->buffer_length - pos - len);
    state->buffer_length -= len;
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

FlTextInputState* ui_text_input_create(uint32_t capacity) {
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

void ui_text_input_destroy(FlTextInputState* state) {
    if (state) {
        fl_arena_destroy(state->arena);
    }
}

// Reset stb undo/redo history and collapse the cursor and selection to one position.
static void reset_editor_state(FlTextInputState* state, int pos) {
    if (!state->stb_state) {
        return;
    }
    stb_textedit_initialize_state(STB_STATE(state), 1);
    STB_STATE(state)->cursor = pos;
    STB_STATE(state)->select_start = pos;
    STB_STATE(state)->select_end = pos;
}

// stb_textedit uses signed int positions; cap length so capacity + slack and cursor stay in range.
static const u64 s_max_text_length = (u64)(INT_MAX - 64);

static bool text_input_has_buffer(const FlTextInputState* state) {
    return state && state->buffer;
}

static bool text_fits_editor(FlString text) {
    if (text.length > s_max_text_length) {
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
    saved_text_store(state->arena, &state->snapshot, ui_text_input_get_text(state));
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
    const FlString text = ui_text_input_get_text(state);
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
    if (fl_string_equals(ui_text_input_get_text(state), text)) {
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

FlString ui_text_input_get_text(const FlTextInputState* state) {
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

void ui_text_edit_key(FlTextInputState* state, u32 key) {
    select_utf8_char_for_delete(state, key & ~(u32)STB_TEXTEDIT_K_SHIFT);
    stb_textedit_key(state, state->stb_state, key);
    snap_cursor_to_utf8_boundary(state, key);
    state->cursor_blink_t = 0.0f;
}

void ui_text_edit_select_all(FlTextInputState* state) {
    STB_STATE(state)->select_start = 0;
    STB_STATE(state)->select_end = (int)state->buffer_length;
    STB_STATE(state)->cursor = (int)state->buffer_length;
}

FlString ui_text_edit_selection(const FlTextInputState* state) {
    const int a = STB_STATE(state)->select_start;
    const int b = STB_STATE(state)->select_end;
    const int start = min(a, b);
    return (FlString) { .data = state->buffer + start, .length = (u64)(max(a, b) - start), .is_static = 0 };
}

void ui_text_edit_cut(FlTextInputState* state) {
    stb_textedit_cut(state, state->stb_state);
    state->cursor_blink_t = 0.0f;
}

// Bytes a paste may add: unlimited without a max_length, otherwise the room left once the selection is replaced.
static u32 paste_room(const FlTextInputState* state, const FlTextInputConfig* cfg) {
    if (cfg->max_length == 0) {
        return UINT32_MAX;
    }
    const u32 kept = state->buffer_length - (u32)ui_text_edit_selection(state).length;
    return cfg->max_length > kept ? cfg->max_length - kept : 0;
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
    u32 room;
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
    if (out->room - out->count < seq_len) {
        return 0;
    }
    memcpy(out->data + out->count, text.data + i, seq_len);
    out->count += seq_len;
    return seq_len;
}

// Copy the characters of text that pass the allow-list into out, stopping at room. Returns the count copied.
static u32 filter_text(FlString text, FlString allowed_chars, char* out_data, u32 room) {
    FilterOut out = { .data = out_data, .count = 0, .room = room };
    u64 i = 0;
    while (i < text.length && out.count < out.room) {
        if ((u8)text.data[i] < 0x80u) {
            if (text_buffer_filter_char(text.data[i], allowed_chars)) {
                out.data[out.count++] = text.data[i];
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

bool ui_text_input_paste(FlTextInputState* state, const FlTextInputConfig* cfg, FlString text) {
    if (text.length == 0) {
        return false;
    }

    arena_scratch_auto(temp);
    char* accepted = arena_alloc_array(temp.arena, char, text.length);
    const u32 accepted_length = filter_text(text, cfg->allowed_chars, accepted, paste_room(state, cfg));
    if (accepted_length == 0) {
        return false;
    }

    stb_textedit_paste(state, state->stb_state, accepted, (int)accepted_length);
    state->cursor_blink_t = 0.0f;
    return true;
}
