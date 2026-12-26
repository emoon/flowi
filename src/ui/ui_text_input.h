#pragma once

// Text input widget (internal API).
//
// Single-line editing built on stb_textedit.h: cursor + blink, selection (mouse drag, shift+arrows),
// clipboard, undo/redo, horizontal scrolling, placeholder text and a character counter.

#include <core/core.h>
#include <core/string.h>
#include <flowi/ui/signal.h>        // @generated FlSignal (api_gen)
#include <flowi/ui/widget_config.h> // @generated FlTextInputConfig (api_gen)
#include <ui/ui_types.h>
#include <stdbool.h>

// Include stb_textedit in header-only mode to get type definitions
#define STB_TEXTEDIT_CHARTYPE char
#define STB_TEXTEDIT_POSITIONTYPE int
#include "stb_textedit.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct FlArena FlArena;
typedef struct FlUiCtx FlUiCtx;

typedef struct TextInputSavedText {
    char* data;
    u32 capacity;
    u32 length;
    bool valid;
} TextInputSavedText;

// Editor state; the public API declares FlTextInputState opaquely.
struct FlTextInputState {
    void* stb_state;
    char* buffer;
    u32 buffer_capacity;
    u32 buffer_length;
    TextInputSavedText snapshot;
    TextInputSavedText last_synced;
    f32 cursor_blink_t;
    f32 scroll_offset_x;
    f32 target_scroll_x;
    bool was_focused_last_frame;
    bool has_shown;
    u64 last_shown_frame;
    u64 focus_gained_frame;
    bool focus_requested;
    bool select_all_requested;
    bool focused_sync_armed;
    bool buffer_mutated;
    FlUiCtx* vk_ctx;
    FlArena* arena;
};

// Initialize text input state (call once before first use)
void ui_text_input_init(FlTextInputState* state, FlArena* arena);

// Create a handle backed by its own arena; capacity is the requested initial buffer size in bytes (a built-in
// floor applies for small values). Pair with ui_text_input_destroy.
FlTextInputState* ui_text_input_create(uint32_t capacity);

// Free a handle from ui_text_input_create along with its arena. No-op on nullptr.
void ui_text_input_destroy(FlTextInputState* state);

bool ui_text_input_set_text(FlTextInputState* state, FlString text);

FlString ui_text_input_get_text(const FlTextInputState* state);

void ui_text_input_clear(FlTextInputState* state);

// Focus the field the next time ui_text_input shows it, with the whole text selected when select_all is set.
void ui_text_input_request_focus(FlTextInputState* state, bool select_all);

// Insert text at the caret, replacing the selection. Characters cfg rejects are dropped and the rest is cut to fit
// cfg->max_length. Returns false, leaving the buffer and selection untouched, when nothing is left to insert.
bool ui_text_input_paste(FlTextInputState* state, const FlTextInputConfig* cfg, FlString text);

// Signal flags:
//   .clicked        - Input was clicked with mouse
//   .focused        - Input has keyboard focus
//   .hovered        - Mouse is over input
//   .text_changed   - Text was modified this frame
//   .submitted      - User pressed Enter this frame
//   .cancelled      - User pressed ESC this frame
FlSignal ui_text_input(FlString label, FlTextInputState* state, FlTextInputConfig cfg);

#ifdef __cplusplus
}
#endif
