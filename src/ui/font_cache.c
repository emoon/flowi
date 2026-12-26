#include "font_cache.h"
#include "font_shaper.h"
#include "shaped_run_cache.h"
#include "shaped_run_hit.h"
#include "shaped_run_tabs.h"
#include <core/arena.h>
#include <core/hashmap.h>
#include <core/log.h>
#include <core/os/os.h>
#include <core/utf8.h>
#include <math.h>
#include <vfs/vfs.h>
#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_ADVANCES_H
#include FT_OUTLINE_H

// Shared font layer: FreeType face management, async file load, text measurement, per-size vertical metrics, glyph
// advances, and the raster-source hand-off. This layer never rasterizes: coverage bitmaps, atlases, and the
// job-threaded realization live in the SW backend (render/software/sw_glyph_cache.{h,c}).

#define MAX_FONT_FACES 128
#define PRINTABLE_FIRST 0x20
#define PRINTABLE_COUNT 95
#define SHAPED_RUN_CACHE_BYTES MB(4)

void (*g_font_cache_test_before_destroy_face)(FlFontId id) = nullptr;

typedef struct CachedGlyph {
    int advance;
    u16 glyph_index;
    bool fallback;
} CachedGlyph;

typedef struct FontFace {
    FlArena* arena;
    FlFontRasterKind kind;
    FlFontId id;
    _Atomic FontStatus status;
    _Atomic bool load_in_flight;
    FlVfsHandle vfs_handle;
    u16 size; // Nominal size (FreeType: load size; default: 8*scale)

    // FreeType source
    FT_Face metrics_face; // Main thread only, for text measurement
    u8* font_data;        // Font file data, kept so the SW backend can create raster faces
    i64 font_data_size;
    FontShaperFont* shaper_font;

    // Default source
    u16 default_scale;

    // Glyphs by quarter-px size key. ASCII at the active size is a dense row; everything else is in the hashmap,
    // keyed (size_key << 21) | codepoint.
    CachedGlyph ascii_glyphs[128];
    u16 ascii_glyphs_size; // size key the row is valid for; 0 = none
    hashmap(u64, CachedGlyph) glyph_cache;

    bool fixed_pitch;
    hashmap(u64, int) fixed_advances;
} FontFace;

typedef struct FontLoadContext {
    FlFontCache* cache;
    FontFace* face;
    u16 font_size;
} FontLoadContext;

struct FlFontCache {
    FT_Library library;
    // Serializes all access to the FreeType library and its faces (no internal locking): face construction runs on
    // a VFS worker thread, measurement and outlines on the main thread.
    Mutex ft_lock;
    FlArena* arena;
    FontFace faces[MAX_FONT_FACES];
    FontFace* fallback_face;
    int face_count;
    FlFontId next_id;
    FlArena* shape_arena;
    FlArena* tab_arena;
    StatsRegistry* stats;
    FontShaper* shaper;
    ShapedRunCache* shaped_runs;
    float pixel_aspect;
};

FlFontCache* font_cache_new(FlArena* arena) {
    FlFontCache* cache = arena_alloc_zero(arena, FlFontCache);
    cache->next_id = 1;
    cache->pixel_aspect = 1.0f;
    cache->arena = arena_new();
    cache->shape_arena = arena_new();
    cache->tab_arena = arena_new();
    cache->stats = stats_create(cache->arena);
    cache->shaper = font_shaper_new(cache->arena);
    cache->shaped_runs = shaped_run_cache_new(cache->arena, SHAPED_RUN_CACHE_BYTES, cache->stats);
    mutex_init(&cache->ft_lock);
    FT_Init_FreeType(&cache->library);
    return cache;
}

// Quantize font size to reduce atlas proliferation. Shared with the SW glyph realization layer so the metrics
// measured here and the coverage bitmaps it rasterizes agree on a size.
//   < 30px: 2px steps   30-59px: 4px steps   >= 60px: 8px steps

u16 font_cache_quantize_size(u16 size) {
    if (size < 30) {
        return (u16)(((u32)size + 1u) & ~1u); // Round to nearest 2px
    }
    if (size < 60) {
        return (u16)(((u32)size + 2u) & ~3u); // Round to nearest 4px
    }
    u32 quantized = ((u32)size + 4u) & ~7u; // Round to nearest 8px
    return quantized > UINT16_MAX ? (u16)(UINT16_MAX & ~7u) : (u16)quantized;
}

// Quarter-pixel size key for the fractional-size text path: round(size × 4). The same key drives measurement
// and the styled draw so both agree on one FreeType size.

u16 font_cache_quantize_size_q4(float size) {
    if (!(size > 0.0f)) {
        return 0;
    }
    float key = size * 4.0f + 0.5f;
    return key >= 65535.0f ? 65535 : (u16)key;
}

// The whole-px layout path expressed as a quarter-px key: atlas-bucket quantize first, then scale into
// the shared quarter-px key space.
u16 font_cache_whole_px_to_q4(u16 font_size) {
    u32 key = (u32)font_cache_quantize_size(font_size) * 4;
    return key > 65535 ? 65535 : (u16)key;
}

u16 font_cache_q4_to_whole_px(u16 size_q4) {
    u16 px = (u16)((size_q4 + 2) / 4);
    return px < 1 ? 1 : px;
}

// A font file image in memory.
typedef struct FontBytes {
    const void* data;
    i64 size;
} FontBytes;

static bool is_printable_ascii(u8 byte) {
    return byte >= PRINTABLE_FIRST && byte < PRINTABLE_FIRST + PRINTABLE_COUNT;
}

static FT_Fixed unscaled_advance(FT_Face face, u32 codepoint) {
    const FT_UInt index = FT_Get_Char_Index(face, codepoint);
    FT_Fixed advance = 0;
    if (index == 0 || FT_Get_Advance(face, index, FT_LOAD_NO_SCALE, &advance) != 0) {
        return -1;
    }
    return advance;
}

static void detect_fixed_pitch(FontFace* face) {
    const FT_Fixed shared = unscaled_advance(face->metrics_face, PRINTABLE_FIRST);
    bool fixed = shared >= 0;
    for_count(i, PRINTABLE_COUNT) {
        fixed &= unscaled_advance(face->metrics_face, PRINTABLE_FIRST + i) == shared;
    }
    face->fixed_pitch = fixed;
}

