#pragma once

#include <core/math.h>
#include <core/stats.h>
#include <core/string.h>
#include <core/types.h>
#include "ui_ids.h"
#include <vfs/vfs.h>
#include "glyph_outline.h"
#include <flowi/ui/font.h>
#include <flowi/ui/text.h>

// Shared font layer (CONTEXT.md "Font (shared layer)").
//
// Backend-agnostic font handling: FreeType face management, metrics/measurement, shaping, glyph indices, and
// the glyph-outline service. It never rasterizes: a backend realizes coverage itself, from the raster source
// or the glyph outline handed out here.

typedef struct FlFontCache FlFontCache;

// Per-size vertical metrics for a font. count doubles as a readiness flag (0 = font/metrics not ready yet, so
// callers should skip emitting this run for the frame). All distances are 26.6 fixed point.

typedef struct GlyphList {
    int count;
    int ascender;  // baseline to top
    int descender; // baseline to bottom, typically negative
} GlyphList;

typedef enum FontStatus {
    FontStatus_Loading,
    FontStatus_Ready,
    FontStatus_Failed,
} FontStatus;

// Raster source: the upstream input a backend needs to realize a font's glyphs itself, which is the FreeType
// file bytes or the built-in default font's scale.

typedef enum FlFontRasterKind {
    FlFontRasterKind_None,     // Unknown / not loaded
    FlFontRasterKind_FreeType, // FreeType file bytes
    FlFontRasterKind_Default,  // Built-in 8x8 default font (microknight), realized backend-side
} FlFontRasterKind;

typedef struct FlFontRasterSource {
    FlFontRasterKind kind;
    const u8* font_data; // FreeType: file bytes (valid for the cache lifetime)
    i64 font_data_size;  // FreeType: byte count
    u16 default_scale;   // Default: integer scale of the 8x8 built-in font
} FlFontRasterSource;

FlFontCache* font_cache_new(struct FlArena* arena);
void font_cache_destroy(FlFontCache* self);
void font_cache_update(FlFontCache* self);
void font_cache_set_pixel_aspect(FlFontCache* self, float pixel_aspect);
float font_cache_get_pixel_aspect(const FlFontCache* self);
StatsRegistry* font_cache_stats(FlFontCache* self);
FlFontId font_cache_load_font(FlFontCache* self, FlVfsMount* mount, FlString relative_path, u16 font_size);
// Load a FreeType font from memory. The bytes are copied; the face is ready synchronously.
FlFontId font_cache_load_font_memory(FlFontCache* self, const u8* data, i64 size, u16 font_size);
bool font_cache_load_fallback(FlFontCache* self, FlVfsMount* mount, FlString relative_path);
// Designate an already-loaded font as the fallback face; font_cache_load_fallback calls this after loading.
void font_cache_set_fallback_font(FlFontCache* self, FlFontId font_id);
bool font_cache_is_fallback_font(FlFontCache* self, FlFontId font_id);
FlFontId font_cache_load_default_font(FlFontCache* self, u16 scale);
u16 font_cache_default_font_scale(u16 pixel_size);
// Pump I/O until the font leaves FontStatus_Loading. No timeout: a missing or unreadable file resolves to
// FontStatus_Failed, so the wait always terminates.
void font_cache_wait_loaded(FlFontCache* self, FlFontId id);
// Pump I/O until no font is still loading, then return whether all succeeded. Waits on metrics-readiness only;
// glyph rasterization stays render-when-ready.
bool font_cache_ensure_all_loaded(FlFontCache* self);
FontStatus font_cache_get_font_status(FlFontCache* self, FlFontId font_id);
Vec2 font_cache_get_text_size(FlFontCache* self, FlString text, FlFontId font_id, u16 font_size);
GlyphList font_cache_get_glyph_list(FlFontCache* self, FlFontId font_id, u16 font_size);
int font_cache_get_glyph_advance(FlFontCache* self, FlFontId font_id, u16 font_size, u32 codepoint);
int font_cache_get_size(FlFontCache* self, FlFontId font_id);

// Atlas-size quantization, shared so a backend rasterizes at the same size the shared layer measures at.
u16 font_cache_quantize_size(u16 size);

