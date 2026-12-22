#include "../clipboard.h"

#if BACKEND_USE_SDL

#include <SDL.h>
#include <stdlib.h>
#include <string.h>

FlString backend_get_clipboard_text(struct FlArena* arena) {
    if (!SDL_HasClipboardText()) {
        return string_empty();
    }

    char* sdl_text = SDL_GetClipboardText();
    if (!sdl_text) {
        return string_empty();
    }

    FlString text = fl_string_copy(arena, string_from_cstr(sdl_text));
    SDL_free(sdl_text);
    return text;
}

static bool has_invalid_clipboard_bytes(FlString text) {
    if (text.length == 0) {
        return false;
    }
    if (text.data == nullptr) {
        return true;
    }
    return memchr(text.data, '\0', text.length) != nullptr;
}

bool backend_set_clipboard_text(FlString text) {
    if (!SDL_WasInit(SDL_INIT_VIDEO)) {
        return false;
    }
    if (has_invalid_clipboard_bytes(text)) {
        return false;
    }

    // SDL takes a null-terminated string.
    char* temp = malloc(text.length + 1);
    if (!temp) {
        return false;
    }

    if (text.length > 0) {
        memcpy(temp, text.data, text.length);
    }
    temp[text.length] = '\0';

    int result = SDL_SetClipboardText(temp);
    free(temp);

    return result == 0;
}

#endif // BACKEND_USE_SDL