// Copy the font file bytes into the face arena and stand up the main-thread metrics face. The bytes are
// owned by the face for its lifetime; FreeType and the SW backend's raster faces read them.
static bool face_init_freetype_from_bytes(FlFontCache* cache, FontFace* face, FontBytes bytes, u16 font_size) {
    face->arena = arena_new();
    face->font_data = arena_alloc_array(face->arena, u8, bytes.size);
    face->font_data_size = bytes.size;
    memcpy(face->font_data, bytes.data, bytes.size);

    // This runs on a VFS worker thread; the lock serializes it against main-thread FreeType use of cache->library.
    mutex_lock(&cache->ft_lock);
    FT_Error error = FT_New_Memory_Face(cache->library, face->font_data, bytes.size, 0, &face->metrics_face);
    if (!error) {
        FT_Set_Pixel_Sizes(face->metrics_face, 0, font_size);
        detect_fixed_pitch(face);
    }
    mutex_unlock(&cache->ft_lock);

    if (error) {
        log_error("Failed to create metrics face: %s", FT_Error_String(error));
        face->status = FontStatus_Failed;
        return false;
    }

    face->shaper_font = font_shaper_font_new(face->arena, face->font_data, face->font_data_size);
    if (face->shaper_font == nullptr) {
        log_warning("kb could not load font %u, its text is laid out unshaped", face->id);
    }

    hashmap_new(&face->glyph_cache, face->arena, 256);
    hashmap_new(&face->fixed_advances, face->arena, 16);

    face->status = FontStatus_Ready;
    return true;
}

static FlVfsData font_load_callback(void* data, i64 size, void* user_data) {
    FontLoadContext* ctx = (FontLoadContext*)user_data;
    FlVfsData result = { .success = false };

    // A failed read calls in with no data; the face must reach a terminal status or pollers wait forever.
    if (!data || size <= 0) {
        ctx->face->status = FontStatus_Failed;
    } else if (face_init_freetype_from_bytes(ctx->cache, ctx->face, (FontBytes) { .data = data, .size = size },
                                             ctx->font_size)) {
        result = (FlVfsData) { .data = nullptr, .size = 0, .success = true };
    }

    atomic_store_explicit(&ctx->face->load_in_flight, false, memory_order_release);
    return result;
}

// Claim the next face slot and stamp the fields every load path sets identically. Returns nullptr when the
// cache is full. A slot stays consumed once claimed, even if the caller's load then fails: the face is left
// at FontStatus_Failed and destroy frees whatever the partial load allocated. FontStatus_Loading is the zero value.

static FontFace* alloc_face(FlFontCache* self, FlFontRasterKind kind, u16 font_size) {
    if (self->face_count >= MAX_FONT_FACES) {
        log_error("Font cache is full, cannot load more fonts");
        return nullptr;
    }

    FontFace* face = &self->faces[self->face_count++];
    *face = (FontFace) {
        .kind = kind,
        .id = self->next_id++,
        .vfs_handle = FL_VFS_HANDLE_INVALID,
        .size = font_size,
    };
    return face;
}

FlFontId font_cache_load_font(FlFontCache* self, FlVfsMount* mount, FlString relative_path, u16 font_size) {
    FontFace* face = alloc_face(self, FlFontRasterKind_FreeType, font_size);
    if (face == nullptr) {
        return FONT_ID_INVALID;
    }

    // Allocated from the cache arena so it outlives this call and reaches the async callback.
    FontLoadContext* ctx = arena_alloc(self->arena, FontLoadContext);
    ctx->cache = self;
    ctx->face = face;
    ctx->font_size = font_size;

    atomic_store_explicit(&face->load_in_flight, true, memory_order_release);
    face->vfs_handle = vfs_mount_read_all(mount, relative_path, .callback = font_load_callback, .user_data = ctx);

    if (face->vfs_handle == FL_VFS_HANDLE_INVALID) {
        atomic_store_explicit(&face->load_in_flight, false, memory_order_relaxed);
        log_error("Failed to start async font load for %S", relative_path);
        face->status = FontStatus_Failed;
        return FONT_ID_INVALID;
    }

    return face->id;
}

// Load a FreeType font from memory: same face shape as the VFS path, ready synchronously.

FlFontId font_cache_load_font_memory(FlFontCache* self, const u8* data, i64 size, u16 font_size) {
    if (data == nullptr || size <= 0) {
        log_error("font_cache_load_font_memory: invalid font data");
        return FONT_ID_INVALID;
    }
    FontFace* face = alloc_face(self, FlFontRasterKind_FreeType, font_size);
    if (face == nullptr) {
        return FONT_ID_INVALID;
    }

    if (!face_init_freetype_from_bytes(self, face, (FontBytes) { .data = data, .size = size }, font_size)) {
        return FONT_ID_INVALID;
    }
    return face->id;
}

bool font_cache_load_fallback(FlFontCache* self, FlVfsMount* mount, FlString relative_path) {
    if (self->fallback_face != nullptr) {
        log_warning("Fallback font already loaded, ignoring new load request");
        return true;
    }

    FlFontId fallback_id = font_cache_load_font(self, mount, relative_path, 16);
    if (fallback_id == FONT_ID_INVALID) {
        log_error("Failed to load fallback font: %S", relative_path);
        return false;
    }

    font_cache_set_fallback_font(self, fallback_id);
    if (self->fallback_face == nullptr) {
        return false;
    }
    log_info("Loaded fallback font: %S", relative_path);
    return true;
}

u16 font_cache_default_font_scale(u16 pixel_size) {
    if (pixel_size == 0) {
        return 2;
    }
    return (u16)clamp((pixel_size + 4) / 8, 1, UINT16_MAX / 8);
}

FlFontId font_cache_load_default_font(FlFontCache* self, u16 scale) {
    FontFace* face = alloc_face(self, FlFontRasterKind_Default, 8 * scale); // Base size is 8x8 pixels
    if (face == nullptr) {
        return FONT_ID_INVALID;
    }

    face->status = FontStatus_Ready;
    face->arena = arena_new();
    face->default_scale = scale;
    face->fixed_pitch = true;

    return face->id;
}

