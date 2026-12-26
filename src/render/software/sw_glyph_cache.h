#pragma once

#include <core/types.h>
#include <ui/ui_ids.h>

// Software glyph realization.
//
// The software backend's private glyph cache: it takes the shared font layer's raster source (FreeType bytes,
// a bitmap descriptor, or the built-in default font) and rasterizes glyphs to sized coverage bitmaps, with a
// job-threaded per-size atlas. FreeType's hinted grayscale/LCD rasterizer is called here and never in
// the shared ui/ font layer.

struct FlArena;
struct FlFontCache;

// Rasterization target: grayscale or LCD sub-pixel coverage.

typedef enum FontRenderMode {
    FontRenderMode_Grayscale,
    FontRenderMode_LCD,
} FontRenderMode;

// A realized glyph: sized coverage bitmap(s) plus positioning.

typedef struct Glyph {
    // Only r is set if the glyph is grayscale
    u8* bitmap_data_r;
    u8* bitmap_data_g;
    u8* bitmap_data_b;

    // Positioning data (26.6 fractional pixels)
    int advance_x;
    int bearing_x; // Horizontal offset from pen to glyph origin
    int bearing_y; // Vertical offset from pen to glyph origin

    // Metrics data (26.6 fractional pixels)
    int height_metrics; // Typographic height for text sizing

    i16 pixel_width; // Displayed width in pixels (planar LCD stores 1 byte per pixel per plane)
    i16 width;       // Bitmap row stride in bytes (equals pixel_width for planar gray and LCD)
    i16 height;
} Glyph;

typedef struct SwGlyphCache SwGlyphCache;

// Create a SW glyph cache bound to the shared font layer. shared provides face management, metrics, and the
// raster source for each font id.
SwGlyphCache* sw_glyph_cache_new(struct FlArena* arena, struct FlFontCache* shared, FontRenderMode render_mode);
void sw_glyph_cache_destroy(SwGlyphCache* self);

// Advance the cache's frame clock and reclaim any evicted atlas arenas kept alive for the previous frame's
// draw commands. Main thread only; call once per frame before emitting text commands.
void sw_glyph_cache_begin_frame(SwGlyphCache* self);

// Resolve a (font, size, glyph index) to a realized coverage glyph, rasterizing/caching on demand. font_size is
// the exact whole-px raster size and glyph_index is an index in that font. Returns nullptr if the font is
// unknown, not ready, or the glyph is unavailable (index 0 included). The returned pointer stays valid until
// the next sw_glyph_cache_begin_frame or sw_glyph_cache_destroy call.
//
// Main thread only: on-demand rasterization and lazy face creation use the cache's own FreeType library,
// which has no internal locking.
const Glyph* sw_glyph_cache_get(SwGlyphCache* self, FlFontId font_id, u16 font_size, u32 glyph_index);

// Return whether an atlas for (font_id, font_size) is currently resident in the cache.
bool sw_glyph_cache_has_atlas(const SwGlyphCache* self, FlFontId font_id, u16 font_size);
