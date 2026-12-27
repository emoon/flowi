// Public UI call, frame envelope, widget id and hit clip tests

#include "widgets/common.h"
#include "app/host.h"
#include "fixtures/fonts/fixed_pitch_test_fonts.h"
#include <math.h>

UTEST(direct_ui_calls, calls_reach_real_bodies_in_a_live_frame) {
    FlUiCtx* ctx = render_fixture_get();
    ASSERT_TRUE_MSG(ctx != nullptr, "render fixture creation failed");
    ui_set_scale(1.0f, 1.0f);
    fl_font_set(font_cache_load_default_font(ctx->shared->font_cache, 3));

    ui_update_begin(ctx);
    ui_layout_area(.sizing = { .width = sizing_grow(), .height = sizing_grow() }) {
        fl_painter_rect(0.0f, 0.0f, 16.0f, 16.0f, ui_color(200, 30, 40, 255));
        FlSignal sig = fl_button_impl(FL_S("ok"), (FlWidgetConfig) { 0 });
        ASSERT_TRUE_MSG(!sig.clicked, "no input was injected, so the button must not report a click");
        bool checked = false;
        fl_checkbox_impl(FL_S("on"), &checked, (FlCheckboxConfig) { 0 });
        bool toggled = false;
        fl_switch_impl(FL_S("en"), &toggled, (FlSwitchConfig) { 0 });
    }
    ui_update_end(ctx, 1.0f / 60.0f);
}

// The public measurement calls: font_id 0 means the active font.
UTEST(direct_ui_calls, text_measure_resolves_the_active_font) {
    FlUiCtx* ctx = render_fixture_get();
    ASSERT_TRUE_MSG(ctx != nullptr, "render fixture creation failed");
    ui_set_scale(1.0f, 1.0f);
    FlFontId font = font_cache_load_default_font(ctx->shared->font_cache, 2);
    fl_font_set(font);

    ui_update_begin(ctx);
    FlTextMetrics by_active = fl_text_measure(FL_S("AA"), (FlTextStyle) { 0 });
    FlTextMetrics by_id = fl_text_measure(FL_S("AA"), (FlTextStyle) { .font_id = font });
    ASSERT_NEAR_MSG(by_active.width, 32.0f, 0.0001f, "two 8x8 cells at scale 2 through the public entry point");
    ASSERT_NEAR_MSG(by_id.width, by_active.width, 0.0001f, "font_id 0 resolves to the active font");
    FlFontMetrics fm = fl_font_metrics(0, 0.0f);
    ASSERT_NEAR_MSG(fm.line_height, 16.0f, 0.0001f, "font metrics resolve font id 0 to the active font");
    ASSERT_NEAR_MSG(fm.advance, 16.0f, 0.0001f, "font metrics advance resolves font id 0 to the active font");
    ui_update_end(ctx, 1.0f / 60.0f);
}

UTEST(direct_ui_calls, input_get_text_scale_returns_active_text_scale) {
    FlAppSettings settings = { .window_title = FL_S("text_scale"), .width = 64, .height = 64, .headless = true };
    FlApp* app = fl_app_create(&settings);
    ASSERT_TRUE_MSG(app != nullptr, "fl_app_create(headless) failed");

    const float initial = fl_input_get_text_scale();
    ui_set_scale(2.0f, 1.5f);
    ASSERT_NEAR_CHECKS(
        NEAR_CHECK(initial, 1.0f, "default text scale is 1.0"),
        NEAR_CHECK(fl_input_get_text_scale(), 1.5f, "returns active text_scale independently of ui_scale"),
        NEAR_CHECK(fl_input_get_scale(), 2.0f, "ui_scale remains unchanged"));

    fl_app_destroy(app);
}

typedef struct FontQueryCase {
    FlFontId font;
    int expected_size;
    bool expected_fixed;
    const char* label;
} FontQueryCase;

static void check_font_query_cases(int* utest_result, const FontQueryCase* cases, size_t count) {
    for_count(i, count) {
        ASSERT_EQ_MSG((int)fl_font_get_size(cases[i].font), cases[i].expected_size, cases[i].label);
        ASSERT_EQ_MSG(fl_font_is_fixed_pitch(cases[i].font), cases[i].expected_fixed, cases[i].label);
    }
}

static void check_font_metrics_zero(int* utest_result, FlFontId font, const char* label) {
    const FlFontMetrics fm = fl_font_metrics(font, 0.0f);
    ASSERT_NEAR_CHECKS(NEAR_CHECK(fm.ascent, 0.0f, label), NEAR_CHECK(fm.descent, 0.0f, label),
                       NEAR_CHECK(fm.line_height, 0.0f, label), NEAR_CHECK(fm.advance, 0.0f, label));
}

static void check_font_metrics_queries(int* utest_result, FlFontId mono, FlFontId prop, FlFontId builtin) {
    const FlFontMetrics mono_fm = fl_font_metrics(mono, 0.0f);
    const FlTextMetrics mono_probe = fl_text_measure(FL_S("0000"), (FlTextStyle) { .font_id = mono });
    ASSERT_GT_MSG(mono_fm.line_height, 0.0f, "mono metrics include line height");
    ASSERT_GT_MSG(mono_fm.advance, 0.0f, "mono metrics include advance");
    ASSERT_NEAR_MSG(mono_fm.advance, mono_probe.width / 4.0f, 0.001f, "mono advance matches measured cell width");

    ui_set_scale_ex(2.0f, 1.5f, 1.25f);
    const FlFontMetrics scaled_mono = fl_font_metrics(mono, 12.5f);
    const FlTextMetrics scaled_probe
        = fl_text_measure(FL_S("0000"), (FlTextStyle) { .font_id = mono, .font_size = 12.5f });
    ASSERT_NEAR_MSG(scaled_mono.line_height, scaled_probe.height, 0.001f, "scaled line height matches text measure");
    ASSERT_NEAR_MSG(scaled_mono.advance, scaled_probe.width / 4.0f, 0.001f, "scaled advance matches text measure");
    ui_set_scale_ex(1.0f, 1.0f, 1.0f);

    const FlFontMetrics prop_fm = fl_font_metrics(prop, 0.0f);
    ASSERT_GT_MSG(prop_fm.line_height, 0.0f, "proportional font reports line height");
    ASSERT_NEAR_MSG(prop_fm.advance, 0.0f, 0.0001f, "proportional font reports zero advance");
    const FlFontMetrics builtin_fm = fl_font_metrics(builtin, 0.0f);
    ASSERT_NEAR_MSG(builtin_fm.line_height, 24.0f, 0.001f, "built-in font reports line height");
    ASSERT_NEAR_MSG(builtin_fm.advance, 24.0f, 0.001f, "built-in font reports cell advance");
    check_font_metrics_zero(utest_result, 9999, "unknown font reports zeroed metrics");

    fl_font_set(mono);
    ASSERT_NEAR_MSG(fl_font_metrics(0, 0.0f).advance, mono_fm.advance, 0.001f, "font 0 resolves active mono advance");
    fl_font_set(prop);
    ASSERT_NEAR_MSG(fl_font_metrics(0, 0.0f).advance, 0.0f, 0.001f, "font 0 resolves active proportional advance");
}