static FontFace* find_face_by_id(FlFontCache* cache, FlFontId font_id) {
    for_count(i, cache->face_count) {
        if (cache->faces[i].id == font_id) {
            return &cache->faces[i];
        }
    }
    return nullptr;
}

static void clear_cached_glyphs(FlFontCache* self, bool clear_fixed_advances) {
    shaped_run_cache_clear(self->shaped_runs);
    for_count(i, self->face_count) {
        FontFace* entry = &self->faces[i];
        if (entry->status != FontStatus_Ready) {
            continue;
        }
        entry->ascii_glyphs_size = 0;
        if (entry->glyph_cache.base.buckets != nullptr) {
            hashmap_clear(&entry->glyph_cache);
        }
        if (clear_fixed_advances && entry->fixed_advances.base.buckets != nullptr) {
            hashmap_clear(&entry->fixed_advances);
        }
    }
}

void font_cache_set_fallback_font(FlFontCache* self, FlFontId font_id) {
    FontFace* face = find_face_by_id(self, font_id);
    if (face == nullptr) {
        return;
    }
    self->fallback_face = face;
    clear_cached_glyphs(self, false);
}

bool font_cache_is_fallback_font(FlFontCache* self, FlFontId font_id) {
    return self->fallback_face != nullptr && self->fallback_face->id == font_id;
}

FontStatus font_cache_get_font_status(FlFontCache* self, FlFontId font_id) {
    FontFace* face = find_face_by_id(self, font_id);
    return face != nullptr ? face->status : FontStatus_Failed;
}

static void drain_face_load(FontFace* face) {
    if (face->vfs_handle != FL_VFS_HANDLE_INVALID) {
        // fl_vfs_close does not wait for a running read; drain before destroying faces or arenas.
        fl_vfs_wait(face->vfs_handle);
        fl_vfs_close(face->vfs_handle);
        face->vfs_handle = FL_VFS_HANDLE_INVALID;
    }
    while (atomic_load_explicit(&face->load_in_flight, memory_order_acquire)) {
        fl_os_sleep_us(100);
    }
}

static void destroy_face(FontFace* face) {
    if (face->metrics_face) {
        if (g_font_cache_test_before_destroy_face != nullptr) {
            g_font_cache_test_before_destroy_face(face->id);
        }
        FT_Done_Face(face->metrics_face);
    }
    if (face->arena) {
        fl_arena_destroy(face->arena);
    }
}

void font_cache_destroy(FlFontCache* self) {
    FL_VALIDATE(self != nullptr);

    for_count(i, self->face_count) {
        drain_face_load(&self->faces[i]);
    }
    for_count(i, self->face_count) {
        destroy_face(&self->faces[i]);
    }

    if (self->library) {
        FT_Done_FreeType(self->library);
        self->library = nullptr;
    }
    mutex_destroy(&self->ft_lock);
    shaped_run_cache_destroy(self->shaped_runs);
    font_shaper_destroy(self->shaper);
    stats_destroy(self->stats);
    fl_arena_destroy(self->arena);
    fl_arena_destroy(self->shape_arena);
    fl_arena_destroy(self->tab_arena);

    self->face_count = 0;
}

static bool face_load_completed(const FontFace* face) {
    return fl_vfs_is_ready(face->vfs_handle) || !atomic_load_explicit(&face->load_in_flight, memory_order_acquire);
}

void font_cache_update(FlFontCache* self) {
    for_count(i, self->face_count) {
        FontFace* face = &self->faces[i];

        if (face->vfs_handle == FL_VFS_HANDLE_INVALID || !face_load_completed(face)) {
            continue;
        }

        if (face->status != FontStatus_Ready) {
            log_error("Font loading failed for FlFontId %d", face->id);
            face->status = FontStatus_Failed;
        } else {
            log_info("Font loaded successfully for FlFontId %d", face->id);
        }

        fl_vfs_close(face->vfs_handle);
        face->vfs_handle = FL_VFS_HANDLE_INVALID;
    }
}

StatsRegistry* font_cache_stats(FlFontCache* self) {
    return self->stats;
}

void font_cache_wait_loaded(FlFontCache* self, FlFontId id) {
    while (font_cache_get_font_status(self, id) == FontStatus_Loading) {
        font_cache_update(self);
        fl_os_sleep_us(500);
    }
}

// Opt-in load barrier. Pump I/O until no font is still loading, then report whether all succeeded. Waits on
// metrics-readiness only; glyph rasterization stays render-when-ready. A missing/unreadable file resolves to
// FontStatus_Failed and exits the loop (no timeout). Drains only fonts.

bool font_cache_ensure_all_loaded(FlFontCache* self) {
    for (;;) {
        bool any_loading = false;
        for_count(i, self->face_count) {
            if (self->faces[i].status == FontStatus_Loading) {
                any_loading = true;
                break;
            }
        }
        if (!any_loading) {
            break;
        }
        font_cache_update(self);
        fl_os_sleep_us(500);
    }

    bool all_ready = true;
    for_count(i, self->face_count) {
        if (self->faces[i].status == FontStatus_Failed) {
            all_ready = false;
        }
    }
    return all_ready;
}

int font_cache_get_size(FlFontCache* self, FlFontId font_id) {
    FontFace* face = find_face_by_id(self, font_id);
    return face != nullptr ? face->size : 0;
}

// A FreeType face whose metrics face is built and ready for measurement and outlines.
static bool face_has_metrics(const FontFace* face) {
    return face != nullptr && face->kind == FlFontRasterKind_FreeType && face->status == FontStatus_Ready
           && face->metrics_face != nullptr;
}

void font_cache_set_pixel_aspect(FlFontCache* self, float pixel_aspect) {
    if (self == nullptr) {
        return;
    }
    const float pa = pixel_aspect > 0.0f ? pixel_aspect : 1.0f;
    if (self->pixel_aspect == pa) {
        return;
    }
    self->pixel_aspect = pa;
    clear_cached_glyphs(self, true);
}

float font_cache_get_pixel_aspect(const FlFontCache* self) {
    return self != nullptr ? self->pixel_aspect : 1.0f;
}

// Size a metrics face to a quarter-px key: 26.6 nominal height q4 << 4 at (72 * pixel_aspect, 72) dpi.
static void ft_set_size_q4(FT_Face face, u16 q4, float pixel_aspect) {
    FT_Set_Char_Size(face, 0, (FT_F26Dot6)q4 << 4, (FT_UInt)font_cache_horz_dpi(pixel_aspect), 72);
}

