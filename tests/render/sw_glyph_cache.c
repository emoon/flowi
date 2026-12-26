// Regression tests for SwGlyphCache: unified rasterizer parity, 1-bit mono strikes, and >16-size LRU eviction.

#include "render/common.h"

static const Glyph* sw_wait_glyph(SwGlyphCache* sw, FlFontId font, u16 size, u32 glyph_index) {
    u64 deadline_ns = fl_os_monotonic_ns() + 5000000000ull;
    const Glyph* glyph = sw_glyph_cache_get(sw, font, size, glyph_index);
    while (glyph == nullptr && fl_os_monotonic_ns() < deadline_ns) {
        fl_os_sleep_us(200);
        glyph = sw_glyph_cache_get(sw, font, size, glyph_index);
    }
    return glyph;
}

static void check_glyphs_identical(int* utest_result, const Glyph* pre, const Glyph* on_demand, bool lcd) {
    ASSERT_TRUE_MSG(pre != nullptr && on_demand != nullptr, "both pre-rasterized and on-demand glyphs must realize");
    const IntCase metrics[] = {
        { pre->advance_x, on_demand->advance_x, "advance_x matches" },
        { pre->bearing_x, on_demand->bearing_x, "bearing_x matches" },
        { pre->bearing_y, on_demand->bearing_y, "bearing_y matches" },
        { pre->height_metrics, on_demand->height_metrics, "height_metrics matches" },
        { pre->width, on_demand->width, "width (plane stride) matches" },
        { pre->pixel_width, on_demand->pixel_width, "pixel_width matches" },
        { pre->height, on_demand->height, "height matches" },
        { pre->width, pre->pixel_width, "planar stride equals pixel_width" },
    };
    check_int_cases(utest_result, metrics, sizeof_array(metrics));
    RETURN_IF_FAILED();

    const size_t plane_bytes = (size_t)pre->width * (size_t)pre->height;
    ASSERT_TRUE_MSG(plane_bytes > 0 && pre->bitmap_data_r != nullptr && on_demand->bitmap_data_r != nullptr,
                    "both glyphs carry non-empty coverage bitmaps");
    const BoolCase presence[] = {
        { pre->bitmap_data_g != nullptr, lcd, "pre G plane presence matches mode" },
        { on_demand->bitmap_data_g != nullptr, lcd, "on-demand G plane presence matches mode" },
        { pre->bitmap_data_b != nullptr, lcd, "pre B plane presence matches mode" },
        { on_demand->bitmap_data_b != nullptr, lcd, "on-demand B plane presence matches mode" },
    };
    check_bool_cases(utest_result, presence, sizeof_array(presence));
    RETURN_IF_FAILED();

    ASSERT_EQ_MSG(memcmp(pre->bitmap_data_r, on_demand->bitmap_data_r, plane_bytes), 0, "R plane matches");
    if (lcd) {
        const BoolCase lcd_planes[] = {
            { memcmp(pre->bitmap_data_g, on_demand->bitmap_data_g, plane_bytes) == 0, true, "G plane matches" },
            { memcmp(pre->bitmap_data_b, on_demand->bitmap_data_b, plane_bytes) == 0, true, "B plane matches" },
        };
        check_bool_cases(utest_result, lcd_planes, sizeof_array(lcd_planes));
    }
}

// Primary faces pre-rasterize ASCII on a worker thread; fallback faces rasterize on demand on the main thread.
UTEST(sw_glyph_cache, ascii_and_on_demand_match_gray_and_lcd) {
    const FontRenderMode modes[] = { FontRenderMode_Grayscale, FontRenderMode_LCD };
    for_count(m, sizeof_array(modes)) {
        FlFontCache* shared = font_cache_new(s_arena);
        SwGlyphCache* sw = sw_glyph_cache_new(s_arena, shared, modes[m]);
        const u16 size = 24;

        FlFontId pre_font = font_cache_load_font_memory(shared, k_glyph_test_ttf, k_glyph_test_ttf_size, size);
        FlFontId ondemand_font = font_cache_load_font_memory(shared, k_glyph_test_ttf, k_glyph_test_ttf_size, size);
        ASSERT_TRUE_MSG(pre_font != FONT_ID_INVALID && ondemand_font != FONT_ID_INVALID, "test fonts must load");
        font_cache_set_fallback_font(shared, ondemand_font);

        const u32 index_a = font_cache_get_glyph_index(shared, pre_font, 'A');
        const Glyph* pre = sw_wait_glyph(sw, pre_font, size, index_a);
        const Glyph* on_demand = sw_glyph_cache_get(sw, ondemand_font, size, index_a);
        check_glyphs_identical(utest_result, pre, on_demand, modes[m] == FontRenderMode_LCD);

        sw_glyph_cache_destroy(sw);
        font_cache_destroy(shared);
        RETURN_IF_FAILED();
    }
}