UTEST(direct_ui_calls, font_queries_resolve_active_and_handle_invalid_fonts) {
    FlAppSettings settings = { .window_title = FL_S("font_queries"), .width = 64, .height = 64, .headless = true };
    FlApp* app = fl_app_create(&settings);
    ASSERT_TRUE_MSG(app != nullptr, "fl_app_create(headless) failed");
    FlUiCtx* ctx = g_ui_ctx;

    FlFontId mono
        = font_cache_load_font_memory(ctx->shared->font_cache, k_fixed_pitch_test_ttf, k_fixed_pitch_test_ttf_size, 18);
    FlFontId prop = font_cache_load_font_memory(ctx->shared->font_cache, k_uneven_pitch_test_ttf,
                                                k_uneven_pitch_test_ttf_size, 22);
    FlFontId partial
        = font_cache_load_font_memory(ctx->shared->font_cache, k_glyph_test_ttf, k_glyph_test_ttf_size, 16);
    FlFontId builtin = fl_font_load_default(24);
    ASSERT_TRUE_MSG(mono != FONT_ID_INVALID && prop != FONT_ID_INVALID && partial != FONT_ID_INVALID
                        && builtin != FONT_ID_INVALID,
                    "test fonts loaded");

    const FontQueryCase explicit_cases[] = {
        { mono, 18, true, "uniform printable ASCII is fixed pitch even with wider U+00E9" },
        { prop, 22, false, "explicit proportional font" },
        { partial, 16, false, "face missing printable ASCII keeps authored size and is not fixed pitch" },
        { builtin, 24, true, "built-in default font" },
        { 9999, 0, false, "unknown font" },
    };
    check_font_query_cases(utest_result, explicit_cases, sizeof_array(explicit_cases));
    RETURN_IF_TEST_FAILED();

    fl_font_set(mono);
    const FontQueryCase active_mono[] = { { 0, 18, true, "font 0 resolves to active monospace font" } };
    check_font_query_cases(utest_result, active_mono, sizeof_array(active_mono));
    RETURN_IF_TEST_FAILED();

    fl_font_set(prop);
    const FontQueryCase active_prop[] = { { 0, 22, false, "font 0 resolves to active proportional font" } };
    check_font_query_cases(utest_result, active_prop, sizeof_array(active_prop));
    RETURN_IF_TEST_FAILED();

    check_font_metrics_queries(utest_result, mono, prop, builtin);
    RETURN_IF_TEST_FAILED();

    FlFontId missing = fl_font_load(FL_S("/nonexistent_flowi_test_font.ttf"), 20);
    ASSERT_TRUE_CHECKS(TRUE_CHECK(missing != FONT_ID_INVALID, "missing font returns an async handle"),
                       TRUE_CHECK(!fl_font_ensure_loaded(), "missing font load reports failure"));
    const FontQueryCase failed_case[] = { { missing, 0, false, "failed font" } };
    check_font_query_cases(utest_result, failed_case, sizeof_array(failed_case));
    check_font_metrics_zero(utest_result, missing, "failed font reports zeroed metrics");

    fl_app_destroy(app);
}

typedef struct ScaleCase {
    float ui_scale;
    float text_scale;
    float pixel_aspect;
} ScaleCase;

static const FlCmdTextRun* draw_styled_run(FlString text, FlTextStyle style) {
    const FlPaintSpan* drawn = nullptr;
    ui_layout_area(.sizing = { .width = sizing_grow(), .height = sizing_grow() }) {
        struct Painter* p = g_ui_ctx->painter;
        void* slot = nullptr;
        painter_scope_push(p, &slot);
        fl_painter_text_styled(4.0f, 4.0f, text, style, ui_color(255, 255, 255, 255));
        painter_scope_pop(p);
        drawn = (const FlPaintSpan*)slot;
    }
    if (drawn == nullptr || drawn->first == nullptr) {
        return nullptr;
    }
    return (const FlCmdTextRun*)((const FlCmdHeader*)drawn->first->ir + 1);
}

static void check_scale_case(int* utest_result, FlUiCtx* ctx, FlFontId font, ScaleCase sc, FlVec2* out) {
    const FlString text = FL_S("AA");
    const FlTextStyle style = { .font_id = font, .font_size = 12.5f, .letter_spacing = 1.25f };
    const float ui_scale_x = sc.ui_scale * sc.pixel_aspect;
    ui_set_scale_ex(sc.ui_scale, sc.text_scale, sc.pixel_aspect);

    ui_update_begin(ctx);
    const FlTextMetrics measured = fl_text_measure(text, style);
    const FlTextMetrics measured_one = fl_text_measure(FL_S("A"), style);
    const FlFontMetrics vmetrics = fl_font_metrics(font, style.font_size);
    const float x0 = fl_text_offset_to_x(text, style, 0);
    const float x1 = fl_text_offset_to_x(text, style, 1);
    const float x_end = fl_text_offset_to_x(text, style, 2);
    const float x_past = fl_text_offset_to_x(text, style, 99);
    const FlCmdTextRun* run = draw_styled_run(text, style);
    const uint32_t off_neg = fl_text_x_to_offset(text, style, -1.0f);
    const uint32_t off_first = fl_text_x_to_offset(text, style, x1 * 0.5f);
    const uint32_t off_second = fl_text_x_to_offset(text, style, x1);
    const uint32_t off_end = fl_text_x_to_offset(text, style, x_end);
    ui_update_end(ctx, 1.0f / 60.0f);

    if (out != nullptr) {
        *out = (FlVec2) { .x = measured.width, .y = vmetrics.line_height };
    }
    EXPECT_TRUE_MSG(measured.width > 0.0f && vmetrics.line_height > 0.0f, "measurements are non-zero");
    if (run == nullptr) {
        EXPECT_TRUE_MSG(false, "the styled draw attached a paint span");
        return;
    }
    EXPECT_EQ_MSG((int)run->size, (int)font_cache_quantize_size_q4(style.font_size * sc.text_scale),
                  "painter run rasterizes at q4(font_size * text_scale)");
    EXPECT_EQ_MSG((int)run->glyph_count, 2, "two glyphs emitted for AA");

    const FlGlyph* glyphs = (const FlGlyph*)(run + 1);
    const FlShapedRun shaped
        = font_cache_shape_line(ctx->shared->font_cache, font, run->size, (TabbedLine) { text, style.tab_width });
    const float one_shaped_w
        = (float)font_cache_shape_line(ctx->shared->font_cache, font, run->size, (TabbedLine) { FL_S("A"), 0.0f }).width
          / 64.0f / ui_scale_x;
    const float drawn_step_x = (glyphs[1].x - glyphs[0].x) / ui_scale_x;
    const float drawn_width
        = (float)shaped.width / 64.0f / ui_scale_x + style.letter_spacing * sc.text_scale / sc.ui_scale;
    const float drawn_ascent = (glyphs[0].y - 4.0f * sc.ui_scale) / sc.ui_scale;

    EXPECT_EQ_MSG((int)shaped.count, 2, "shaped run matches emitted glyph count");
    EXPECT_NEAR_MSG(measured_one.width, one_shaped_w, 0.001f, "single glyph width matches shaped run");
    EXPECT_NEAR_MSG(measured.width, drawn_width, 0.001f, "width matches painter_text_styled in logical space");
    EXPECT_NEAR_MSG(measured.ascent, drawn_ascent, 0.001f, "ascent matches painter_text_styled baseline");
    EXPECT_NEAR_MSG(vmetrics.ascent, measured.ascent, 0.001f, "fl_font_metrics ascent matches fl_text_measure");
    EXPECT_NEAR_MSG(vmetrics.descent, measured.descent, 0.001f, "fl_font_metrics descent matches fl_text_measure");
    EXPECT_NEAR_MSG(vmetrics.line_height, measured.height, 0.001f, "fl_font_metrics height matches fl_text_measure");
    EXPECT_NEAR_MSG(x0, 0.0f, 0.001f, "offset_to_x(0) is 0");
    EXPECT_NEAR_MSG(x1, drawn_step_x, 0.001f, "offset_to_x(1) matches drawn glyph origin delta");
    EXPECT_NEAR_MSG(x_end, measured.width, 0.001f, "offset_to_x(len) matches measured width");
    EXPECT_NEAR_MSG(x_past, measured.width, 0.001f, "offset_to_x past end matches measured width");
    EXPECT_EQ_MSG((int)off_neg, 0, "x_to_offset before line returns 0");
    EXPECT_EQ_MSG((int)off_first, 0, "x_to_offset in first glyph returns 0");
    EXPECT_EQ_MSG((int)off_second, 1, "x_to_offset at exact offset_to_x(1) returns 1");
    EXPECT_EQ_MSG((int)off_end, 2, "x_to_offset at exact offset_to_x(len) returns length");
}