// Advance and outline come from the same face. The advance is zero when no face maps the codepoint.
static CachedGlyph ft_compute_glyph(FlFontCache* self, FontFace* face, u16 q4, u32 codepoint) {
    FontGlyphRef glyph = font_cache_resolve_glyph(self, face->id, codepoint);
    CachedGlyph out = { .glyph_index = (u16)glyph.glyph_index, .fallback = glyph.font != face->id };
    if (glyph.glyph_index == 0) {
        return out;
    }
    FontFace* resolved = find_face_by_id(self, glyph.font);
    if (resolved == nullptr || resolved->metrics_face == nullptr) {
        return out;
    }

    mutex_lock_auto(&self->ft_lock);
    FT_Face mf = resolved->metrics_face;
    ft_set_size_q4(mf, q4, self->pixel_aspect);
    if (FT_Load_Glyph(mf, glyph.glyph_index, FT_LOAD_NO_BITMAP | FT_LOAD_COMPUTE_METRICS) == 0) {
        out.advance = (int)mf->glyph->advance.x;
    }
    return out;
}

// One measurement pass over a face at a quarter-px size key. Only the whole-px measure paths may claim the dense
// ASCII row (may_claim_row), so row ownership is deterministic regardless of whether a fractional caller touches
// the face first; the q4-keyed paths always take the hashmap.
typedef struct AdvanceRun {
    FlFontCache* cache;
    FontFace* face;
    u16 q4;
    bool may_claim_row;
    FlFontId font;
} AdvanceRun;

// The ASCII row slot for a codepoint when the row is valid for the run's size (claiming it first if the run may),
// otherwise nullptr.
static CachedGlyph* ascii_glyph_slot(const AdvanceRun* run, u32 codepoint) {
    FontFace* face = run->face;
    if (codepoint >= 128) {
        return nullptr;
    }
    if (run->may_claim_row && face->ascii_glyphs_size != run->q4) {
        face->ascii_glyphs_size = run->q4;
        for_count(i, 128) {
            face->ascii_glyphs[i].advance = -1;
        }
    }
    return face->ascii_glyphs_size == run->q4 ? &face->ascii_glyphs[codepoint] : nullptr;
}

static bool is_cacheable(const FlFontCache* self, CachedGlyph glyph) {
    const bool fallback_loading = self->fallback_face != nullptr && self->fallback_face->status == FontStatus_Loading;
    return glyph.glyph_index != 0 || !fallback_loading;
}

static CachedGlyph freetype_glyph(const AdvanceRun* run, u32 codepoint) {
    FontFace* face = run->face;
    if (!face_has_metrics(face) || run->q4 == 0) {
        return (CachedGlyph) { 0 };
    }

    u64 key = ((u64)run->q4 << 21) | codepoint;
    CachedGlyph* slot = ascii_glyph_slot(run, codepoint);
    CachedGlyph* hit = slot != nullptr ? slot : hashmap_get(&face->glyph_cache, key);
    if (hit != nullptr && hit->advance >= 0) {
        return *hit;
    }

    CachedGlyph glyph = ft_compute_glyph(run->cache, face, run->q4, codepoint);
    if (!is_cacheable(run->cache, glyph)) {
        return glyph;
    }
    if (slot != nullptr) {
        *slot = glyph;
    } else {
        hashmap_insert(&face->glyph_cache, key, glyph);
    }
    return glyph;
}

static CachedGlyph default_glyph(const FontFace* face, u32 codepoint) {
    if (codepoint >= 128) {
        return (CachedGlyph) { 0 };
    }
    return (CachedGlyph) { .advance = (8 * face->default_scale) * 64, .glyph_index = (u16)codepoint };
}

static CachedGlyph run_glyph(const AdvanceRun* run, u32 codepoint) {
    if (run->face == nullptr) {
        return (CachedGlyph) { 0 };
    }
    switch (run->face->kind) {
        case FlFontRasterKind_FreeType:
            return freetype_glyph(run, codepoint);
        case FlFontRasterKind_Default:
            return default_glyph(run->face, codepoint);
        case FlFontRasterKind_None:
        default:
            return (CachedGlyph) { 0 };
    }
}

static int glyph_advance(const AdvanceRun* run, u32 codepoint) {
    return run_glyph(run, codepoint).advance;
}

int font_cache_get_glyph_advance(FlFontCache* self, FlFontId font_id, u16 font_size, u32 codepoint) {
    FontFace* face = find_face_by_id(self, font_id);
    if (face == nullptr) {
        return 0;
    }
    // Quantize only for FreeType faces: the built-in font ignores size.
    if (face->kind != FlFontRasterKind_FreeType) {
        return glyph_advance(&(AdvanceRun) { .cache = self, .face = face, .q4 = 0, .may_claim_row = false }, codepoint);
    }
    AdvanceRun run = { .cache = self, .face = face, .q4 = font_cache_whole_px_to_q4(font_size), .may_claim_row = true };
    return glyph_advance(&run, codepoint);
}

int font_cache_get_glyph_advance_q4(FlFontCache* self, FlFontId font_id, u16 size_q4, u32 codepoint) {
    FontFace* face = find_face_by_id(self, font_id);
    if (face == nullptr) {
        return 0;
    }
    return glyph_advance(&(AdvanceRun) { .cache = self, .face = face, .q4 = size_q4, .may_claim_row = false },
                         codepoint);
}

// font_size <= 0 falls back to the face's load size.
static float resolve_size_px(const FontFace* face, float font_size) {
    return font_size > 0.0f ? font_size : (float)face->size;
}

static u16 resolve_size_q4(const FontFace* face, float font_size) {
    return font_cache_quantize_size_q4(resolve_size_px(face, font_size));
}

float font_cache_resolve_size_px(FlFontCache* self, FlFontId font_id, float font_size, float scale) {
    FontFace* face = find_face_by_id(self, font_id);
    if (face == nullptr || scale <= 0.0f) {
        return 0.0f;
    }
    const float size = resolve_size_px(face, font_size) * scale;
    return size > 0.0f ? size : 0.0f;
}