// Minimal 1-bit BDF font with a 12x8 'A' glyph (2 bytes/row pitch vs 12 px width).
static const char k_mono_12x8_bdf[] = "STARTFONT 2.1\n"
                                      "FONT -test-mono-medium-r-normal--8-80-72-72-c-120-iso8859-1\n"
                                      "SIZE 8 72 72\n"
                                      "FONTBOUNDINGBOX 12 8 0 0\n"
                                      "STARTPROPERTIES 2\n"
                                      "FONT_ASCENT 8\n"
                                      "FONT_DESCENT 0\n"
                                      "ENDPROPERTIES\n"
                                      "CHARS 1\n"
                                      "STARTCHAR A\n"
                                      "ENCODING 65\n"
                                      "SWIDTH 1000 0\n"
                                      "DWIDTH 12 0\n"
                                      "BBX 12 8 0 0\n"
                                      "BITMAP\n"
                                      "F0F0\n"
                                      "0FF0\n"
                                      "F0F0\n"
                                      "0FF0\n"
                                      "F0F0\n"
                                      "0FF0\n"
                                      "F0F0\n"
                                      "0FF0\n"
                                      "ENDCHAR\n"
                                      "ENDFONT\n";

static void check_mono_row_bits(int* utest_result, const u8* row, u16 bits) {
    for_count(x, 12) {
        const u8 want = (bits & (u16)(0x8000u >> x)) ? 255 : 0;
        ASSERT_EQ_MSG((int)row[x], (int)want, "unpacked 1-bit mono pixel matches BDF bitmap");
    }
}

UTEST(sw_glyph_cache, mono_bitmap_font_renders_cleanly_gray_and_lcd) {
    const FontRenderMode modes[] = { FontRenderMode_Grayscale, FontRenderMode_LCD };
    for_count(m, sizeof_array(modes)) {
        FlFontCache* shared = font_cache_new(s_arena);
        SwGlyphCache* sw = sw_glyph_cache_new(s_arena, shared, modes[m]);

        FlFontId font
            = font_cache_load_font_memory(shared, (const u8*)k_mono_12x8_bdf, (i64)(sizeof(k_mono_12x8_bdf) - 1), 8);
        ASSERT_TRUE_MSG(font != FONT_ID_INVALID, "1-bit BDF font must load");
        const u32 index_a = font_cache_get_glyph_index(shared, font, 'A');
        ASSERT_TRUE_MSG(index_a != 0, "BDF font maps 'A'");

        const Glyph* g = sw_wait_glyph(sw, font, 8, index_a);
        ASSERT_TRUE_MSG(g != nullptr && g->bitmap_data_r != nullptr, "1-bit mono glyph must realize");
        const IntCase dims[] = {
            { g->width, 12, "mono width equals 12 px even in LCD mode" },
            { g->pixel_width, 12, "mono pixel_width equals 12 px even in LCD mode" },
            { g->height, 8, "mono height equals 8 px" },
        };
        check_int_cases(utest_result, dims, sizeof_array(dims));
        const BoolCase planes[] = {
            { g->bitmap_data_g == nullptr, true, "mono glyph has no G plane" },
            { g->bitmap_data_b == nullptr, true, "mono glyph has no B plane" },
        };
        check_bool_cases(utest_result, planes, sizeof_array(planes));
        RETURN_IF_FAILED();

        check_mono_row_bits(utest_result, g->bitmap_data_r + 0 * 12, 0xF0F0u);
        check_mono_row_bits(utest_result, g->bitmap_data_r + 1 * 12, 0x0FF0u);

        sw_glyph_cache_destroy(sw);
        font_cache_destroy(shared);
        RETURN_IF_FAILED();
    }
}

static void fill_initial_sizes(int* utest_result, SwGlyphCache* sw, FlFontId font, u32 glyph_index) {
    for (u16 size = 10; size < 26; size++) {
        sw_glyph_cache_begin_frame(sw);
        ASSERT_TRUE_MSG(sw_wait_glyph(sw, font, size, glyph_index) != nullptr, "initial 16 sizes realize");
    }
}