static void check_mid_frame_scale_change(int* utest_result, FlUiCtx* ctx, FlFontId font, FlTextStyle style) {
    const FlString text = FL_S("AA");
    ui_set_scale_ex(1.0f, 1.0f, 1.0f);
    ui_update_begin(ctx);
    ui_set_scale_ex(1.0f, 1.5f, 1.0f);
    const FlTextMetrics mid_measured = fl_text_measure(text, style);
    const FlFontMetrics mid_vmetrics = fl_font_metrics(font, style.font_size);
    const FlCmdTextRun* run_mid = draw_styled_run(text, style);
    ui_update_end(ctx, 1.0f / 60.0f);

    if (run_mid == nullptr) {
        EXPECT_TRUE_MSG(false, "mid-frame draw attached a span");
        return;
    }
    const FlGlyph* glyphs_mid = (const FlGlyph*)(run_mid + 1);
    EXPECT_EQ_MSG((int)run_mid->size, (int)font_cache_quantize_size_q4(style.font_size * 1.5f),
                  "mid-frame ui_set_scale_ex updates painter text size");
    EXPECT_NEAR_MSG(mid_measured.ascent, glyphs_mid[0].y - 4.0f, 0.001f,
                    "mid-frame measure ascent matches painter baseline");
    EXPECT_NEAR_MSG(mid_vmetrics.line_height, mid_measured.height, 0.001f, "mid-frame font_metrics matches measure");
}

static void check_fractional_hit_round_trip(int* utest_result, FlUiCtx* ctx) {
    FlFontId builtin = font_cache_load_default_font(ctx->shared->font_cache, 1);
    ui_set_scale_ex(1.3f, 1.0f, 1.0f);
    ui_update_begin(ctx);
    const FlString abcd = FL_S("ABCD");
    const FlTextStyle builtin_style = { .font_id = builtin };
    const float off3_x = fl_text_offset_to_x(abcd, builtin_style, 3);
    const uint32_t off3 = fl_text_x_to_offset(abcd, builtin_style, off3_x);
    ui_update_end(ctx, 1.0f / 60.0f);
    EXPECT_EQ_MSG((int)off3, 3, "x_to_offset matches exact offset_to_x(3) at ui_scale=1.3");
}

static void check_default_font_size_at_2x(int* utest_result, FlUiCtx* ctx, FlFontId font, u16 authored) {
    ui_set_scale(2.0f, 2.0f);
    ui_update_begin(ctx);
    const FlTextMetrics default_measured = fl_text_measure(FL_S("AA"), (FlTextStyle) { .font_id = 0 });
    const FlFontMetrics default_vmetrics = fl_font_metrics(0, 0.0f);
    const FlCmdTextRun* run_default = draw_styled_run(FL_S("AA"), (FlTextStyle) { .font_id = font });
    ui_update_end(ctx, 1.0f / 60.0f);

    if (run_default == nullptr) {
        EXPECT_TRUE_MSG(false, "default-size draw attached a span");
        return;
    }
    EXPECT_EQ_MSG((int)run_default->size, (int)font_cache_quantize_size_q4((float)authored * 2.0f),
                  "ui_update_begin hands the context's text_scale to the painter, so the run rasterizes at 2x");
    EXPECT_NEAR_MSG(default_vmetrics.line_height, default_measured.height, 0.001f,
                    "font_size 0 fl_font_metrics matches fl_text_measure at 2x");
}

UTEST(direct_ui_calls, scaled_measure_matches_painter_text_in_logical_space) {
    FlUiCtx* ctx = render_fixture_get();
    ASSERT_TRUE_MSG(ctx != nullptr, "render fixture creation failed");

    const u16 authored = 16;
    FlFontId font
        = font_cache_load_font_memory(ctx->shared->font_cache, k_glyph_test_ttf, k_glyph_test_ttf_size, authored);
    ASSERT_TRUE_MSG(font != FONT_ID_INVALID, "the embedded test font loads");
    fl_font_set(font);

    FlVec2 at_1 = { 0 };
    FlVec2 at_2 = { 0 };
    check_scale_case(utest_result, ctx, font, (ScaleCase) { 1.0f, 1.0f, 1.0f }, &at_1);
    check_scale_case(utest_result, ctx, font, (ScaleCase) { 2.0f, 2.0f, 1.0f }, &at_2);
    check_scale_case(utest_result, ctx, font, (ScaleCase) { 1.0f, 1.5f, 1.0f }, nullptr);
    check_scale_case(utest_result, ctx, font, (ScaleCase) { 1.0f, 1.0f, 2.0f }, nullptr);

    EXPECT_NEAR_MSG(at_2.x, at_1.x, 1.0f, "equal ui_scale/text_scale keeps logical width near 1x");
    EXPECT_NEAR_MSG(at_2.y, at_1.y, 1.0f, "equal ui_scale/text_scale keeps logical line height near 1x");

    const FlTextStyle style = { .font_id = font, .font_size = 12.5f, .letter_spacing = 1.25f };
    check_mid_frame_scale_change(utest_result, ctx, font, style);
    check_fractional_hit_round_trip(utest_result, ctx);
    check_default_font_size_at_2x(utest_result, ctx, font, authored);
    ui_set_scale(1.0f, 1.0f);
}

// The painter's styled draw call treats font_id 0 as the active font, the same rule fl_text_measure applies, so
// draw and measure agree.
UTEST(direct_ui_calls, painter_text_styled_resolves_the_active_font) {
    FlUiCtx* ctx = render_fixture_get();
    ASSERT_TRUE_MSG(ctx != nullptr, "render fixture creation failed");
    ui_set_scale(1.0f, 1.0f);
    FlFontId font = font_cache_load_default_font(ctx->shared->font_cache, 2);
    fl_font_set(font);

    ui_update_begin(ctx);
    const FlPaintSpan* by_active = nullptr;
    const FlPaintSpan* by_id = nullptr;
    ui_layout_area(.sizing = { .width = sizing_grow(), .height = sizing_grow() }) {
        struct Painter* p = g_ui_ctx->painter;
        ASSERT_TRUE_MSG(p != nullptr, "a painter is available inside the layout scope");
        void* slot_active = nullptr;
        painter_scope_push(p, &slot_active);
        fl_painter_text_styled(4.0f, 4.0f, FL_S("AA"), (FlTextStyle) { 0 }, ui_color(255, 255, 255, 255));
        painter_scope_pop(p);
        void* slot_id = nullptr;
        painter_scope_push(p, &slot_id);
        fl_painter_text_styled(4.0f, 4.0f, FL_S("AA"), (FlTextStyle) { .font_id = font }, ui_color(255, 255, 255, 255));
        painter_scope_pop(p);
        // The plain painter text call follows the same rule: font 0 draws with the active font.
        void* slot_plain = nullptr;
        painter_scope_push(p, &slot_plain);
        fl_painter_text(4.0f, 4.0f, FL_S("AA"), 0, ui_color(255, 255, 255, 255));
        painter_scope_pop(p);
        const FlPaintSpan* by_plain = (const FlPaintSpan*)slot_plain;
        ASSERT_TRUE_MSG(by_plain != nullptr && by_plain->first != nullptr, "plain text with font 0 draws");
        const FlCmdTextRun* run_plain = (const FlCmdTextRun*)((const FlCmdHeader*)by_plain->first->ir + 1);
        ASSERT_EQ_MSG((int)run_plain->font, (int)font, "fl_painter_text resolves font 0 to the active font");
        by_active = (const FlPaintSpan*)slot_active;
        by_id = (const FlPaintSpan*)slot_id;
    }

    ASSERT_TRUE_MSG(by_active != nullptr && by_active->first != nullptr, "font_id 0 draws through the active font");
    ASSERT_TRUE_MSG(by_id != nullptr && by_id->first != nullptr, "an explicit font id draws");
    const FlCmdTextRun* run_active = (const FlCmdTextRun*)((const FlCmdHeader*)by_active->first->ir + 1);
    const FlCmdTextRun* run_id = (const FlCmdTextRun*)((const FlCmdHeader*)by_id->first->ir + 1);
    ASSERT_EQ_MSG((int)run_active->font, (int)font, "font_id 0 resolves to the active font");
    ASSERT_EQ_MSG((int)run_id->font, (int)run_active->font, "both spellings resolve to the same font");
    const FlGlyph* g_active = (const FlGlyph*)(run_active + 1);
    const FlGlyph* g_id = (const FlGlyph*)(run_id + 1);
    ASSERT_TRUE_MSG(g_active[0].x == g_id[0].x && g_active[0].y == g_id[0].y && g_active[1].x == g_id[1].x,
                    "both spellings lay the run out identically");
    ui_update_end(ctx, 1.0f / 60.0f);
}