bool font_cache_metrics_ready(FlFontCache* self, FlFontId font_id) {
    FontFace* face = find_face_by_id(self, font_id);
    return face != nullptr && face->status == FontStatus_Ready;
}

// Per-size vertical metrics, in 26.6 ints. count is the readiness flag (0 = not ready, skip the run this
// frame). 26.6 values are exact in f32, so the float round trip through face_vmetrics is lossless.

static FlFontMetrics face_vmetrics(FlFontCache* self, FontFace* face, u16 q4);

GlyphList font_cache_get_glyph_list(FlFontCache* self, FlFontId font_id, u16 font_size) {
    FontFace* face = find_face_by_id(self, font_id);
    if (face == nullptr || face->status != FontStatus_Ready) {
        return (GlyphList) { 0 };
    }
    if (face->kind == FlFontRasterKind_None) {
        return (GlyphList) { 0 };
    }
    FlFontMetrics vm = face_vmetrics(self, face, font_cache_whole_px_to_q4(font_size));
    return (GlyphList) {
        .count = 128,
        .ascender = (int)(vm.ascent * 64.0f),
        .descender = -(int)(vm.descent * 64.0f),
    };
}

static FontFace* face_for_metrics(FlFontCache* self, FlFontId font_id, const char* caller) {
    FontFace* face = find_face_by_id(self, font_id);
    if (face == nullptr) {
        log_error("%s: font %d not found, returning zeroed metrics - UI layout will be broken", caller, font_id);
        return nullptr;
    }
    if (face->status != FontStatus_Ready) {
        log_error("%s: font %d metrics not ready (status=%d), returning zeroed metrics - UI layout will be broken",
                  caller, font_id, face->status);
        return nullptr;
    }
    return face;
}

// Per-kind vertical line metrics at a quarter-px size key.
static FlFontMetrics face_vmetrics(FlFontCache* self, FontFace* face, u16 q4) {
    FlFontMetrics out = { 0 };
    switch (face->kind) {
        case FlFontRasterKind_FreeType: {
            FT_Face mf = face->metrics_face;
            if (mf != nullptr && q4 != 0) {
                mutex_lock_auto(&self->ft_lock);
                ft_set_size_q4(mf, q4, self->pixel_aspect);
                out.ascent = (float)mf->size->metrics.ascender / 64.0f;
                out.descent = (float)-mf->size->metrics.descender / 64.0f;
                out.line_height = (float)mf->size->metrics.height / 64.0f;
            }
            break;
        }
        case FlFontRasterKind_Default:
            // The built-in font's glyphs sit above the baseline (bearing_y is the cell height), so the ascent
            // is the whole cell and there is no descent.
            out.ascent = (float)(8 * face->default_scale);
            out.line_height = out.ascent;
            break;
        case FlFontRasterKind_None:
        default:
            break;
    }
    return out;
}

typedef struct SourceCodepoint {
    u32 codepoint;
    u32 byte_offset;
} SourceCodepoint;

static void shape_codepoint(const AdvanceRun* run, SourceCodepoint source, FlShapedGlyph* glyphs, FlShapedRun* out) {
    const CachedGlyph glyph = run_glyph(run, source.codepoint);
    if (glyphs != nullptr) {
        glyphs[out->count] = (FlShapedGlyph) {
            .font = glyph.fallback ? run->cache->fallback_face->id : run->font,
            .glyph_index = glyph.glyph_index,
            .x = (i32)out->width,
            .byte_offset = source.byte_offset,
        };
    }
    out->count++;
    out->width += glyph.advance;
}

static FlShapedRun shape_run(const AdvanceRun* run, FlString text, FlShapedGlyph* glyphs) {
    FlShapedRun out = { .glyphs = glyphs };
    if (text.data == nullptr) {
        return out;
    }
    if (text.is_ascii) {
        for_count(j, text.length) {
            shape_codepoint(run, (SourceCodepoint) { (unsigned char)text.data[j], (u32)j }, glyphs, &out);
        }
        return out;
    }
    Utf8Iter it = utf8_iter(text);
    while (!utf8_iter_done(&it)) {
        const u32 byte_offset = (u32)(it.ptr - text.data);
        shape_codepoint(run, (SourceCodepoint) { utf8_iter_next(&it), byte_offset }, glyphs, &out);
    }
    return out;
}

static int shared_cell_advance(const AdvanceRun* run) {
    const int shared = run_glyph(run, PRINTABLE_FIRST).advance;
    for_count(i, PRINTABLE_COUNT) {
        if (run_glyph(run, PRINTABLE_FIRST + i).advance != shared) {
            return -1;
        }
    }
    return shared;
}

static int fixed_cell_advance(const AdvanceRun* run) {
    FontFace* face = run->face;
    if (face->kind != FlFontRasterKind_FreeType) {
        return default_glyph(face, 0).advance;
    }
    const int* known = hashmap_get(&face->fixed_advances, (u64)run->q4);
    if (known != nullptr) {
        return *known;
    }
    const int advance = shared_cell_advance(run);
    hashmap_insert(&face->fixed_advances, (u64)run->q4, advance);
    return advance;
}

static bool is_fixed_face_text(const FontFace* face, FlString text) {
    return face->fixed_pitch && text.is_ascii && text.data != nullptr;
}

static bool all_printable_ascii(FlString text) {
    bool printable = true;
    for_count(i, text.length) {
        printable &= is_printable_ascii((u8)text.data[i]);
    }
    return printable;
}

static bool is_ready(const FontFace* face) {
    return face != nullptr && face->status == FontStatus_Ready;
}

static bool has_shaper_font(const FontFace* face) {
    return is_ready(face) && face->shaper_font != nullptr;
}

static bool is_proportional(const FontFace* face) {
    return has_shaper_font(face) && !face->fixed_pitch;
}

static FontFace* run_fallback(const AdvanceRun* run) {
    FontFace* fallback = run->cache->fallback_face;
    return is_ready(fallback) && fallback != run->face ? fallback : nullptr;
}