// Quarter-pixel size key for the fractional-size text path (single-line measurement and painter styled
// draw): round(size × 4), so 7.5/9.5/10.5px chrome text resolves exactly.
u16 font_cache_quantize_size_q4(float size);

// The whole-px layout path expressed as a quarter-px key: atlas-bucket quantize first, then scale into the
// quarter-px key space. This is how every whole-px size enters the q4-keyed text pipeline.
u16 font_cache_whole_px_to_q4(u16 font_size);

// The inverse for backends whose rasterizer works in whole pixels: round a quarter-px key to the nearest
// whole px, never below 1. Keys formed by font_cache_whole_px_to_q4 come back as their already-bucketed size
// (quantize exactly once; do not re-bucket the result).
u16 font_cache_q4_to_whole_px(u16 size_q4);

// Physical font size in fractional px with an 8px legibility floor when downscaling (text_scale < 1.0)
// and safe u16 saturation.
static inline float ui_scale_font_px_f(float authored_size, float text_scale) {
    if (!(authored_size > 0.0f)) {
        return 0.0f;
    }
    const float min_px = text_scale < 1.0f ? (authored_size < 8.0f ? authored_size : 8.0f) : 1.0f;
    const float scaled = authored_size * text_scale;
    const float clamped = scaled > min_px ? scaled : min_px;
    return clamped >= (float)UINT16_MAX ? (float)UINT16_MAX : clamped;
}

// Whole-pixel physical font size with the same 8px downscale floor and safe u16 saturation.
static inline u16 ui_scale_font_px(u16 authored_size, float text_scale) {
    if (authored_size == 0) {
        return 0;
    }
    const float scaled = ui_scale_font_px_f((float)authored_size, text_scale) + 0.5f;
    return scaled >= (float)UINT16_MAX ? UINT16_MAX : (u16)scaled;
}

// Physical letter spacing in px: scales with text_scale and pixel_aspect so horizontal glyph gaps match
// anisotropic glyph advances.
static inline float ui_scale_letter_spacing(float letter_spacing, float text_scale, float pixel_aspect) {
    return letter_spacing * text_scale * pixel_aspect;
}

// Resolve a styled font size to physical pixels: font_size <= 0 falls back to the font's load size (the
// same rule font_cache_measure_text and font_cache_get_font_metrics apply), then applies ui_scale_font_px_f
// (scale multiplication, 8px downscale floor / 1px minimum, and UINT16_MAX cap). Load sizes are authored
// (never pre-scaled). 0 when the font is unknown or the resolved size is unusable.
float font_cache_resolve_size_px(FlFontCache* self, FlFontId font_id, float font_size, float scale);

// Whether the font's metrics are ready. This is the same gate every measurement entry point applies, exposed so a
// draw path can skip silently while a font is still loading instead of logging per frame.
bool font_cache_metrics_ready(FlFontCache* self, FlFontId font_id);

// Cached advance (26.6) at a quarter-px size key. Never claims the dense ASCII row (that belongs to the
// whole-px layout/measure path); fractional keys are cached in the per-face hashmap, still O(1) once warm.
int font_cache_get_glyph_advance_q4(FlFontCache* self, FlFontId font_id, u16 size_q4, u32 codepoint);

// Single-line measurement at a fractional size (quarter-pixel quantized). Width is the laid-out width of
// the text plus letter_spacing between glyphs only (n−1 gaps, no trailing gap); vertical fields
// are the line metrics at the quantized size. font_size <= 0 falls back to the font's load size.
// Unknown/unready fonts return zeroed metrics (with a log); missing glyphs measure via the
// fallback face, same as rendering.
FlTextMetrics font_cache_measure_text(FlFontCache* self, FlString text, FlTextStyle style);

// Hit testing on the line font_cache_measure_text measures, with the same style. A font that is unknown or not ready
// gives 0. The offsets are bytes of `text`.
u32 font_cache_x_to_offset(FlFontCache* self, FlString text, FlTextStyle style, float x);
// Same as font_cache_x_to_offset, comparing x against glyph boundaries divided by scale_x (<= 0 means 1.0).
u32 font_cache_x_to_offset_scaled(FlFontCache* self, FlString text, FlTextStyle style, float x, float scale_x);
float font_cache_offset_to_x(FlFontCache* self, FlString text, FlTextStyle style, u32 offset);