// The public effect call reaches the painter inside a live frame, when no scope is open.
UTEST(direct_ui_calls, painter_set_effect_reaches_the_body) {
    FlUiCtx* ctx = render_fixture_get();
    ASSERT_TRUE_MSG(ctx != nullptr, "render fixture creation failed");
    ui_set_scale(1.0f, 1.0f);

    ui_update_begin(ctx);
    const FlPaintSpan* painted = nullptr;
    ui_layout_area(.sizing = { .width = sizing_grow(), .height = sizing_grow() }) {
        struct Painter* p = g_ui_ctx->painter;
        ASSERT_TRUE_MSG(p != nullptr, "a painter is available inside the layout scope");
        void* slot = nullptr;
        painter_scope_push(p, &slot);
        fl_painter_set_effect(
            (FlEffect) { .kind = FlEffectKind_DropShadow, .color = { 0, 0, 0, 255 }, .off_y = 24.0f, .blur = 70.0f });
        fl_painter_rect(0.0f, 0.0f, 8.0f, 8.0f, ui_color(255, 255, 255, 255));
        painter_scope_pop(p);
        painted = (const FlPaintSpan*)slot;
    }

    ASSERT_TRUE_MSG(painted != nullptr && painted->first != nullptr, "the public painter calls drew");
    const FlCmdHeader* h = (const FlCmdHeader*)painted->first->ir;
    ASSERT_TRUE_MSG(h->kind == FlCmd_FillRect && (h->flags & FL_HAS_EFFECT) != 0,
                    "fl_painter_set_effect reaches the body: the later rect carries the effect");
    const FlEffect* fx = (const FlEffect*)((const FlCmdFillRect*)(h + 1) + 1);
    ASSERT_TRUE_MSG(fx->kind == FlEffectKind_DropShadow && fx->off_y == 24.0f && fx->blur == 70.0f,
                    "the effect crosses the public seam intact");
    ui_update_end(ctx, 1.0f / 60.0f);
}

// The public bar-row call reaches the painter inside a live frame, where the whole row (pointer and count)
// becomes one batched record.
UTEST(direct_ui_calls, painter_bars_reaches_the_body) {
    FlUiCtx* ctx = render_fixture_get();
    ASSERT_TRUE_MSG(ctx != nullptr, "render fixture creation failed");
    ui_set_scale(1.0f, 1.0f);

    ui_update_begin(ctx);
    const FlPaintSpan* painted = nullptr;
    ui_layout_area(.sizing = { .width = sizing_grow(), .height = sizing_grow() }) {
        struct Painter* p = g_ui_ctx->painter;
        ASSERT_TRUE_MSG(p != nullptr, "a painter is available inside the layout scope");
        void* slot = nullptr;
        painter_scope_push(p, &slot);
        FlBar bars[3] = { { 0.0f, 2.0f, 10.0f }, { 3.0f, 2.0f, -4.0f }, { 6.0f, 2.0f, 7.0f } };
        fl_painter_bars(100.0f, bars, 3, ui_color(200, 100, 50, 255));
        painter_scope_pop(p);
        painted = (const FlPaintSpan*)slot;
    }

    ASSERT_TRUE_MSG(painted != nullptr && painted->first != nullptr, "the public bar row drew");
    const FlCmdHeader* h = (const FlCmdHeader*)painted->first->ir;
    ASSERT_TRUE_MSG(h->kind == FlCmd_Bar, "one batched bar-set record carries the whole row");
    const FlCmdBarSet* bar_set = (const FlCmdBarSet*)(h + 1);
    ASSERT_TRUE_MSG(bar_set->baseline_y == 100.0f, "the baseline crosses the public seam");
    ASSERT_EQ_MSG(bar_set->bar_count, 3u, "the slice length becomes the record's bar count");
    const FlBar* rbars = (const FlBar*)(bar_set + 1);
    ASSERT_TRUE_MSG(rbars[2].x == 6.0f && rbars[2].w == 2.0f && rbars[2].h == 7.0f,
                    "the last bar survives the pointer+count seam, so the whole row does");
    ui_update_end(ctx, 1.0f / 60.0f);
}

UTEST(frame_api, setter_updates_persistent_frame_envelope_alpha) {
    FlUiCtx* ctx = render_fixture_get();
    ASSERT_TRUE_MSG(ctx != nullptr, "render fixture creation failed");
    ASSERT_EQ_MSG(ctx->global_alpha, 255, "frame opacity defaults to fully opaque");

    fl_frame_set_alpha(173);
    ASSERT_EQ_MSG(ctx->global_alpha, 173, "direct frame setter updates the envelope source");

    fl_frame_set_alpha(91);
    ASSERT_EQ_MSG(ctx->global_alpha, 91, "frame setter reaches the body");

    ui_update_begin(ctx);
    ui_update_end(ctx, 1.0f / 60.0f);
    ASSERT_EQ_MSG(s_render.submitted_global_alpha, 91, "submitted frame envelope captures the requested opacity");
    ASSERT_EQ_MSG(ctx->global_alpha, 91, "frame opacity persists across submission until changed");
    ASSERT_EQ_MSG(s_render.submitted_background.alpha, 255,
                  "frame opacity does not modify background composition opacity");

    fl_frame_set_alpha(255);
}

// ui_item_id_seed gives each item of a multi-item widget (radio group, tab strip) its id seed. It spreads the
// instance base so the item ranges of two nearby instance keys do not overlap, and for a fixed key it is a
// bijection in the index, so items within one widget never share an id.

static void assert_all_distinct(int* utest_result, const u32* values, int count, const char* message) {
    for (int i = 0; i < count; i++) {
        for (int j = i + 1; j < count; j++) {
            ASSERT_NE_MSG(values[i], values[j], message);
        }
    }
}

UTEST(widget_id, seed_is_bijection_within_one_instance) {
    // For a fixed instance key, distinct item indices map to distinct seeds. Otherwise two items in the same
    // widget would share per-item state and trip the duplicate-id assert.
    const u32 key = 0x00400000u;
    enum { N = 512 };
    static u32 seeds[N];
    for (u32 i = 0; i < N; i++) {
        seeds[i] = ui_item_id_seed(key, i);
    }
    assert_all_distinct(utest_result, seeds, N, "per-item seeds within one instance must be unique");
}