static bool kb_request(const AdvanceRun* run, FontShaperRun* out) {
    const FontFace* face = run->face;
    if (!is_proportional(face) || run->q4 == 0) {
        return false;
    }
    const FontFace* fallback = run_fallback(run);
    const float x_q4_f = (float)run->q4 * run->cache->pixel_aspect + 0.5f;
    const u16 size_x_q4 = x_q4_f >= 65535.0f ? 65535 : (u16)(x_q4_f >= 1.0f ? x_q4_f : 1.0f);
    *out = (FontShaperRun) {
        .primary = { .font = face->shaper_font, .id = face->id },
        .size_q4 = run->q4,
        .size_x_q4 = size_x_q4,
    };
    if (fallback == nullptr) {
        return true;
    }
    out->fallback = (FontShaperFace) { .font = fallback->shaper_font, .id = fallback->id };
    return fallback->shaper_font != nullptr;
}

static FlShapedRun shape_run_into(const AdvanceRun* run, FlString text, FlArena* arena) {
    FlShapedGlyph* glyphs = arena_alloc_array_st(arena, FlShapedGlyph, text.length);
    return shape_run(run, text, glyphs);
}

static FlShapedRun shape_uncached(const AdvanceRun* run, const FontShaperRun* request, FlString text) {
    FlShapedRun shaped;
    if (font_shaper_shape(run->cache->shaper, request, text, &shaped)) {
        return shaped;
    }
    AdvanceRun unshaped = *run;
    unshaped.font = run->face->id;
    text.is_ascii = 0;
    fl_arena_rewind(run->cache->shape_arena);
    return shape_run_into(&unshaped, text, run->cache->shape_arena);
}

static bool kb_shape_run(const AdvanceRun* run, FlString text, FlShapedRun* out) {
    ShapedRunCache* shaped_runs = run->cache->shaped_runs;
    FontShaperRun request;
    if (text.data == nullptr || !kb_request(run, &request)) {
        return false;
    }
    if (!shaped_run_cache_find(shaped_runs, &request, text, out)) {
        *out = shaped_run_cache_store(shaped_runs, &request, text, shape_uncached(run, &request, text));
    }
    return true;
}

static FlShapedRun measure_run(const AdvanceRun* run, FlString text) {
    FlShapedRun shaped;
    if (kb_shape_run(run, text, &shaped)) {
        return shaped;
    }
    const int advance = is_fixed_face_text(run->face, text) ? fixed_cell_advance(run) : -1;
    if (advance < 0 || !all_printable_ascii(text)) {
        return shape_run(run, text, nullptr);
    }
    return (FlShapedRun) { .count = (u32)text.length, .width = (i64)text.length * advance };
}

bool font_cache_is_fixed_pitch(FlFontCache* self, FlFontId font_id) {
    const FontFace* face = find_face_by_id(self, font_id);
    return face != nullptr && face->status == FontStatus_Ready && face->fixed_pitch;
}

FlShapedRun font_cache_shape_run(FlFontCache* self, FlFontId font_id, u16 size_q4, FlString text) {
    if (text.data == nullptr) {
        return (FlShapedRun) { 0 };
    }
    text.is_ascii = 0;

    AdvanceRun run = { .cache = self, .face = find_face_by_id(self, font_id), .q4 = size_q4, .font = font_id };
    FlShapedRun shaped;
    if (kb_shape_run(&run, text, &shaped)) {
        return shaped;
    }
    fl_arena_rewind(self->shape_arena);
    return shape_run_into(&run, text, self->shape_arena);
}

static bool is_valid_tab_width(float tab_width) {
    return isfinite(tab_width) && tab_width > 0.0f;
}

// The tab stop in 26.6 pixels: `columns` widths of a space at this size.
static i64 tab_stop_26_6(FlFontCache* self, FlFontId font_id, u16 size_q4, float columns) {
    const double stop = (double)font_cache_get_glyph_advance_q4(self, font_id, size_q4, ' ') * (double)columns;
    if (!(stop > 0.0) || stop >= (double)INT32_MAX) {
        return 0;
    }
    return (i64)stop;
}

FlShapedRun font_cache_shape_line(FlFontCache* self, FlFontId font_id, u16 size_q4, TabbedLine line) {
    const FlShapedRun shaped = font_cache_shape_run(self, font_id, size_q4, line.text);
    if (!is_valid_tab_width(line.tab_width) || !shaped_run_text_has_tab(line.text)) {
        return shaped;
    }
    const FontGlyphRef space = font_cache_resolve_glyph(self, font_id, ' ');
    const TabLayout tabs = { .stop = tab_stop_26_6(self, font_id, size_q4, line.tab_width),
                             .blank = { .font = space.font, .glyph_index = space.glyph_index } };
    fl_arena_rewind(self->tab_arena);
    return shaped_run_apply_tabs(self->tab_arena, line.text, shaped, tabs);
}

Vec2 font_cache_get_text_size(FlFontCache* self, FlString text, FlFontId font_id, u16 font_size) {
    FontFace* face = face_for_metrics(self, font_id, "font_cache_get_text_size");
    if (face == nullptr) {
        return (Vec2) { 0, 0 };
    }

    if (text.length == 0 || text.data == nullptr) {
        return (Vec2) { 0, 0 };
    }

    u16 q4 = font_cache_whole_px_to_q4(font_size);
    AdvanceRun run = { .cache = self, .face = face, .q4 = q4, .may_claim_row = true };
    float width = (float)measure_run(&run, text).width / 64.0f;
    return (Vec2) { width, face_vmetrics(self, face, q4).line_height };
}

// Fractional-size single-line measurement (quarter-px quantized). Letter spacing adds n−1 gaps only (no
// trailing gap), so a measured pill hugs its label; the styled draw applies the same rule.

FlTextMetrics font_cache_measure_text(FlFontCache* self, FlString text, FlTextStyle style) {
    FlTextMetrics out = { 0 };

    FontFace* face = face_for_metrics(self, style.font_id, "font_cache_measure_text");
    if (face == nullptr) {
        return out;
    }

    // A zero key (face loaded at size 0, measured with font_size <= 0) has no usable FreeType size: zeroed metrics.
    u16 q4 = resolve_size_q4(face, style.font_size);
    if (face->kind == FlFontRasterKind_FreeType && q4 == 0) {
        return out;
    }

    FlShapedRun shaped;
    if (is_valid_tab_width(style.tab_width) && shaped_run_text_has_tab(text)) {
        shaped = font_cache_shape_line(self, face->id, q4, (TabbedLine) { text, style.tab_width });
    } else {
        AdvanceRun run = { .cache = self, .face = face, .q4 = q4, .may_claim_row = false };
        shaped = measure_run(&run, text);
    }
    out.width = (float)shaped.width / 64.0f;
    if (shaped.count > 1) {
        out.width += style.letter_spacing * (float)(shaped.count - 1);
    }

    FlFontMetrics vm = face_vmetrics(self, face, q4);
    out.height = vm.line_height;
    out.ascent = vm.ascent;
    out.descent = vm.descent;
    return out;
}

