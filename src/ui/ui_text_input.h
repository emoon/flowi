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
    bool has_blurred;
    u64 blurred_frame;
    FlUiCtx* vk_ctx;
    FlArena* arena;
};

// Initialize text input state (call once before first use)
void ui_text_input_init(FlTextInputState* state, FlArena* arena);

bool ui_text_input_set_text(FlTextInputState* state, FlString text);

void ui_text_input_clear(FlTextInputState* state);

// Insert text at the caret, replacing the selection. Characters cfg rejects are dropped and the rest is cut to fit
// cfg->max_length. Returns false, leaving the buffer and selection untouched, when nothing is left to insert.
bool ui_text_input_paste(FlTextInputState* state, const FlTextInputConfig* cfg, FlString text);

#ifdef __cplusplus
}
#endif