typedef struct FlShapedGlyph {
    FlFontId font;
    u32 glyph_index;
    i32 x;
    i32 y;
    // The UTF-8 byte offset in the shaped string of the first codepoint this glyph stands for. A ligature takes the
    // offset of its first codepoint; glyphs from one codepoint share its offset.
    u32 byte_offset;
} FlShapedGlyph;

typedef struct FlShapedRun {
    const FlShapedGlyph* glyphs;
    u32 count;
    i64 width;
} FlShapedRun;

FlShapedRun font_cache_shape_run(FlFontCache* self, FlFontId font_id, u16 size_q4, FlString text);

// One line of text and how its tabs are laid out: each tab moves the pen to the next multiple of `tab_width` space
// advances, counted from the start of the string. A non-positive, non-finite, or overflowing `tab_width` leaves
// tabs as shaped.
typedef struct TabbedLine {
    FlString text;
    float tab_width;
} TabbedLine;

// font_cache_shape_run with the tabs of `line` laid out. The glyphs are valid until the next shaping call.
FlShapedRun font_cache_shape_line(FlFontCache* self, FlFontId font_id, u16 size_q4, TabbedLine line);

bool font_cache_is_fixed_pitch(FlFontCache* self, FlFontId font_id);

// String-independent vertical metrics only (ascent, descent, line_height; advance is 0).
FlFontMetrics font_cache_get_font_vmetrics(FlFontCache* self, FlFontId font_id, float font_size);

// String-independent metrics at a fractional size (quarter-pixel quantized), for stable
// vertical centering of dynamic readouts and fixed-pitch cell sizing. font_size <= 0 falls back
// to the font's load size. Unknown/unready fonts return zeroed metrics (with a log).
FlFontMetrics font_cache_get_font_metrics(FlFontCache* self, FlFontId font_id, float font_size);

// The glyph index from the face's character map (0 = missing / not ready / not a FreeType face).
u32 font_cache_get_glyph_index(FlFontCache* self, FlFontId font_id, u32 codepoint);

// One codepoint resolved to the face that actually maps it: the primary font, or the fallback face when the
// primary's cmap has no entry, the same decision the advance path applies internally.
// font is the primary id and glyph_index 0 when neither face maps the codepoint (the caller gets .notdef).
typedef struct FontGlyphRef {
    FlFontId font;   // face the index belongs to
    u32 glyph_index; // index within that face (0 = missing / not ready / not a FreeType face)
} FontGlyphRef;

FontGlyphRef font_cache_resolve_glyph(FlFontCache* self, FlFontId font_id, u32 codepoint);
// Glyph outline (CONTEXT.md "Glyph Outline"): the vector form of one glyph, fetched from FreeType without
// rasterizing. Coordinates are float pixels at the loaded size, y-up, relative to the pen position on the baseline.
// Segments are a closed-contour soup: every contour's closing edge is materialized as a Line segment.
// The outline is loaded light-hinted (FT_LOAD_TARGET_LIGHT) at the quarter-px size key size_q4 (whole-px callers
// convert with font_cache_whole_px_to_q4). Segments are allocated from arena; returns false when the font is
// unknown, not ready, not a FreeType face, or the glyph fails to load.
bool font_cache_get_glyph_outline(FlFontCache* self, FlFontId font_id, u16 size_q4, u32 glyph_id, struct FlArena* arena,
                                  FlGlyphOutline* out);

// Raster source access. Returns false if the font id is unknown or the font is not ready yet.
bool font_cache_get_raster_source(FlFontCache* self, FlFontId font_id, FlFontRasterSource* out);

// FreeType horizontal DPI for a validated pixel_aspect > 0 (vertical DPI is always 72).
static inline u32 font_cache_horz_dpi(float pixel_aspect) {
    const float dpi = 72.0f * pixel_aspect + 0.5f;
    return dpi >= 1.0f ? (u32)dpi : 72u;
}

// Test seam, nullptr in production: invoked on the main thread right before FT_Done_Face in font_cache_destroy.
extern void (*g_font_cache_test_before_destroy_face)(FlFontId id);