static bool style_hit_line(FlFontCache* self, FlString text, FlTextStyle style, float scale_x, HitLine* out) {
    FontFace* face = face_for_metrics(self, style.font_id, "font_cache_hit_test");
    if (face == nullptr) {
        return false;
    }
    const u16 q4 = resolve_size_q4(face, style.font_size);
    if (face->kind == FlFontRasterKind_FreeType && q4 == 0) {
        return false;
    }
    *out = (HitLine) { .shaped = font_cache_shape_line(self, face->id, q4, (TabbedLine) { text, style.tab_width }),
                       .letter_spacing = style.letter_spacing,
                       .scale_x = scale_x > 0.0f ? scale_x : 1.0f,
                       .text_length = (u32)text.length };
    return true;
}

u32 font_cache_x_to_offset_scaled(FlFontCache* self, FlString text, FlTextStyle style, float x, float scale_x) {
    HitLine line;
    return style_hit_line(self, text, style, scale_x, &line) ? hit_line_offset_at(line, x) : 0;
}

u32 font_cache_x_to_offset(FlFontCache* self, FlString text, FlTextStyle style, float x) {
    return font_cache_x_to_offset_scaled(self, text, style, x, 1.0f);
}

float font_cache_offset_to_x(FlFontCache* self, FlString text, FlTextStyle style, u32 offset) {
    HitLine line;
    return style_hit_line(self, text, style, 1.0f, &line) ? hit_line_x_of_offset(line, offset) : 0.0f;
}

static float face_fixed_advance(FlFontCache* self, FontFace* face, u16 q4) {
    if (!face->fixed_pitch) {
        return 0.0f;
    }
    if (face->kind == FlFontRasterKind_FreeType && q4 == 0) {
        return 0.0f;
    }
    const AdvanceRun run = { .cache = self, .face = face, .q4 = q4, .may_claim_row = false };
    const int adv = fixed_cell_advance(&run);
    return adv > 0 ? (float)adv / 64.0f : 0.0f;
}

FlFontMetrics font_cache_get_font_vmetrics(FlFontCache* self, FlFontId font_id, float font_size) {
    FontFace* face = face_for_metrics(self, font_id, "font_cache_get_font_vmetrics");
    if (face == nullptr) {
        return (FlFontMetrics) { 0 };
    }

    return face_vmetrics(self, face, resolve_size_q4(face, font_size));
}

// String-independent metrics at a fractional size: vertical metrics matching font_cache_measure_text plus the
// shared glyph advance for fixed-pitch fonts (0 if proportional or unavailable).

FlFontMetrics font_cache_get_font_metrics(FlFontCache* self, FlFontId font_id, float font_size) {
    FontFace* face = face_for_metrics(self, font_id, "font_cache_get_font_metrics");
    if (face == nullptr) {
        return (FlFontMetrics) { 0 };
    }

    const u16 q4 = resolve_size_q4(face, font_size);
    FlFontMetrics out = face_vmetrics(self, face, q4);
    out.advance = face_fixed_advance(self, face, q4);
    return out;
}

// Raster-source hand-off: the upstream inputs a backend needs to realize coverage; never coverage itself.

bool font_cache_get_raster_source(FlFontCache* self, FlFontId font_id, FlFontRasterSource* out) {
    FontFace* face = find_face_by_id(self, font_id);
    if (face == nullptr) {
        return false;
    }

    switch (face->kind) {
        case FlFontRasterKind_FreeType:
            if (face->status != FontStatus_Ready || face->font_data == nullptr) {
                return false; // Not loaded yet; the SW backend retries on a later frame.
            }
            *out = (FlFontRasterSource) {
                .kind = FlFontRasterKind_FreeType,
                .font_data = face->font_data,
                .font_data_size = face->font_data_size,
            };
            return true;
        case FlFontRasterKind_Default:
            *out = (FlFontRasterSource) { .kind = FlFontRasterKind_Default, .default_scale = face->default_scale };
            return true;
        case FlFontRasterKind_None:
        default:
            return false;
    }
}

// Glyph-outline service. FT_Outline_Decompose walks the loaded outline; the same callbacks run twice: a
// counting pass, then a fill pass into the caller's arena. FreeType closes contours implicitly, so a contour
// whose last segment does not end on its start point gets its closing edge materialized as a Line segment
// (the segment array is consumed as an independent-edge soup by winding math).

typedef struct OutlineDecomposeCtx {
    FlGlyphSegment* segments; // nullptr in the counting pass
    u32 count;
    FlVec2 current;       // last on-curve point, pixels
    FlVec2 contour_start; // first point of the open contour
    bool has_contour;
} OutlineDecomposeCtx;

static FlVec2 outline_point(const FT_Vector* v) {
    return (FlVec2) { (f32)v->x / 64.0f, (f32)v->y / 64.0f }; // 26.6 -> float pixels
}

static void outline_emit(OutlineDecomposeCtx* ctx, FlGlyphSegment seg) {
    if (ctx->segments != nullptr) {
        ctx->segments[ctx->count] = seg;
    }
    ctx->count++;
}

static bool vec2_equal(FlVec2 a, FlVec2 b) {
    return a.x == b.x && a.y == b.y;
}

static void outline_close_contour(OutlineDecomposeCtx* ctx) {
    // 26.6 inputs are exact in f32, so the open-contour check can compare exactly.
    if (ctx->has_contour && !vec2_equal(ctx->current, ctx->contour_start)) {
        outline_emit(ctx, (FlGlyphSegment) {
                              .kind = FlGlyphSegment_Line,
                              .pts = { ctx->current, ctx->contour_start },
                          });
    }
    ctx->has_contour = false;
}