UTEST(sw_glyph_cache, evicts_lru_atlas_past_capacity) {
    FlFontCache* shared = font_cache_new(s_arena);
    SwGlyphCache* sw = sw_glyph_cache_new(s_arena, shared, FontRenderMode_Grayscale);

    FlFontId font = font_cache_load_font_memory(shared, k_glyph_test_ttf, k_glyph_test_ttf_size, 16);
    ASSERT_TRUE_MSG(font != FONT_ID_INVALID, "test font must load");
    const u32 index_a = font_cache_get_glyph_index(shared, font, 'A');

    fill_initial_sizes(utest_result, sw, font, index_a);
    RETURN_IF_FAILED();

    // Request 4 more sizes (26..29), evicting 10..13; sizes 14..29 remain resident.
    for (u16 size = 26; size < 30; size++) {
        sw_glyph_cache_begin_frame(sw);
        const Glyph* g = sw_glyph_cache_get(sw, font, size, index_a);
        ASSERT_TRUE_MSG(g != nullptr && g->advance_x > 0 && g->bitmap_data_r != nullptr,
                        "evicted slot is immediately drawable on first lookup");
    }

    // Touch size 14 so size 15 is the LRU, then request size 30.
    sw_glyph_cache_begin_frame(sw);
    ASSERT_TRUE_MSG(sw_glyph_cache_get(sw, font, 14, index_a) != nullptr, "size 14 is resident");
    sw_glyph_cache_begin_frame(sw);
    ASSERT_TRUE_MSG(sw_glyph_cache_get(sw, font, 30, index_a) != nullptr, "size 30 evicts LRU size 15");

    const BoolCase residency[] = {
        { sw_glyph_cache_has_atlas(sw, font, 14), true, "touched size 14 remains resident" },
        { sw_glyph_cache_has_atlas(sw, font, 15), false, "exact LRU victim size 15 was evicted" },
        { sw_glyph_cache_has_atlas(sw, font, 16), true, "non-LRU size 16 remains resident" },
        { sw_glyph_cache_has_atlas(sw, font, 30), true, "newly requested size 30 is resident" },
    };
    check_bool_cases(utest_result, residency, sizeof_array(residency));
    ASSERT_TRUE_MSG(sw_glyph_cache_get(sw, font, 15, index_a) != nullptr, "evicted size 15 re-realizes cleanly");

    sw_glyph_cache_destroy(sw);
    font_cache_destroy(shared);
}

UTEST(sw_glyph_cache, multi_frame_over_capacity_never_drops_glyphs) {
    FlFontCache* shared = font_cache_new(s_arena);
    SwGlyphCache* sw = sw_glyph_cache_new(s_arena, shared, FontRenderMode_Grayscale);

    FlFontId font = font_cache_load_font_memory(shared, k_glyph_test_ttf, k_glyph_test_ttf_size, 16);
    ASSERT_TRUE_MSG(font != FONT_ID_INVALID, "test font must load");
    const u32 index_a = font_cache_get_glyph_index(shared, font, 'A');

    // Request 17 brand-new sizes in one frame without polling: the 17th evicts the oldest slot synchronously.
    sw_glyph_cache_begin_frame(sw);
    for (u16 size = 10; size < 26; size++) {
        sw_glyph_cache_get(sw, font, size, index_a);
    }
    const Glyph* burst = sw_glyph_cache_get(sw, font, 26, index_a);
    ASSERT_TRUE_MSG(burst != nullptr && burst->advance_x > 0 && burst->bitmap_data_r != nullptr,
                    "17th cold size in one frame realizes synchronously even when earlier slots are loading");

    // Draw 18 distinct sizes per frame over 3 frames with one lookup per size (no polling, no drops).
    for_count(frame, 3) {
        sw_glyph_cache_begin_frame(sw);
        const Glyph* first = sw_glyph_cache_get(sw, font, 40, index_a);
        ASSERT_TRUE_MSG(first != nullptr && first->bitmap_data_r != nullptr, "first size in frame realizes");
        const u8 first_sample = first->bitmap_data_r[0];
        for (u16 size = 41; size < 58; size++) {
            const Glyph* g = sw_glyph_cache_get(sw, font, size, index_a);
            ASSERT_TRUE_MSG(g != nullptr && g->advance_x > 0 && g->bitmap_data_r != nullptr,
                            "every size in an 18-size frame draws without returning null");
        }
        ASSERT_EQ_MSG((int)first->bitmap_data_r[0], (int)first_sample,
                      "same-frame retired arena stays readable until the next begin_frame");
    }
    sw_glyph_cache_begin_frame(sw);

    sw_glyph_cache_destroy(sw);
    font_cache_destroy(shared);
}
