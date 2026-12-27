#include "ui.h"
#include <core/log.h>
#include "font_cache.h"
#include "ui_private.h"
#include <flowi/ui/font.h>

void fl_font_style_register(FlFontId font_id, FlFontStyle style) {
    if (style < 0 || style >= FontStyle_Count) {
        log_error("Trying to register a style outside of bounds! skipping");
        return;
    }

    g_ui_ctx->font_styles[style] = font_id;
}

void fl_font_style_set(FlFontStyle style) {
    if (style < 0 || style >= FontStyle_Count) {
        log_error("Trying to register a style outside of bounds! skipping");
        return;
    }

    g_ui_ctx->active_font = g_ui_ctx->font_styles[style];
}

void fl_font_set(FlFontId id) {
    g_ui_ctx->active_font = id;
}

// A file font's handle carries the authored size; text_scale is multiplied in on use (fl_text_styled, the
// painter). 0 means the default size; 8px is the floor.
static u16 authored_font_size(u16 default_size) {
    u16 size = default_size != 0 ? default_size : 28;
    return size < 8 ? 8 : size;
}

FlFontId fl_font_load_mount(FlVfsMount* mount, FlString relative_path, uint16_t default_size) {
    return font_cache_load_font(g_ui_ctx->shared->font_cache, mount, relative_path, authored_font_size(default_size));
}

FlFontId fl_font_load(FlString path, uint16_t default_size) {
    FlVfsMount* mount = ui_get_asset_mount();
    if (mount == nullptr) {
        return FONT_ID_INVALID;
    }
    return fl_font_load_mount(mount, path, default_size);
}

bool fl_font_load_fallback(FlVfsMount* mount, FlString relative_path) {
    return font_cache_load_fallback(g_ui_ctx->shared->font_cache, mount, relative_path);
}

void ui_font_wait_load(FlFontId font_id) {
    font_cache_wait_loaded(g_ui_ctx->shared->font_cache, font_id);
}

bool fl_font_is_loaded(FlFontId id) {
    return font_cache_get_font_status(g_ui_ctx->shared->font_cache, id) == FontStatus_Ready;
}

uint16_t fl_font_get_size(FlFontId font) {
    FlUiCtx* self = g_ui_ctx;
    FlFontCache* cache = self->shared->font_cache;
    FlFontId resolved = ui_resolve_font_id(self, font);
    if (!font_cache_metrics_ready(cache, resolved)) {
        return 0;
    }
    return (uint16_t)font_cache_get_size(cache, resolved);
}

bool fl_font_is_fixed_pitch(FlFontId font) {
    FlUiCtx* self = g_ui_ctx;
    return font_cache_is_fixed_pitch(self->shared->font_cache, ui_resolve_font_id(self, font));
}

FlFontMetrics fl_font_metrics(FlFontId font, float size) {
    FlUiCtx* self = g_ui_ctx;
    const float scale_x = ui_scale_x(self);
    const float scale_y = ui_scale_y(self);
    const FlFontId resolved = ui_resolve_font_id(self, font);
    const float size_px = font_cache_resolve_size_px(self->shared->font_cache, resolved, size, self->text_scale);
    FlFontMetrics m = font_cache_get_font_metrics(self->shared->font_cache, resolved, size_px);
    m.ascent /= scale_y;
    m.descent /= scale_y;
    m.line_height /= scale_y;
    m.advance /= scale_x;
    return m;
}

// Pump I/O until every kicked-off font has its metrics ready (or failed), so setup can load several fonts and
// sync once before the first rendered frame. Returns false if any font failed to load.

bool fl_font_ensure_loaded(void) {
    return font_cache_ensure_all_loaded(g_ui_ctx->shared->font_cache);
}

FlFontId fl_font_load_default(u16 default_size) {
    FlFontCache* cache = g_ui_ctx->shared->font_cache;
    return font_cache_load_default_font(cache, font_cache_default_font_scale(default_size));
}