UTEST(widget_id, adjacent_instance_keys_do_not_collide) {
    // Covers the small gaps between adjacent 4- and 8-byte fields, with item counts well past any real radio
    // group or tab bar.
    const u32 base = 0x7ffe0100u;
    const u32 gaps[] = { 1, 2, 4, 8, 12, 16 };
    enum { ITEMS = 64 };
    for (size_t g = 0; g < sizeof_array(gaps); g++) {
        const u32 key_a = base;
        const u32 key_b = base + gaps[g];
        static u32 both[2 * ITEMS];
        int n = 0;
        for (u32 i = 0; i < ITEMS; i++) {
            both[n++] = ui_item_id_seed(key_a, i);
        }
        for (u32 i = 0; i < ITEMS; i++) {
            both[n++] = ui_item_id_seed(key_b, i);
        }
        assert_all_distinct(utest_result, both, n, "per-item seeds must not collide across adjacent instance keys");
        RETURN_IF_TEST_FAILED();
    }
}

// Hit testing is clipped. Clay culls against the screen and not against the clip rect, so an element that
// overflows its clip container reaches the hit test with its full bounding box.

// 60x120 placed at y=140 inside a 200x200 clip box, so 60px of it are inside the clip and 60px are cut away.
static void hit_clip_emit(FlUiCtx* ctx) {
    ui_update_begin(ctx);
    ui_layout_area(.sizing = { .width = sizing_grow(), .height = sizing_grow() },
                   .padding = { .left = 40, .top = 30 }) {
        ui_layout_area_id(ID("hc_clip"), .sizing = { sizing_fixed(200), sizing_fixed(200) },
                          .color = ui_color(50, 50, 60, 255),
                          .clip = { .horizontal = true, .vertical = true, .manual_scroll = true }) {
            ui_layout_area_id(ID("hc_item"), .sizing = { sizing_fixed(60), sizing_fixed(120) },
                              .color = ui_color(40, 200, 120, 255),
                              .placed = { .enabled = true, .offset = { 20.0f, 140.0f } }) {
                ui_item_behavior(ID("hc_item"), FlItemFlags_clickable, (FlWidgetConfig) { 0 });
            }
            // Entirely cut away by the clip box, while its own rect is well inside the 400x400 window.
            ui_layout_area_id(ID("hc_hidden"), .sizing = { sizing_fixed(60), sizing_fixed(60) },
                              .color = ui_color(200, 60, 40, 255),
                              .placed = { .enabled = true, .offset = { 20.0f, 260.0f } }) {
                ui_item_behavior(ID("hc_hidden"), FlItemFlags_clickable, (FlWidgetConfig) { 0 });
            }
        }
    }
    ui_update_end(ctx, 1.0f / 60.0f);
}

UTEST(hit_clip, an_overflowing_element_takes_input_only_where_it_paints) {
    ASSERT_TRUE_MSG(render_fixture_get() != nullptr, "render fixture creation failed");

    FlAppSettings settings = { .window_title = FL_S("hitclip"), .width = 400, .height = 400, .headless = true };
    FlApp* app = fl_app_create(&settings);
    ASSERT_TRUE_MSG(app != nullptr, "fl_app_create(headless) failed");
    FlUiCtx* ctx = g_ui_ctx;
    ASSERT_TRUE_MSG(ctx != nullptr, "fl_app_create did not establish a global UI context");

    ctx->ui_scale = 1.0f; // sizing_fixed() multiplies by ui_scale, so 1.0 keeps the rects exact
    ctx->layout_width = 400.0f;
    ctx->layout_height = 400.0f;
    Clay_SetLayoutDimensions((Clay_Dimensions) { .width = 400.0f, .height = 400.0f });

    hit_clip_emit(ctx);

    const u32 item_id = ui_layout_id_to_clay_id(ID("hc_item"));
    Clay_ElementData box = Clay_GetElementData((Clay_ElementId) { .id = ui_layout_id_to_clay_id(ID("hc_clip")) });
    Clay_ElementData item = Clay_GetElementData((Clay_ElementId) { .id = item_id });
    ASSERT_TRUE_MSG(box.found && item.found, "the clip container and its child must lay out");

    const f32 clip_bottom = box.boundingBox.y + box.boundingBox.height;
    const f32 item_bottom = item.boundingBox.y + item.boundingBox.height;
    ASSERT_GT_MSG(item_bottom, clip_bottom, "the child must overflow its clip container for this to test anything");
    ASSERT_LT_MSG(item.boundingBox.y, clip_bottom, "and part of it must survive the clip");

    const f32 x = item.boundingBox.x + item.boundingBox.width * 0.5f;

    ctx->input_state.mouse.x = x;
    ctx->input_state.mouse.y = (item.boundingBox.y + clip_bottom) * 0.5f;
    hit_clip_emit(ctx);
    ASSERT_EQ_MSG(item_id, ctx->hot_id, "over the part that survives the clip, the element is hot");

    ctx->input_state.mouse.y = (clip_bottom + item_bottom) * 0.5f;
    hit_clip_emit(ctx);
    ASSERT_NE_MSG(item_id, ctx->hot_id, "past the clip it paints nothing, so it must take no input either");

    // FlElementState.visible uses the same clip chain: it means inside the clip region, not only on screen.
    Clay_ElementData hidden_box
        = Clay_GetElementData((Clay_ElementId) { .id = ui_layout_id_to_clay_id(ID("hc_hidden")) });
    ASSERT_TRUE_MSG(hidden_box.found, "the fully clipped element must still lay out");
    ASSERT_GT_MSG(hidden_box.boundingBox.y, clip_bottom, "it must sit entirely past the clip");
    ASSERT_LT_MSG(hidden_box.boundingBox.y + hidden_box.boundingBox.height, ctx->layout_height,
                  "while its own rect stays on screen, where the screen test alone would call it visible");

    FlElementState hidden = ui_get_element_state(ID("hc_hidden"));
    FlElementState shown = ui_get_element_state(ID("hc_item"));
    ASSERT_TRUE_MSG(hidden.found && shown.found, "both elements must report state");
    ASSERT_FALSE_MSG(hidden.visible, "an element the clip chain cuts away entirely is not visible");
    ASSERT_TRUE_MSG(shown.visible, "an element that survives the clip in part stays visible");

    fl_app_destroy(app);
}

// An element with both a background and a clip gets two render commands under one id. Its hit-test state still
// advances once per frame, so the focus-gained edge is reported.

static void hit_once_emit(FlUiCtx* ctx) {
    ui_update_begin(ctx);
    ui_layout_area(.sizing = { .width = sizing_grow(), .height = sizing_grow() }) {
        ui_layout_area_id(ID("ho_item"), .sizing = { sizing_fixed(100), sizing_fixed(100) },
                          .color = ui_color(50, 50, 60, 255),
                          .clip = { .horizontal = true, .vertical = true, .manual_scroll = true }) {
            ui_item_behavior(ID("ho_item"), FlItemFlags_clickable, (FlWidgetConfig) { 0 });
        }
    }
    ui_update_end(ctx, 1.0f / 60.0f);
}

UTEST(hit_clip, a_background_and_clip_update_the_item_once_per_frame) {
    ASSERT_TRUE_MSG(render_fixture_get() != nullptr, "render fixture creation failed");

    FlAppSettings settings = { .window_title = FL_S("hitonce"), .width = 400, .height = 400, .headless = true };
    FlApp* app = fl_app_create(&settings);
    ASSERT_TRUE_MSG(app != nullptr, "fl_app_create(headless) failed");
    FlUiCtx* ctx = g_ui_ctx;
    ASSERT_TRUE_MSG(ctx != nullptr, "fl_app_create did not establish a global UI context");

    ctx->ui_scale = 1.0f;
    ctx->layout_width = 400.0f;
    ctx->layout_height = 400.0f;
    Clay_SetLayoutDimensions((Clay_Dimensions) { .width = 400.0f, .height = 400.0f });

    hit_once_emit(ctx);
    const u32 item_id = ui_layout_id_to_clay_id(ID("ho_item"));
    ItemState* item = hashmap_get(&ctx->shared->item_state, item_id);
    ASSERT_TRUE_MSG(item != nullptr, "the behavior call must create the item");
    ASSERT_FALSE(item->state.focused);

    const u64 pass_before = ctx->shared->hit_test_pass;
    ctx->focused_id = item_id;
    hit_once_emit(ctx);
    ASSERT_EQ_MSG(ctx->shared->hit_test_pass, pass_before + 1, "one hit-test pass per frame");
    ASSERT_EQ_MSG(item->hit_pass, ctx->shared->hit_test_pass, "the item was updated in that pass");
    ASSERT_TRUE_MSG(item->state.focused, "focus is picked up in the frame it is set");
    ASSERT_FALSE_MSG(item->was_focused, "the focus-gained edge must survive the element's second command");

    hit_once_emit(ctx);
    ASSERT_TRUE_MSG(item->was_focused, "the edge is consumed by the next frame's update");

    ctx->focused_id = 0;
    fl_app_destroy(app);
}

