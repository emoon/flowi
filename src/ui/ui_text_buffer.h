#pragma once

#include <core/arena.h>
#include <core/memory.h>
#include <core/string.h>
#include <core/utf8.h>
#include <ctype.h>
#include <limits.h>

// Character filtering and arena-backed buffer growth shared by the text-input widget
// (ui_text_input.c) and the on-screen virtual keyboard (ui_virtual_keyboard.c).

// stb_textedit uses signed int positions; cap length so capacity + slack and cursor stay in range.
#define TEXT_BUFFER_MAX_LENGTH ((u32)(INT_MAX - 64))

// Decide whether a character may be inserted into a text buffer.
//
// With no explicit allow-list, printable characters and '\t' are permitted; '\n' and '\r' are rejected.
// When allowed_chars is non-empty it is treated as an exact allow-list: only characters present
// in it pass, regardless of the rule above.

static inline bool text_buffer_filter_char(char c, FlString allowed_chars) {
    if (allowed_chars.length == 0) {
        return isprint((unsigned char)c) || c == '\t';
    }

    for (u64 i = 0; i < allowed_chars.length; i++) {
        if (c == allowed_chars.data[i]) {
            return true;
        }
    }
    return false;
}

// Grow an arena-backed text buffer so it can hold at least min_capacity bytes.
//
// No-op when the buffer already has room. Otherwise it grows by capacity-doubling with a 256-byte
// floor, clamped up to min_capacity if doubling is still too small, and copies the first length
// existing bytes into the new allocation. *buffer and *capacity are updated in place; callers do
// their own write.

static inline void text_buffer_grow(FlArena* arena, char** buffer, u32* capacity, u32 length, u32 min_capacity) {
    if (*capacity >= min_capacity) {
        return;
    }

    u64 doubled = (u64)(*capacity) * 2;
    u32 new_capacity = doubled > UINT32_MAX ? UINT32_MAX : (u32)doubled;
    if (new_capacity < 256) {
        new_capacity = 256;
    }
    if (new_capacity < min_capacity) {
        new_capacity = min_capacity;
    }

    char* new_buffer = arena_alloc_array(arena, char, new_capacity);
    if (length > 0) {
        memory_copy(new_buffer, new_capacity, *buffer, length);
    }
    *buffer = new_buffer;
    *capacity = new_capacity;
}

// Copy text into arena for frame rendering; in password_mode, emit one UTF-8 bullet per codepoint.
static inline FlString text_buffer_display_copy(FlArena* arena, FlString text, bool password_mode) {
    if (text.length == 0) {
        return string_empty();
    }
    if (!password_mode) {
        return fl_string_copy(arena, text);
    }
    const u64 count = utf8_codepoint_count(text);
    const u64 byte_len = count * 3;
    char* buf = arena_alloc_array(arena, char, byte_len);
    for_count(i, count) {
        buf[i * 3 + 0] = (char)0xE2;
        buf[i * 3 + 1] = (char)0x80;
        buf[i * 3 + 2] = (char)0xA2;
    }
    return (FlString) { .data = buf, .length = byte_len, .is_static = 0 };
}