static int outline_move_to(const FT_Vector* to, void* user) {
    OutlineDecomposeCtx* ctx = user;
    outline_close_contour(ctx);
    ctx->current = outline_point(to);
    ctx->contour_start = ctx->current;
    ctx->has_contour = true;
    return 0;
}

// The one body behind FreeType's three curve callbacks: a segment runs from the pen through the given control
// points to the last point, and leaves the pen there. pts holds the controls followed by the end point.
static int outline_seg(OutlineDecomposeCtx* ctx, FlGlyphSegmentKind kind, const FlVec2* pts, u32 count) {
    FlGlyphSegment seg = { .kind = kind, .pts = { ctx->current } };
    for_count(i, count) {
        seg.pts[i + 1] = pts[i];
    }

    ctx->current = seg.pts[count];
    outline_emit(ctx, seg);
    return 0;
}

static int outline_line_to(const FT_Vector* to, void* user) {
    const FlVec2 pts[] = { outline_point(to) };
    return outline_seg(user, FlGlyphSegment_Line, pts, 1);
}

static int outline_conic_to(const FT_Vector* control, const FT_Vector* to, void* user) {
    const FlVec2 pts[] = { outline_point(control), outline_point(to) };
    return outline_seg(user, FlGlyphSegment_Quadratic, pts, 2);
}

static int outline_cubic_to(const FT_Vector* control1, const FT_Vector* control2, const FT_Vector* to, void* user) {
    const FlVec2 pts[] = { outline_point(control1), outline_point(control2), outline_point(to) };
    return outline_seg(user, FlGlyphSegment_Cubic, pts, 3);
}

static u32 face_glyph_index(FlFontCache* self, FontFace* face, u32 codepoint) {
    if (!face_has_metrics(face)) {
        return 0;
    }
    mutex_lock_auto(&self->ft_lock);
    return (u32)FT_Get_Char_Index(face->metrics_face, codepoint);
}

u32 font_cache_get_glyph_index(FlFontCache* self, FlFontId font_id, u32 codepoint) {
    return face_glyph_index(self, find_face_by_id(self, font_id), codepoint);
}

static bool fallback_applies(const FlFontCache* self, FlFontId font_id) {
    return self->fallback_face != nullptr && self->fallback_face->id != font_id;
}

// Primary first, fallback face second, the same order ft_compute_glyph takes for metrics, so a glyph's
// outline and its advance always come from one face.
FontGlyphRef font_cache_resolve_glyph(FlFontCache* self, FlFontId font_id, u32 codepoint) {
    FontGlyphRef ref
        = { .font = font_id, .glyph_index = face_glyph_index(self, find_face_by_id(self, font_id), codepoint) };
    if (ref.glyph_index != 0 || !fallback_applies(self, font_id)) {
        return ref;
    }

    u32 fallback_index = face_glyph_index(self, self->fallback_face, codepoint);
    if (fallback_index == 0) {
        return ref; // neither face maps it; the caller falls through to the primary's .notdef
    }
    return (FontGlyphRef) { .font = self->fallback_face->id, .glyph_index = fallback_index };
}

typedef struct OutlineSegments {
    FlGlyphSegment* segments;
    u32 count;
} OutlineSegments;

// Run the decompose callbacks twice: count the segments, then fill an array allocated from the arena.
static bool outline_collect(FT_Outline* outline, FlArena* arena, OutlineSegments* out) {
    static const FT_Outline_Funcs funcs = {
        .move_to = outline_move_to,
        .line_to = outline_line_to,
        .conic_to = outline_conic_to,
        .cubic_to = outline_cubic_to,
    };

    *out = (OutlineSegments) { 0 };

    OutlineDecomposeCtx count_pass = { 0 };
    if (FT_Outline_Decompose(outline, &funcs, &count_pass) != 0) {
        return false;
    }
    outline_close_contour(&count_pass);

    out->count = count_pass.count;
    if (count_pass.count > 0) {
        out->segments = arena_alloc_array(arena, FlGlyphSegment, count_pass.count);
        OutlineDecomposeCtx fill_pass = { .segments = out->segments };
        FT_Outline_Decompose(outline, &funcs, &fill_pass);
        outline_close_contour(&fill_pass);
    }
    return true;
}

// Load a glyph with light hinting (the autohinter with vertical stem snapping only, evaluated at the target pixel
// size) and succeed only when it is an outline.
static bool load_outline_glyph(FT_Face face, u32 glyph_id) {
    if (FT_Load_Glyph(face, glyph_id, FT_LOAD_NO_BITMAP | FT_LOAD_FORCE_AUTOHINT | FT_LOAD_TARGET_LIGHT) != 0) {
        return false;
    }
    return face->glyph->format == FT_GLYPH_FORMAT_OUTLINE;
}

bool font_cache_get_glyph_outline(FlFontCache* self, FlFontId font_id, u16 size_q4, u32 glyph_id, struct FlArena* arena,
                                  FlGlyphOutline* out) {
    FontFace* face = find_face_by_id(self, font_id);
    if (!face_has_metrics(face) || size_q4 == 0) {
        return false;
    }

    FT_Face mf = face->metrics_face;
    // Held across the whole extraction: the size request, glyph load, both decompose passes, and the CBox/
    // advance reads all touch shared per-face and library state that a worker-thread face build could corrupt.
    mutex_lock_auto(&self->ft_lock);
    ft_set_size_q4(mf, size_q4, self->pixel_aspect);

    if (!load_outline_glyph(mf, glyph_id)) {
        return false;
    }
    FT_Outline* outline = &mf->glyph->outline;

    OutlineSegments collected;
    if (!outline_collect(outline, arena, &collected)) {
        return false;
    }

    FT_BBox cbox = { 0 }; // control box: cheap, conservative for curves; cell padding absorbs the overestimate
    if (collected.count > 0) {
        FT_Outline_Get_CBox(outline, &cbox);
    }

    *out = (FlGlyphOutline) {
        .segments = collected.segments,
        .segment_count = collected.count,
        .advance = (f32)mf->glyph->advance.x / 64.0f,
        .min_x = (f32)cbox.xMin / 64.0f,
        .min_y = (f32)cbox.yMin / 64.0f,
        .max_x = (f32)cbox.xMax / 64.0f,
        .max_y = (f32)cbox.yMax / 64.0f,
    };
    return true;
}