// Clay emits an overlay-color marker under the element's id, with a zero box, ahead of the element's own
// commands. The marker has no geometry, so it does not count as the element's hit-test update.

static void hit_overlay_emit(FlUiCtx* ctx) {
    ui_update_begin(ctx);
    ui_layout_area(.sizing = { .width = sizing_grow(), .height = sizing_grow() }) {
        fl_layout_start(ID("hov_item"));
        Clay__ConfigureOpenElement((Clay_ElementDeclaration) {
            .layout.sizing = { .width = CLAY_SIZING_FIXED(100), .height = CLAY_SIZING_FIXED(100) },
            .backgroundColor = { 50, 50, 60, 255 },
            .overlayColor = { 0, 0, 0, 100 },
        });
        ui_item_behavior(ID("hov_item"), FlItemFlags_clickable, (FlWidgetConfig) { 0 });
        fl_layout_end();
    }
    ui_update_end(ctx, 1.0f / 60.0f);
}

UTEST(hit_clip, an_element_with_an_overlay_color_still_takes_hover) {
    ASSERT_TRUE_MSG(render_fixture_get() != nullptr, "render fixture creation failed");

    FlAppSettings settings = { .window_title = FL_S("hitoverlay"), .width = 400, .height = 400, .headless = true };
    FlApp* app = fl_app_create(&settings);
    ASSERT_TRUE_MSG(app != nullptr, "fl_app_create(headless) failed");
    FlUiCtx* ctx = g_ui_ctx;
    ASSERT_TRUE_MSG(ctx != nullptr, "fl_app_create did not establish a global UI context");

    ctx->ui_scale = 1.0f;
    ctx->layout_width = 400.0f;
    ctx->layout_height = 400.0f;
    Clay_SetLayoutDimensions((Clay_Dimensions) { .width = 400.0f, .height = 400.0f });

    hit_overlay_emit(ctx);
    const u32 item_id = ui_layout_id_to_clay_id(ID("hov_item"));
    Clay_ElementData box = Clay_GetElementData((Clay_ElementId) { .id = item_id });
    ASSERT_TRUE_MSG(box.found, "the overlaid element must lay out");

    ctx->input_state.mouse.x = box.boundingBox.x + box.boundingBox.width * 0.5f;
    ctx->input_state.mouse.y = box.boundingBox.y + box.boundingBox.height * 0.5f;
    hit_overlay_emit(ctx);
    ASSERT_EQ_MSG(item_id, ctx->hot_id, "the pointer over an overlaid element makes it hot");

    ctx->input_state.mouse.x = -10.0f;
    ctx->input_state.mouse.y = -10.0f;
    fl_app_destroy(app);
}

// Opens levels clip containers that do not restrict, then one that restricts to 200x100. Inside that one are a
// further clip container, which is the push past the walk's stack capacity, and after it closes an item tall
// enough to reach past the restricting clip's bottom edge.

static void hit_clip_deep_nest(int levels) {
    if (levels > 0) {
        ui_layout_area_id(ID_INT("hc_deep", (u32)levels), .sizing = { sizing_fixed(200), sizing_fixed(200) },
                          .clip = { .horizontal = true, .vertical = true, .manual_scroll = true }) {
            hit_clip_deep_nest(levels - 1);
        }
        return;
    }

    ui_layout_area_id(ID("hc_deep_limit"), .sizing = { sizing_fixed(200), sizing_fixed(100) },
                      .clip = { .horizontal = true, .vertical = true, .manual_scroll = true }) {
        ui_layout_area_id(ID("hc_deep_over"), .sizing = { sizing_fixed(200), sizing_fixed(200) },
                          .clip = { .horizontal = true, .vertical = true, .manual_scroll = true },
                          .placed = { .enabled = true, .offset = { 0.0f, 0.0f } }) {}
        ui_layout_area_id(ID("hc_deep_item"), .sizing = { sizing_fixed(60), sizing_fixed(120) },
                          .color = ui_color(40, 200, 120, 255),
                          .placed = { .enabled = true, .offset = { 20.0f, 40.0f } }) {
            ui_item_behavior(ID("hc_deep_item"), FlItemFlags_clickable, (FlWidgetConfig) { 0 });
        }
    }
}

static void hit_clip_deep_emit(FlUiCtx* ctx) {
    ui_update_begin(ctx);
    ui_layout_area(.sizing = { .width = sizing_grow(), .height = sizing_grow() }) {
        hit_clip_deep_nest(31); // 31 + the restricting one == UI_HIT_CLIP_STACK_MAX, so the one inside it is dropped
    }
    ui_update_end(ctx, 1.0f / 60.0f);
}

// Past the clip stack's capacity a push is dropped, and its matching pop cancels the drop without popping a clip
// that is still in force. The software renderer's scissor stack keeps the same balance
// (render.scissor_stack_deep_nesting_balanced).

UTEST(hit_clip, a_push_past_the_stack_capacity_does_not_pop_a_live_clip) {
    ASSERT_TRUE_MSG(render_fixture_get() != nullptr, "render fixture creation failed");

    FlAppSettings settings = { .window_title = FL_S("hitclipdeep"), .width = 400, .height = 400, .headless = true };
    FlApp* app = fl_app_create(&settings);
    ASSERT_TRUE_MSG(app != nullptr, "fl_app_create(headless) failed");
    FlUiCtx* ctx = g_ui_ctx;
    ASSERT_TRUE_MSG(ctx != nullptr, "fl_app_create did not establish a global UI context");

    ctx->ui_scale = 1.0f;
    ctx->layout_width = 400.0f;
    ctx->layout_height = 400.0f;
    Clay_SetLayoutDimensions((Clay_Dimensions) { .width = 400.0f, .height = 400.0f });

    hit_clip_deep_emit(ctx);

    const u32 item_id = ui_layout_id_to_clay_id(ID("hc_deep_item"));
    Clay_ElementData limit
        = Clay_GetElementData((Clay_ElementId) { .id = ui_layout_id_to_clay_id(ID("hc_deep_limit")) });
    Clay_ElementData item = Clay_GetElementData((Clay_ElementId) { .id = item_id });
    ASSERT_TRUE_MSG(limit.found && item.found, "the deep nest must lay out");

    const f32 limit_bottom = limit.boundingBox.y + limit.boundingBox.height;
    const f32 item_bottom = item.boundingBox.y + item.boundingBox.height;
    ASSERT_GT_MSG(item_bottom, limit_bottom, "the item must overflow the restricting clip");
    ASSERT_LT_MSG(item.boundingBox.y, limit_bottom, "and part of it must survive it");

    const f32 x = item.boundingBox.x + item.boundingBox.width * 0.5f;

    ctx->input_state.mouse.x = x;
    ctx->input_state.mouse.y = (item.boundingBox.y + limit_bottom) * 0.5f;
    hit_clip_deep_emit(ctx);
    ASSERT_EQ_MSG(item_id, ctx->hot_id, "control: inside the restricting clip the item is hot at this depth");

    ctx->input_state.mouse.y = (limit_bottom + item_bottom) * 0.5f;
    hit_clip_deep_emit(ctx);
    ASSERT_NE_MSG(item_id, ctx->hot_id,
                  "the dropped over-capacity push must not take the restricting clip off the stack with it");

    fl_app_destroy(app);
}

