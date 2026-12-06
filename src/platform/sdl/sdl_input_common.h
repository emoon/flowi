#pragma once

// Shared SDL event translation + input-device state: the SDL->Fl event pump (keyboard, text, mouse, wheel,
// gamepad, window events) and the per-window OS mechanics (system-cursor cache, relative-mouse mode, warp) the SDL
// window backend delegates to.

#if BACKEND_USE_SDL

#include "../input_types.h"
#include "sdl_gamepads.h"
#include <SDL.h>

typedef struct SdlInputCommon {
    SdlGamepads gamepads;

    // Relative-mouse mode (a hidden drag). While true, motion is delivered as raw FlMouseEvent_Relative_Motion
    // deltas rather than absolute FlMouseEvent_Move, and SDL has hidden + unbounded the cursor.
    bool relative_mouse_mode;

    // Multiplier from SDL mouse coordinates to the host's UI, set by a host that owns its window. 0 derives it from
    // the event's window (drawable size over window size).
    float mouse_scale;

    // Optional host render dimensions: when the SDL renderer uses SDL_RenderSetLogicalSize with a non-square preview
    // aspect (e.g. 640x480 presenting a 640x240 framebuffer), mouse coordinates map from SDL logical size to these.
    float render_width;
    float render_height;

    // The window whose close counts as a quit (0 for any window).
    u32 quit_window_id;

    // Set once SDL_QUIT or a window close has been seen; the embedded pump reads and clears it.
    bool quit_requested;

    // System cursors, created lazily and cached by shape.
    SDL_Cursor* system_cursors[FlCursorShape_Count];
} SdlInputCommon;

// Zero the device state and open any already-connected controllers. The caller is responsible for having
// brought up the SDL event + game-controller subsystems. A raw_pads sink with a fn takes the gamepad events
// instead of the contexts; a zeroed one leaves them with the contexts.
void sdl_input_common_init(SdlInputCommon* self, SdlPadSink raw_pads);

// Multi-window pump: drain the shared SDL queue once and demux each window-addressed event to its window's context
// by SDL windowID, window_ids[i] pairing with contexts[i]. Non-window-addressed events (SDL_QUIT, gamepad) and any
// id with no live match route to the main window (contexts[0]); callers always pass the main window as index 0.
void sdl_input_common_pump_multi(SdlInputCommon* self, const u32* window_ids, FlUiCtx** contexts, int count);

// Per-frame cursor + hidden-drag mechanics, flushed by the host each frame.
void sdl_input_common_set_cursor(SdlInputCommon* self, FlCursor cursor);
void sdl_input_common_set_cursor_visible(bool visible);
void sdl_input_common_set_relative_mouse_mode(SdlInputCommon* self, bool enabled);
// Warp the OS cursor to (x, y) in the given window's coordinates; a nullptr window targets the mouse-focus window.
void sdl_input_common_warp_mouse(SDL_Window* window, float x, float y);

// Close gamepad handles and free the cached cursors.
void sdl_input_common_destroy(SdlInputCommon* self);

#endif // BACKEND_USE_SDL