// Emits element_pairs text-bearing containers (>8192 Clay elements when >=4500), clip_count clip containers
// with prefix-namespaced IDs, and a trailing sentinel box.
static void emit_capacity_stress_frame(FlUiCtx* ctx, u32 element_pairs, u32 clip_count, FlString clip_prefix,
                                       FlString sentinel_name) {
    const FlColor white = { 240, 240, 240, 255 };
    const FlColor sentinel_color = { 220, 40, 200, 255 };
    const FlString span = FL_S("tok");

    ui_update_begin(ctx);
    ui_layout_area_id(ID("cap_root"), .sizing = { .width = sizing_grow(), .height = sizing_grow() },
                      .direction = FlLayoutDirection_TopToBottom) {
        ui_layout_area_id(ID("cap_spans"), .sizing = { .width = sizing_fixed(64), .height = sizing_fixed(32) },
                          .direction = FlLayoutDirection_TopToBottom, .clip = { .vertical = true }) {
            for_count(i, element_pairs) {
                ui_layout_area_id(ID_INT("cap_span_box", (u32)i), .sizing = { sizing_fixed(32), sizing_fixed(12) }) {
                    fl_text_styled(span,
                                   (FlTextConfig) { .valign = FlTextVAlign_Center, .color = white, .no_wrap = true });
                }
            }
        }

        ui_layout_area_id(ID("cap_clips"), .sizing = { .width = sizing_fixed(64), .height = sizing_fixed(32) },
                          .direction = FlLayoutDirection_TopToBottom, .clip = { .vertical = true }) {
            for_count(i, clip_count) {
                ui_layout_area_id(((FlLayoutId) { .name = clip_prefix, .id = (u32)i }),
                                  .sizing = { sizing_fixed(16), sizing_fixed(4) },
                                  .clip = { .horizontal = true, .vertical = true }) {}
            }
        }

        ui_layout_area_id(((FlLayoutId) { .name = sentinel_name, .id = 0 }),
                          .sizing = { sizing_fixed(16), sizing_fixed(16) }, .color = sentinel_color) {}
    }
    ui_update_end(ctx, 1.0f / 60.0f);
}

static bool element_is_laid_out(FlLayoutId id) {
    Clay_ElementData data = Clay_GetElementData((Clay_ElementId) { .id = ui_layout_id_to_clay_id(id) });
    return data.found && data.boundingBox.width > 0.0f && data.boundingBox.height > 0.0f;
}

UTEST(clay_capacity, default_handles_many_elements_text_and_churning_clips) {
    FlAppSettings settings = { .window_title = FL_S("clay_cap"), .width = 128, .height = 128, .headless = true };
    FlApp* app = fl_app_create(&settings);
    ASSERT_TRUE_MSG(app != nullptr, "fl_app_create(headless) failed");
    FlUiCtx* ctx = g_ui_ctx;

    ASSERT_EQ_MSG(Clay_GetMaxElementCount(), (i32)UI_DEFAULT_CLAY_MAX_ELEMENTS, "default max elements");
    ASSERT_EQ_MSG(Clay_GetMaxMeasureTextCacheWordCount(), (i32)(UI_DEFAULT_CLAY_MAX_ELEMENTS * 2u),
                  "default text cache words");

    // 4500 container+text pairs (~9000 elements) plus 1200 clip containers exceed 8192 elements and 1024 clips.
    emit_capacity_stress_frame(ctx, 4500, 1200, FL_S("cap_clip_a"), FL_S("cap_sentinel_1"));
    ASSERT_EQ_MSG(ctx->clay_error_count, 0u, "frame 1 must not trigger Clay capacity errors");
    ASSERT_TRUE_MSG(element_is_laid_out(ID_INT("cap_span_box", 4499)), "final text container must not be truncated");
    ASSERT_TRUE_MSG(element_is_laid_out(ID_INT("cap_clip_a", 1199)), "final clip container must not be truncated");
    ASSERT_TRUE_MSG(element_is_laid_out(ID("cap_sentinel_1")), "trailing sentinel must lay out in frame 1");

    // Frame 2 swaps in 1200 distinct clip IDs so 2400 scrollContainerDatas entries coexist under 2-frame retention.
    emit_capacity_stress_frame(ctx, 16, 1200, FL_S("cap_clip_b"), FL_S("cap_sentinel_2"));
    ASSERT_EQ_MSG(ctx->clay_error_count, 0u, "frame 2 clip churn must not trigger Clay capacity errors");
    ASSERT_TRUE_MSG(element_is_laid_out(ID_INT("cap_clip_b", 1199)), "churned clip container must lay out");
    ASSERT_TRUE_MSG(element_is_laid_out(ID("cap_sentinel_2")), "trailing sentinel must lay out in frame 2");

    fl_app_destroy(app);
}

UTEST(clay_capacity, render_command_headroom_exceeds_element_count) {
    const FlHostSettings settings = { .render_width = 256, .render_height = 256, .max_elements = 2048 };
    FlHost* host = fl_host_create(s_arena, &settings);
    ASSERT_TRUE_MSG(host != nullptr, "fl_host_create failed");
    FlUiCtx* ctx = host_window_context(host);

    const FlColor fill = ui_color(60, 120, 200, 255);
    const FlColor border = ui_color(200, 220, 80, 255);

    // Each clipped + filled + bordered box emits 4 Clay render commands (scissor start, rect, border, scissor end).
    // 900 visible boxes in a 30x30 grid emit ~3600 render commands, exceeding max_elements (2048) within 2x headroom.
    ui_update_begin(ctx);
    ui_layout_area_id(ID("rc_root"), .sizing = { .width = sizing_grow(), .height = sizing_grow() },
                      .direction = FlLayoutDirection_TopToBottom) {
        for_count(row, 30) {
            ui_layout_area_id(ID_INT("rc_row", (u32)row),
                              .sizing = { .width = sizing_grow(), .height = sizing_fixed(8) },
                              .direction = FlLayoutDirection_LeftToRight) {
                for_count(col, 30) {
                    u32 idx = (u32)(row * 30 + col);
                    ui_layout_area_id(ID_INT("rc_box", idx), .sizing = { sizing_fixed(8), sizing_fixed(8) },
                                      .color = fill, .clip = { .horizontal = true, .vertical = true },
                                      .border = { .color = border, .width = { 1, 1, 1, 1 } }) {}
                }
            }
        }
    }
    ui_update_end(ctx, 1.0f / 60.0f);

    ASSERT_EQ_MSG(ctx->clay_error_count, 0u, "render command headroom must prevent capacity errors");
    ASSERT_GT_MSG(ui_get_render_command_count(), 2048, "emitted render commands must exceed max_elements");
    ASSERT_TRUE_MSG(element_is_laid_out(ID_INT("rc_box", 899)), "final grid box must lay out");

    fl_host_destroy(host);
}

UTEST(clay_capacity, custom_overrides_multi_window_and_validation) {
    const FlHostSettings custom = {
        .render_width = 64,
        .render_height = 64,
        .max_elements = 4096,
        .max_text_cache_words = 12288,
    };
    FlHost* host = fl_host_create(s_arena, &custom);
    ASSERT_TRUE_MSG(host != nullptr, "fl_host_create with custom limits failed");
    FlUiCtx* first = host_window_context(host);

    ASSERT_EQ_MSG(Clay_GetMaxElementCount(), 4096, "custom max_elements applied");
    ASSERT_EQ_MSG(Clay_GetMaxMeasureTextCacheWordCount(), 12288, "custom max_text_cache_words applied");

    // Creating a second window while the first is current inherits the shared limits without mutating the first.
    FlUiCtx* second = ui_create(s_arena, first->shared);
    ASSERT_TRUE_MSG(second != nullptr, "second-window ui_create failed");
    ASSERT_EQ_MSG(Clay_GetMaxElementCount(), 4096, "second window inherits max_elements");
    ASSERT_EQ_MSG(Clay_GetMaxMeasureTextCacheWordCount(), 12288, "second window inherits max_text_cache_words");

    ui_make_current(first);
    ASSERT_EQ_MSG(Clay_GetMaxElementCount(), 4096, "first window max_elements preserved");
    ui_destroy(second);
    fl_host_destroy(host);

    // Out-of-range limits fail creation cleanly.
    const FlHostSettings too_small_el = { .render_width = 64, .render_height = 64, .max_elements = 1 };
    ASSERT_TRUE_MSG(fl_host_create(s_arena, &too_small_el) == nullptr, "max_elements = 1 rejected");

    const FlHostSettings too_large_el
        = { .render_width = 64, .render_height = 64, .max_elements = UI_MAX_CLAY_ELEMENTS + 1u };
    ASSERT_TRUE_MSG(fl_host_create(s_arena, &too_large_el) == nullptr, "oversized max_elements rejected");

    const FlHostSettings too_small_words = { .render_width = 64, .render_height = 64, .max_text_cache_words = 1 };
    ASSERT_TRUE_MSG(fl_host_create(s_arena, &too_small_words) == nullptr, "max_text_cache_words = 1 rejected");

    FlAppSettings bad_app = {
        .window_title = FL_S("bad_cap"),
        .width = 64,
        .height = 64,
        .headless = true,
        .max_text_cache_words = UI_MAX_CLAY_TEXT_CACHE_WORDS + 1u,
    };
    ASSERT_TRUE_MSG(fl_app_create(&bad_app) == nullptr, "oversized app max_text_cache_words rejected");
}

static void emit_small_text_frame(FlUiCtx* ctx) {
    const FlColor white = { 240, 240, 240, 255 };
    ui_update_begin(ctx);
    ui_layout_area_id(ID("sm_root"), .sizing = { .width = sizing_grow(), .height = sizing_grow() },
                      .direction = FlLayoutDirection_TopToBottom) {
        ui_layout_area_id(ID("sm_box"), .sizing = { sizing_fixed(48), sizing_fixed(16) }) {
            fl_text_styled(FL_S("ok"),
                           (FlTextConfig) { .valign = FlTextVAlign_Center, .color = white, .no_wrap = true });
        }
    }
    ui_update_end(ctx, 1.0f / 60.0f);
}

UTEST(clay_capacity, small_and_asymmetric_limits_measure_text_and_churn_clips) {
    // Small and asymmetric text-cache limits exercise measureTextHashMap bucket indexing.
    const FlHostSettings small = {
        .render_width = 64,
        .render_height = 64,
        .max_elements = 8,
        .max_text_cache_words = 8,
    };
    FlHost* h_small = fl_host_create(s_arena, &small);
    ASSERT_TRUE_MSG(h_small != nullptr, "small capacity host failed");
    FlUiCtx* c_small = host_window_context(h_small);
    emit_small_text_frame(c_small);
    ASSERT_EQ_MSG(c_small->clay_error_count, 0u, "small text cache must not error");
    ASSERT_TRUE_MSG(element_is_laid_out(ID("sm_box")), "small text container must lay out");
    fl_host_destroy(h_small);

    const FlHostSettings asym = {
        .render_width = 64,
        .render_height = 64,
        .max_elements = 64,
        .max_text_cache_words = 4096,
    };
    FlHost* h_asym = fl_host_create(s_arena, &asym);
    ASSERT_TRUE_MSG(h_asym != nullptr, "asymmetric capacity host failed");
    FlUiCtx* c_asym = host_window_context(h_asym);
    emit_small_text_frame(c_asym);
    ASSERT_EQ_MSG(c_asym->clay_error_count, 0u, "asymmetric text cache must not error");
    ASSERT_TRUE_MSG(element_is_laid_out(ID("sm_box")), "asymmetric text container must lay out");
    fl_host_destroy(h_asym);

    // Custom max_elements = 3072 churning 1200 + 1200 distinct clip IDs across 2 frames stays within the persistent
    // element hash map (2400 < 3072) while exceeding the old fixed 1024 scrollContainerDatas cap.
    const FlHostSettings churn = { .render_width = 128, .render_height = 128, .max_elements = 3072 };
    FlHost* h_churn = fl_host_create(s_arena, &churn);
    ASSERT_TRUE_MSG(h_churn != nullptr, "churn capacity host failed");
    FlUiCtx* c_churn = host_window_context(h_churn);
    emit_capacity_stress_frame(c_churn, 4, 1200, FL_S("churn_a"), FL_S("churn_s1"));
    emit_capacity_stress_frame(c_churn, 4, 1200, FL_S("churn_b"), FL_S("churn_s2"));
    ASSERT_EQ_MSG(c_churn->clay_error_count, 0u, "custom-limit clip churn must not error");
    ASSERT_TRUE_MSG(element_is_laid_out(ID_INT("churn_b", 1199)), "final churned clip must lay out");
    ASSERT_TRUE_MSG(element_is_laid_out(ID("churn_s2")), "churn sentinel must lay out");
    fl_host_destroy(h_churn);
}

UTEST(ui_calls, scale_invariants_and_drag_threshold_respect_pixel_aspect) {
    FlAppSettings settings
        = { .window_title = FL_S("scale_invariants"), .width = 256, .height = 128, .headless = true };
    FlApp* app = fl_app_create(&settings);
    ASSERT_TRUE_MSG(app != nullptr, "headless app creation failed");
    FlUiCtx* ctx = g_ui_ctx;

    ui_set_scale_ex(0.0f, -2.0f, NAN);
    ASSERT_NEAR_MSG(ui_scale_y(ctx), 1.0f, 1e-6f, "non-positive ui_scale sanitizes to 1");
    ASSERT_NEAR_MSG(ctx->text_scale, 1.0f, 1e-6f, "negative text_scale sanitizes to 1");
    ASSERT_NEAR_MSG(ui_scale_x(ctx), 1.0f, 1e-6f, "NaN pixel_aspect sanitizes to 1");

    // scale_x = 1.0, scale_y = 2.0: a 5px physical vertical drag is 2.5 logical px (under 4),
    // while a 5px physical horizontal drag is 5 logical px (past 4).
    ui_set_scale_ex(2.0f, 2.0f, 0.5f);
    FlInputState* in = &ctx->input_state;
    in->mouse.position_valid = true;
    in->mouse.x = 50.0f;
    in->mouse.y = 50.0f;
    in->mouse.buttons[FlMouseButton_Left] = true;
    in->mouse.buttons_pressed[FlMouseButton_Left] = true;
    ui_input_update(ctx, 1.0 / 60.0);

    in->mouse.y = 55.0f;
    ui_input_update(ctx, 1.0 / 60.0);
    ASSERT_FALSE_MSG(ui_drag_past_threshold(ctx, UI_MOUSE_DRAG_THRESHOLD),
                     "5 physical px vertically at ui_scale=2 is 2.5 logical px (under threshold)");

    in->mouse.x = 55.0f;
    in->mouse.y = 50.0f;
    ui_input_update(ctx, 1.0 / 60.0);
    ASSERT_TRUE_MSG(ui_drag_past_threshold(ctx, UI_MOUSE_DRAG_THRESHOLD),
                    "5 physical px horizontally at scale_x=1 is 5 logical px (past threshold)");

    in->mouse.buttons[FlMouseButton_Left] = false;
    ui_input_update(ctx, 1.0 / 60.0);
    fl_app_destroy(app);
}
