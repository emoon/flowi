// UI switch, slider and scrollbar tests

#include "widgets/common.h"
#include <float.h>
#include <limits.h>
#include <math.h>

// The switch shares the checkbox's click and activate behavior (it toggles a bool*) and has a 0..1 knob animation
// that eases toward the on or off target. The case uses the FlUiCtx directly with a fixed dt and checks the
// toggle, the returned signal, and that the knob animation moves toward its target.
UTEST(ui_switch, toggles_and_animates) {
    FlUiCtx* ctx = render_fixture_get();
    ASSERT_TRUE_MSG(ctx != nullptr, "render fixture creation failed");

    // ui_scale is 1.0, and a fixed dt makes the animation deterministic.
    ctx->layout_width = 1920.0f;
    ctx->layout_height = 1080.0f;
    ui_set_scale(1.0f, 1.0f);
    const float dt = 1.0f / 60.0f;
    ctx->delta_time = dt;

    const FlLayoutId sw_id = { .name = FL_S("test_switch"), .id = 0 };
    const u32 sw_clay = ui_layout_id_to_clay_id(sw_id);

    bool value = false;

#define SWITCH_FRAME(sig_out)                                        \
    do {                                                             \
        ui_update_begin(ctx);                                        \
        ui_layout_area(.sizing = { sizing_grow(), sizing_grow() }) { \
            (sig_out) = ui_switch(FL_S("test_switch"), &value);      \
        }                                                            \
        ui_update_end(ctx, dt);                                      \
    } while (0)

    FlSignal sig = { 0 };

    // Frame 1: lay out the switch once so its ItemState exists and the knob starts off (0.0).
    ctx->mouse_pressed_this_frame = false;
    ctx->mouse_released_this_frame = false;
    SWITCH_FRAME(sig);

    ItemState* item = hashmap_get(&ctx->shared->item_state, sw_clay);
    ASSERT_TRUE_MSG(item != nullptr, "switch registered an interactive item");
    ASSERT_NEAR_MSG((double)item->check_anim_t, 0.0, 1e-6, "knob starts at the off position");

    // Mark the switch hot so the fast tap in the next frame registers as a click. This skips the frames hover
    // takes to propagate (hover -> hot_id -> state.hot).
    item->state.hot = 1;

    // Frame 2: a fast tap (pressed and released in the same frame) on the hot switch toggles the bool on.
    ctx->mouse_pressed_this_frame = true;
    ctx->mouse_released_this_frame = true;
    SWITCH_FRAME(sig);
    ASSERT_TRUE_MSG(sig.clicked, "fast tap on the hot switch returns a clicked signal");
    ASSERT_TRUE_MSG(value, "click toggled the bool on");

    float prev = -1.0f;
    for (int i = 0; i < 90; i++) {
        ctx->mouse_pressed_this_frame = false;
        ctx->mouse_released_this_frame = false;
        SWITCH_FRAME(sig);
        item = hashmap_get(&ctx->shared->item_state, sw_clay);
        ASSERT_GE_MSG((double)item->check_anim_t, (double)prev, "knob animation moves toward on, never backward");
        prev = item->check_anim_t;
    }
    ASSERT_NEAR_MSG((double)item->check_anim_t, 1.0, 1e-3, "knob settles at the on position");

    // A second fast tap toggles the bool back off.
    item = hashmap_get(&ctx->shared->item_state, sw_clay);
    item->state.hot = 1;
    ctx->mouse_pressed_this_frame = true;
    ctx->mouse_released_this_frame = true;
    SWITCH_FRAME(sig);
    ASSERT_TRUE_MSG(sig.clicked, "second fast tap returns a clicked signal");
    ASSERT_FALSE_MSG(value, "second click toggled the bool off");

    item = hashmap_get(&ctx->shared->item_state, sw_clay);
    const float off_start = item->check_anim_t;
    ASSERT_GT_MSG((double)off_start, 0.5, "knob is still near the on position right after toggling off");
    for (int i = 0; i < 90; i++) {
        ctx->mouse_pressed_this_frame = false;
        ctx->mouse_released_this_frame = false;
        SWITCH_FRAME(sig);
    }
    item = hashmap_get(&ctx->shared->item_state, sw_clay);
    ASSERT_LT_MSG((double)item->check_anim_t, (double)off_start, "knob moved back toward off");
    ASSERT_NEAR_MSG((double)item->check_anim_t, 0.0, 1e-3, "knob settles at the off position");

    ctx->mouse_pressed_this_frame = false;
    ctx->mouse_released_this_frame = false;

#undef SWITCH_FRAME
}

// Mounting an already-checked toggle (or remounting one after its ItemState retired while a screen was closed)
// starts settled at 1.0 instead of replaying an off-to-on animation; subsequent flips still animate smoothly.
UTEST(ui_switch, mounts_settled_when_initially_on_and_after_reopen) {
    FlUiCtx* ctx = render_fixture_get();
    ASSERT_TRUE_MSG(ctx != nullptr, "render fixture creation failed");

    ctx->layout_width = 1920.0f;
    ctx->layout_height = 1080.0f;
    ui_set_scale(1.0f, 1.0f);
    const float dt = 1.0f / 60.0f;
    ctx->delta_time = dt;

    const FlLayoutId sw_id = { .name = FL_S("test_switch_settled"), .id = 0 };
    const FlLayoutId cb_id = { .name = FL_S("test_checkbox_settled"), .id = 0 };
    const u32 sw_clay = ui_layout_id_to_clay_id(sw_id);
    const u32 cb_clay = ui_layout_id_to_clay_id(cb_id);

    bool sw_on = true;
    bool cb_on = true;

#define SETTLED_FRAME(show_toggles)                                  \
    do {                                                             \
        ui_update_begin(ctx);                                        \
        ui_layout_area(.sizing = { sizing_grow(), sizing_grow() }) { \
            if (show_toggles) {                                      \
                ui_switch(FL_S("test_switch_settled"), &sw_on);      \
                ui_checkbox(FL_S("test_checkbox_settled"), &cb_on);  \
            }                                                        \
        }                                                            \
        ui_update_end(ctx, dt);                                      \
    } while (0)

    SETTLED_FRAME(true);
    ItemState* sw = hashmap_get(&ctx->shared->item_state, sw_clay);
    ItemState* cb = hashmap_get(&ctx->shared->item_state, cb_clay);
    ASSERT_TRUE_MSG(sw != nullptr && cb != nullptr, "toggles registered interactive items");
    ASSERT_NEAR_MSG((double)sw->check_anim_t, 1.0, 1e-6, "switch starts settled on without animating");
    ASSERT_NEAR_MSG((double)cb->check_anim_t, 1.0, 1e-6, "checkbox starts settled on without animating");

    // Unmount for a frame so retire_stale_items evicts both ItemStates, then reopen the screen.
    SETTLED_FRAME(false);
    ASSERT_TRUE_MSG(hashmap_get(&ctx->shared->item_state, sw_clay) == nullptr, "switch state retired while unmounted");

    SETTLED_FRAME(true);
    sw = hashmap_get(&ctx->shared->item_state, sw_clay);
    cb = hashmap_get(&ctx->shared->item_state, cb_clay);
    ASSERT_TRUE_MSG(sw != nullptr && cb != nullptr, "toggles recreated on reopen");
    ASSERT_NEAR_MSG((double)sw->check_anim_t, 1.0, 1e-6, "reopened switch starts settled on");
    ASSERT_NEAR_MSG((double)cb->check_anim_t, 1.0, 1e-6, "reopened checkbox starts settled on");

    // Changing the value while mounted still eases smoothly rather than snapping.
    sw_on = false;
    cb_on = false;
    SETTLED_FRAME(true);
    sw = hashmap_get(&ctx->shared->item_state, sw_clay);
    cb = hashmap_get(&ctx->shared->item_state, cb_clay);
    ASSERT_GT_MSG((double)sw->check_anim_t, 0.0, "mounted switch eases off rather than snapping");
    ASSERT_LT_MSG((double)sw->check_anim_t, 1.0, "mounted switch moved toward off");
    ASSERT_GT_MSG((double)cb->check_anim_t, 0.0, "mounted checkbox eases off rather than snapping");
    ASSERT_LT_MSG((double)cb->check_anim_t, 1.0, "mounted checkbox moved toward off");

#undef SETTLED_FRAME
}

// One frame's solid rects, captured from the render call. A switch draws exactly three: the hit-test container,
// the track, then the knob. A slider draws exactly four: the hit-test row, then the filled segment, the thumb and the
// unfilled segment (parent before children, in Clay's render order).
typedef struct FillRects {
    FlRect rect[8];
    int count;
} FillRects;

static FillRects s_fill_rects;

// The renderer the fixture installed.
static void (*s_fill_rects_next)(void*, FlSurface*, const FlRenderFrame*);

static void fill_rects_capture(void* user_data, FlSurface* surface, const FlRenderFrame* frame) {
    s_fill_rects.count = 0;
    for (const u8* p = (const u8*)frame->commands; p < (const u8*)frame->commands + frame->bytes;) {
        const FlCmdHeader* h = (const FlCmdHeader*)p;
        if (h->kind == FlCmd_FillRect && s_fill_rects.count < 8) {
            s_fill_rects.rect[s_fill_rects.count++] = ((const FlCmdFillRect*)(h + 1))->rect;
        }
        p += h->byte_size;
    }
    s_fill_rects_next(user_data, surface, frame);
}

// Routes the fixture's renderer through fill_rects_capture. ui_shared_create copied the backend, so the render call to
// intercept is the one the core holds and not the fixture's own struct.
static void fill_rects_install(FlUiCtx* ctx) {
    if (ctx->shared->renderer.render != fill_rects_capture) {
        s_fill_rects_next = ctx->shared->renderer.render;
        ctx->shared->renderer.render = fill_rects_capture;
    }
}

// The track is FlSwitchConfig's track_width x track_height and the knob is the circle that fits inside
// knob_inset. Zero in any of the three keeps the built-in 48x24 pill with its 20px knob. The case checks the
// emitted fill rects, so the numbers in the assertions are the geometry.
UTEST(ui_switch, geometry_follows_config) {
    FlUiCtx* ctx = render_fixture_get();
    ASSERT_TRUE_MSG(ctx != nullptr, "render fixture creation failed");

    // At ui_scale 1.0 the emitted physical-px rects are the logical geometry the config asks for.
    ctx->layout_width = 1920.0f;
    ctx->layout_height = 1080.0f;
    ui_set_scale(1.0f, 1.0f);
    const float dt = 1.0f / 60.0f;

    fill_rects_install(ctx);

    // Renders one switch with cfg and value and leaves its three rects in s_fill_rects. Each case takes two
    // frames: the first registers the widget's ItemState, and the second runs with the knob animation set to
    // exactly 0 or 1, which one dt of easing would not give.
    bool value = false;
#define SWITCH_GEOM_FRAME(label_str, ...)                                                                   \
    do {                                                                                                    \
        const FlLayoutId geom_id = { .name = FL_S(label_str), .id = 0 };                                    \
        for (int geom_pass = 0; geom_pass < 2; geom_pass++) {                                               \
            ItemState* it = hashmap_get(&ctx->shared->item_state, ui_layout_id_to_clay_id(geom_id));        \
            if (it != nullptr) {                                                                            \
                it->check_anim_t = value ? 1.0f : 0.0f;                                                     \
            }                                                                                               \
            ui_update_begin(ctx);                                                                           \
            ui_layout_area(.sizing = { sizing_grow(), sizing_grow() }) {                                    \
                ui_switch(FL_S(label_str), &value, __VA_ARGS__);                                            \
            }                                                                                               \
            ui_update_end(ctx, dt);                                                                         \
        }                                                                                                   \
        ASSERT_EQ_MSG(s_fill_rects.count, 3, "a switch draws the hit-test container, the track, the knob"); \
    } while (0)

    // Default geometry: a 48x24 pill with a knob 24 - 2*2 = 20 across, 2px in from the track's left edge.
    SWITCH_GEOM_FRAME("geom_default", .track_width = 0.0f);
    FlRect track = s_fill_rects.rect[1];
    FlRect knob = s_fill_rects.rect[2];
    ASSERT_NEAR_CHECKS(NEAR_CHECK(track.w, 48.0, "the default track is twice its height wide"),
                       NEAR_CHECK(track.h, 24.0, "the default track is FlSpacing_LG tall"),
                       NEAR_CHECK(knob.w, 20.0, "the default knob is the track height less both insets"),
                       NEAR_CHECK(knob.h, 20.0, "the knob is square (a circle at full radius)"),
                       NEAR_CHECK(knob.x - track.x, 2.0, "the off knob sits one inset in from the left"));

    // track_height alone still derives the width, so a skin that sets only the height keeps the pill's
    // proportion.
    SWITCH_GEOM_FRAME("geom_height_only", .track_height = 13.0f);
    ASSERT_NEAR_CHECKS(NEAR_CHECK(s_fill_rects.rect[1].w, 26.0, "width still derives from the skinned height"),
                       NEAR_CHECK(s_fill_rects.rect[1].h, 13.0, "the skinned height applies"));

    // The compact skin, off: a 26x13 track with a 9px knob.
    SWITCH_GEOM_FRAME("geom_skin", .track_width = 26.0f, .track_height = 13.0f);
    track = s_fill_rects.rect[1];
    knob = s_fill_rects.rect[2];
    ASSERT_NEAR_CHECKS(NEAR_CHECK(track.w, 26.0, "the skinned track width applies"),
                       NEAR_CHECK(track.h, 13.0, "the skinned track height applies"),
                       NEAR_CHECK(knob.w, 9.0, "the knob derives as track_height - 2 * knob_inset"),
                       NEAR_CHECK(knob.x - track.x, 2.0, "the off knob sits one inset in from the left"));

    // The same skin fully on: the knob is at x = 15 within the track (26 - 9 - 2).
    value = true;
    SWITCH_GEOM_FRAME("geom_skin", .track_width = 26.0f, .track_height = 13.0f);
    track = s_fill_rects.rect[1];
    knob = s_fill_rects.rect[2];
    ASSERT_NEAR_CHECKS(NEAR_CHECK(knob.x - track.x, 15.0, "the on knob stops one inset short of the right edge"));

    value = false;

    // An explicit knob_inset sets the knob size directly: 13 - 2*4 = 5.
    SWITCH_GEOM_FRAME("geom_inset", .track_height = 13.0f, .knob_inset = 4.0f);
    track = s_fill_rects.rect[1];
    knob = s_fill_rects.rect[2];
    ASSERT_NEAR_CHECKS(NEAR_CHECK(knob.w, 5.0, "an explicit inset eats into the derived knob size"),
                       NEAR_CHECK(knob.x - track.x, 4.0, "the off knob sits one explicit inset in from the left"));

    // An inset past half the track height leaves no knob. The size does not go negative.
    SWITCH_GEOM_FRAME("geom_fat_inset", .track_height = 13.0f, .knob_inset = 10.0f);
    knob = s_fill_rects.rect[2];
    ASSERT_NEAR_CHECKS(NEAR_CHECK(knob.w, 0.0, "an over-large inset collapses the knob instead of inverting it"),
                       NEAR_CHECK(knob.h, 0.0, "an over-large inset collapses the knob instead of inverting it"));

    // A track narrower than its own knob leaves no travel. Without the clamp the travel would be negative, and
    // the knob's left padding is an unsigned pixel count, so the knob would wrap to the far side of the screen.
    value = true;
    SWITCH_GEOM_FRAME("geom_narrow", .track_width = 8.0f, .track_height = 12.0f);
    track = s_fill_rects.rect[1];
    knob = s_fill_rects.rect[2];
    ASSERT_NEAR_CHECKS(NEAR_CHECK(knob.x - track.x, 2.0, "a track with no room to travel pins the knob at rest"));

#undef SWITCH_GEOM_FRAME
}

// The thumb is a square of FlSliderConfig's thumb_size, and the track bar is track_height thick and centered
// against that thumb. Zero in either keeps the built-in 24px thumb over an 8px bar. The case checks the emitted
// fill rects, so the numbers in the assertions are the geometry.
UTEST(ui_slider, geometry_follows_config) {
    FlUiCtx* ctx = render_fixture_get();
    ASSERT_TRUE_MSG(ctx != nullptr, "render fixture creation failed");

    // At ui_scale 1.0 the emitted physical-px rects are the logical geometry the config asks for.
    ctx->layout_width = 1920.0f;
    ctx->layout_height = 1080.0f;
    ui_set_scale(1.0f, 1.0f);
    const float dt = 1.0f / 60.0f;

    fill_rects_install(ctx);

    // Renders one slider with cfg and leaves its four rects in s_fill_rects. Each case takes two frames: the
    // filled and unfilled widths come from the row width the item kept from the previous frame, so the first
    // frame lays out against a zero-width row and only the second reflects the value.
    float value = 0.5f;
#define SLIDER_GEOM_FRAME(label_str, ...)                                          \
    do {                                                                           \
        for (int geom_pass = 0; geom_pass < 2; geom_pass++) {                      \
            ui_update_begin(ctx);                                                  \
            ui_layout_area(.sizing = { sizing_grow(), sizing_grow() }) {           \
                ui_slider_float(FL_S(label_str), &value, 0.0f, 1.0f, __VA_ARGS__); \
            }                                                                      \
            ui_update_end(ctx, dt);                                                \
        }                                                                          \
        ASSERT_EQ_MSG(s_fill_rects.count, 4,                                       \
                      "a slider draws the row, the filled bar, the thumb, the "    \
                      "unfilled bar");                                             \
    } while (0)

    // Default geometry: a 24px thumb over an 8px bar, with the bar centered in the row ((24 - 8) / 2 = 8 down).
    SLIDER_GEOM_FRAME("slider_geom_default", .thumb_size = 0.0f);
    FlRect row = s_fill_rects.rect[0];
    FlRect filled = s_fill_rects.rect[1];
    FlRect thumb = s_fill_rects.rect[2];
    FlRect unfilled = s_fill_rects.rect[3];
    ASSERT_NEAR_CHECKS(NEAR_CHECK(thumb.w, 24.0, "the default thumb is UI_SLIDER_THUMB_WIDTH across"),
                       NEAR_CHECK(thumb.h, 24.0, "the thumb is square (a circle at full radius)"),
                       NEAR_CHECK(row.h, 24.0, "the row is as tall as the thumb"),
                       NEAR_CHECK(filled.h, 8.0, "the default track bar is 8px thick"),
                       NEAR_CHECK(unfilled.h, 8.0, "both track segments share the bar thickness"),
                       NEAR_CHECK(filled.y - row.y, 8.0, "the thin bar centers vertically against the thumb"),
                       // At 0.5 the thumb is at mid travel, so the two segments share the row's width less the thumb
                       // evenly.
                       NEAR_CHECK(filled.w, unfilled.w, "a half-value slider splits its travel evenly"),
                       NEAR_CHECK(filled.w + thumb.w + unfilled.w, row.w, "the three children fill the row exactly"));

    // The compact skin: a 3px bar under a 13px thumb, with the bar centered at (13 - 3) / 2 = 5 down.
    SLIDER_GEOM_FRAME("slider_geom_skin", .track_height = 3.0f, .thumb_size = 13.0f);
    row = s_fill_rects.rect[0];
    filled = s_fill_rects.rect[1];
    thumb = s_fill_rects.rect[2];
    ASSERT_NEAR_CHECKS(NEAR_CHECK(thumb.w, 13.0, "the skinned thumb size applies"),
                       NEAR_CHECK(thumb.h, 13.0, "the skinned thumb stays square"),
                       NEAR_CHECK(row.h, 13.0, "the row height follows the skinned thumb, not the bar"),
                       NEAR_CHECK(filled.h, 3.0, "the skinned track thickness applies"),
                       NEAR_CHECK(filled.y - row.y, 5.0, "the 3px bar centers against the 13px thumb"));

    // Either field alone keeps the other's default.
    SLIDER_GEOM_FRAME("slider_geom_track_only", .track_height = 3.0f);
    ASSERT_NEAR_CHECKS(NEAR_CHECK(s_fill_rects.rect[2].w, 24.0, "the thumb keeps its default beside a thin bar"),
                       NEAR_CHECK(s_fill_rects.rect[1].h, 3.0, "the skinned thickness applies on its own"));
    SLIDER_GEOM_FRAME("slider_geom_thumb_only", .thumb_size = 13.0f);
    ASSERT_NEAR_CHECKS(NEAR_CHECK(s_fill_rects.rect[2].w, 13.0, "the skinned thumb applies on its own"),
                       NEAR_CHECK(s_fill_rects.rect[1].h, 8.0, "the bar keeps its default under a small thumb"));

#undef SLIDER_GEOM_FRAME
}

typedef struct SliderProbe {
    FlString label; // also the widget id, so each thumb size needs its own
    float thumb_size;
    float value;
} SliderProbe;

// Runs one pointer frame, then lays the slider out and lets it consume the click.
static void slider_click_frame(FlUiCtx* ctx, SliderProbe* slider, PointerFrame pointer) {
    pointer_frame_apply(ctx, pointer);

    ui_update_begin(ctx);
    ui_layout_area(.sizing = { sizing_grow(), sizing_grow() }) {
        ui_slider_float(slider->label, &slider->value, 0.0f, 1.0f, .thumb_size = slider->thumb_size);
    }
    ui_update_end(ctx, 1.0f / 60.0f);
}

typedef struct SliderClick {
    float value; // what the slider wrote
    float row_w; // the row's width, so the caller can write the expected mapping from the geometry
} SliderClick;

// Clicks click_x pixels in from the slider row's left edge.
static SliderClick slider_click_value(FlUiCtx* ctx, FlString label, float thumb_size, float click_x) {
    SliderProbe slider = { .label = label, .thumb_size = thumb_size };

    // Two frames with the cursor parked off the window. The first lays the row out (the drag math divides by the
    // width kept from the previous frame) and the second settles it before any hover.
    const PointerFrame parked = { .x = -100.0f, .y = -100.0f };
    slider_click_frame(ctx, &slider, parked);
    slider_click_frame(ctx, &slider, parked);

    const ItemState* row
        = hashmap_get(&ctx->shared->item_state, ui_layout_id_to_clay_id((FlLayoutId) { .name = label, .id = 0 }));
    if (row == nullptr) {
        return (SliderClick) { .value = slider.value, .row_w = 0.0f };
    }
    const float mx = row->state.pos.x + click_x;
    const float my = row->state.pos.y + row->state.size.y / 2.0f;
    const float row_w = row->state.size.x;

    // Hover for two frames: the row becomes hot_id at the end of the first and its state.hot is set on the
    // second, and a press needs signal.hovered. Then press, then release. clicked fires on the release frame.
    const PointerFrame hover = { .x = mx, .y = my };
    slider_click_frame(ctx, &slider, hover);
    slider_click_frame(ctx, &slider, hover);
    slider_click_frame(ctx, &slider, (PointerFrame) { .x = mx, .y = my, .held = true, .pressed = true });
    slider_click_frame(ctx, &slider, (PointerFrame) { .x = mx, .y = my, .released = true });
    return (SliderClick) { .value = slider.value, .row_w = row_w };
}

// Clicking a point on the track maps to a value through the configured thumb size and not the built-in 24px. The
// expected values are written as the mapping: mouse x less half a thumb, over the travel the thumb has.
UTEST(ui_slider, hit_math_follows_thumb_size) {
    FlAppSettings settings = { .window_title = FL_S("slider_hit"), .width = 400, .height = 400, .headless = true };
    FlApp* app = fl_app_create(&settings);
    ASSERT_TRUE_MSG(app != nullptr, "fl_app_create(headless) failed");
    FlUiCtx* ctx = g_ui_ctx;
    ctx->ui_scale = 1.0f; // logical == physical, so an injected window pixel is the logical x the slider sees
    ctx->layout_width = 400.0f;
    ctx->layout_height = 400.0f;
    Clay_SetLayoutDimensions((Clay_Dimensions) { .width = 400.0f, .height = 400.0f });

    // The same click point on both sliders, well inside the track so neither mapping clamps at an end.
    const float click_x = 100.0f;

    const SliderClick clicked_default = slider_click_value(ctx, FL_S("hit_default"), 0.0f, click_x);
    const float got_default = clicked_default.value;
    ASSERT_TRUE_MSG(clicked_default.row_w > 0.0f, "the default slider's row laid out");
    const float want_default
        = (click_x - UI_SLIDER_THUMB_WIDTH / 2.0f) / (clicked_default.row_w - UI_SLIDER_THUMB_WIDTH);
    ASSERT_NEAR_MSG((double)got_default, (double)want_default, 1e-4,
                    "a zero thumb_size keeps the built-in 24px thumb in the click mapping");

    const float thumb = 13.0f;
    const SliderClick clicked_skin = slider_click_value(ctx, FL_S("hit_skin"), thumb, click_x);
    const float got_skin = clicked_skin.value;
    ASSERT_TRUE_MSG(clicked_skin.row_w > 0.0f, "the skinned slider's row laid out");
    const float want_skin = (click_x - thumb / 2.0f) / (clicked_skin.row_w - thumb);
    ASSERT_NEAR_MSG((double)got_skin, (double)want_skin, 1e-4,
                    "the configured thumb_size drives the click mapping, not UI_SLIDER_THUMB_WIDTH");

    // The two mappings differ, so the default math cannot satisfy both assertions above.
    ASSERT_TRUE_MSG(got_skin != got_default, "a smaller thumb maps the same click to a different value");

    fl_app_destroy(app);
}

UTEST(ui_slider, equal_min_and_max_keeps_finite_geometry) {
    FlUiCtx* ctx = render_fixture_get();
    ASSERT_TRUE_MSG(ctx != nullptr, "render fixture creation failed");

    ctx->layout_width = 1920.0f;
    ctx->layout_height = 1080.0f;
    ui_set_scale(1.0f, 1.0f);

    fill_rects_install(ctx);

    float value = 3.0f;
    for_count(pass, 2) {
        ui_update_begin(ctx);
        ui_layout_area(.sizing = { sizing_grow(), sizing_grow() }) {
            ui_slider_float(FL_S("slider_flat_range"), &value, 3.0f, 3.0f);
        }
        ui_update_end(ctx, 1.0f / 60.0f);
    }

    ASSERT_EQ_MSG(s_fill_rects.count, 4, "a slider draws the row, the filled bar, the thumb, the unfilled bar");
    const float filled_w = s_fill_rects.rect[1].w;
    const float unfilled_w = s_fill_rects.rect[3].w;
    ASSERT_TRUE_MSG(isfinite(filled_w), "the filled bar has a finite width");
    ASSERT_TRUE_MSG(isfinite(unfilled_w), "the unfilled bar has a finite width");
    ASSERT_NEAR_MSG((double)value, 3.0, 1e-4, "the value stays at the only value in range");
}

static void slider_int_wheel_frame(FlUiCtx* ctx, FlString label, int* value, float wheel_y) {
    const ItemState* row
        = hashmap_get(&ctx->shared->item_state, ui_layout_id_to_clay_id((FlLayoutId) { .name = label, .id = 0 }));
    if (row != nullptr) {
        ui_input_set_mouse_position(ctx, row->state.pos.x + 50.0f, row->state.pos.y + row->state.size.y / 2.0f);
    }
    ui_input_update(ctx, 1.0f / 60.0f);
    ctx->input_state.mouse.wheel_x_cached = 0.0f;
    ctx->input_state.mouse.wheel_y_cached = wheel_y;

    ui_update_begin(ctx);
    ui_layout_area(.sizing = { sizing_grow(), sizing_grow() }) {
        ui_slider_int(label, value, 0, 10, .step = 0.0f);
    }
    ui_update_end(ctx, 1.0f / 60.0f);
}

UTEST(ui_slider, int_slider_with_a_small_range_still_moves) {
    FlUiCtx* ctx = render_fixture_get();
    ASSERT_TRUE_MSG(ctx != nullptr, "render fixture creation failed");
    ctx->layout_width = 1920.0f;
    ctx->layout_height = 1080.0f;
    ui_set_scale(1.0f, 1.0f);

    int value = 5;
    const FlString label = FL_S("slider_int_small_range");
    for_count(i, 3) {
        slider_int_wheel_frame(ctx, label, &value, 0.0f);
    }
    slider_int_wheel_frame(ctx, label, &value, 1.0f);
    ASSERT_EQ_MSG(value, 6, "one wheel step moves the integer slider by one");
}

static FlUiCtx* scrollbar_test_ctx(void) {
    FlUiCtx* ctx = g_ui_ctx;
    ctx->ui_scale = 1.0f;
    ctx->layout_width = 400.0f;
    ctx->layout_height = 400.0f;
    Clay_SetLayoutDimensions((Clay_Dimensions) { .width = 400.0f, .height = 400.0f });
    return ctx;
}

static bool slider_float_bits_equal(float a, float b) {
    u32 ab = 0;
    u32 bb = 0;
    memcpy(&ab, &a, sizeof(ab));
    memcpy(&bb, &b, sizeof(bb));
    return ab == bb;
}

static void slider_set_key(FlUiCtx* ctx, FlKey key, bool down) {
    ctx->input_state.keyboard.keys[key] = down;
    ctx->keys_pressed_this_frame[key] = down;
}

static void slider_clear_keys(FlUiCtx* ctx) {
    slider_set_key(ctx, FlKey_Home, false);
    slider_set_key(ctx, FlKey_End, false);
}

typedef struct FloatSliderTest {
    FlString label;
    float value;
    float min;
    float max;
    FlSliderConfig cfg;
} FloatSliderTest;

typedef struct IntSliderTest {
    FlString label;
    int value;
    int min;
    int max;
    FlSliderConfig cfg;
} IntSliderTest;

static void slider_run_float_frame(FlUiCtx* ctx, FloatSliderTest* t) {
    ui_update_begin(ctx);
    ui_layout_area(.sizing = { sizing_grow(), sizing_grow() }) {
        ui_slider_float_impl(t->label, &t->value, t->min, t->max, t->cfg);
    }
    ui_update_end(ctx, 1.0f / 60.0f);
}

static void slider_run_int_frame(FlUiCtx* ctx, IntSliderTest* t) {
    ui_update_begin(ctx);
    ui_layout_area(.sizing = { sizing_grow(), sizing_grow() }) {
        ui_slider_int_impl(t->label, &t->value, t->min, t->max, t->cfg);
    }
    ui_update_end(ctx, 1.0f / 60.0f);
}

static void slider_focus_label(FlUiCtx* ctx, FlString label) {
    const u32 id = ui_layout_id_to_clay_id((FlLayoutId) { .name = label, .id = 0 });
    ctx->focused_id = id;
    ItemState* item = hashmap_get(&ctx->shared->item_state, id);
    if (item != nullptr) {
        item->state.focused = 1;
    }
}

static void slider_drag_float_to_x(FlUiCtx* ctx, FloatSliderTest* t, float x_offset) {
    const ItemState* row
        = hashmap_get(&ctx->shared->item_state, ui_layout_id_to_clay_id((FlLayoutId) { .name = t->label, .id = 0 }));
    if (row == nullptr) {
        return;
    }
    const float cx = row->state.pos.x + row->state.size.x * 0.5f;
    const float mx = row->state.pos.x + x_offset;
    const float my = row->state.pos.y + row->state.size.y * 0.5f;
    pointer_frame_apply(ctx, (PointerFrame) { .x = cx, .y = my });
    slider_run_float_frame(ctx, t);
    pointer_frame_apply(ctx, (PointerFrame) { .x = cx, .y = my });
    slider_run_float_frame(ctx, t);
    pointer_frame_apply(ctx, (PointerFrame) { .x = cx, .y = my, .held = true, .pressed = true });
    slider_run_float_frame(ctx, t);
    pointer_frame_apply(ctx, (PointerFrame) { .x = mx, .y = my, .held = true });
    slider_run_float_frame(ctx, t);
    pointer_frame_apply(ctx, (PointerFrame) { .x = mx, .y = my, .released = true });
    slider_run_float_frame(ctx, t);
}

static void slider_assert_home_end_float(int* utest_result, FlUiCtx* ctx, FloatSliderTest* t) {
    t->value = (float)((double)t->min + ((double)t->max - (double)t->min) * 0.5);
    slider_clear_keys(ctx);
    slider_run_float_frame(ctx, t);
    slider_focus_label(ctx, t->label);

    slider_set_key(ctx, FlKey_End, true);
    slider_run_float_frame(ctx, t);
    slider_set_key(ctx, FlKey_End, false);
    ASSERT_TRUE_MSG(slider_float_bits_equal(t->value, t->max), "End snaps float slider to exact max");

    slider_set_key(ctx, FlKey_Home, true);
    slider_run_float_frame(ctx, t);
    slider_set_key(ctx, FlKey_Home, false);
    ASSERT_TRUE_MSG(slider_float_bits_equal(t->value, t->min), "Home snaps float slider to exact min");

    slider_drag_float_to_x(ctx, t, 5000.0f);
    ASSERT_TRUE_MSG(slider_float_bits_equal(t->value, t->max), "dragging past right edge snaps to exact max");
    slider_drag_float_to_x(ctx, t, -500.0f);
    ASSERT_TRUE_MSG(slider_float_bits_equal(t->value, t->min), "dragging past left edge snaps to exact min");
}

UTEST(ui_slider, int_full_range_precision_and_end_key) {
    FlAppSettings settings = { .window_title = FL_S("slider_int_full"), .width = 400, .height = 200, .headless = true };
    FlApp* app = fl_app_create(&settings);
    ASSERT_TRUE_MSG(app != nullptr, "fl_app_create(headless) failed");
    FlUiCtx* ctx = scrollbar_test_ctx();
    slider_clear_keys(ctx);

    IntSliderTest t = {
        .label = FL_S("slider_int_full_range"),
        .value = 2000000001,
        .min = INT_MIN,
        .max = INT_MAX,
        .cfg = { .format = "%d", .step = 1.0f },
    };
    for_count(i, 2) {
        slider_run_int_frame(ctx, &t);
    }
    EXPECT_EQ_MSG(t.value, 2000000001, "untouched int > 2^24 keeps exact precision");

    slider_focus_label(ctx, t.label);
    slider_set_key(ctx, FlKey_End, true);
    slider_run_int_frame(ctx, &t);
    slider_set_key(ctx, FlKey_End, false);
    EXPECT_EQ_MSG(t.value, INT_MAX, "End reaches INT_MAX without overflow or jumping to min");

    slider_set_key(ctx, FlKey_Home, true);
    slider_run_int_frame(ctx, &t);
    slider_set_key(ctx, FlKey_Home, false);
    EXPECT_EQ_MSG(t.value, INT_MIN, "Home reaches INT_MIN exactly");

    t.value = INT_MAX - 1;
    ctx->nav_frame.nav_right = true;
    slider_run_int_frame(ctx, &t);
    EXPECT_EQ_MSG(t.value, INT_MAX, "Right step of 1 reaches INT_MAX from INT_MAX - 1");

    fl_app_destroy(app);
}

UTEST(ui_slider, home_end_and_drag_snap_exact_endpoints) {
    FlAppSettings settings
        = { .window_title = FL_S("slider_endpoints"), .width = 400, .height = 200, .headless = true };
    FlApp* app = fl_app_create(&settings);
    ASSERT_TRUE_MSG(app != nullptr, "fl_app_create(headless) failed");
    FlUiCtx* ctx = scrollbar_test_ctx();

    FloatSliderTest float_cases[] = {
        { .label = FL_S("lin_asym"), .min = -0.3f, .max = 1.7f, .cfg = { .format = "%.2f" } },
        { .label = FL_S("lin_wide"), .min = -FLT_MAX, .max = FLT_MAX, .cfg = { .format = "%.2f" } },
        { .label = FL_S("log_pos"), .min = 20.0f, .max = 20000.0f, .cfg = { .format = "%.2f", .logarithmic = true } },
        { .label = FL_S("log_asym"), .min = -10.0f, .max = 100.0f, .cfg = { .format = "%.2f", .logarithmic = true } },
        { .label = FL_S("log_neg"), .min = -10.0f, .max = 0.0f, .cfg = { .format = "%.2f", .logarithmic = true } },
    };
    for_count(i, sizeof_array(float_cases)) {
        slider_assert_home_end_float(utest_result, ctx, &float_cases[i]);
    }

    IntSliderTest int_cases[] = {
        { .label = FL_S("int_asym"), .value = 0, .min = -100, .max = INT_MAX, .cfg = { .format = "%d", .step = 1.0f } },
        { .label = FL_S("int_log_asym"),
          .value = 1000,
          .min = -100,
          .max = INT_MAX,
          .cfg = { .format = "%d", .step = 1.0f, .logarithmic = true } },
    };
    for_count(i, sizeof_array(int_cases)) {
        IntSliderTest* it = &int_cases[i];
        slider_run_int_frame(ctx, it);
        slider_focus_label(ctx, it->label);
        slider_set_key(ctx, FlKey_End, true);
        slider_run_int_frame(ctx, it);
        slider_set_key(ctx, FlKey_End, false);
        EXPECT_EQ_MSG(it->value, INT_MAX, "asymmetric int End snaps to INT_MAX");

        slider_set_key(ctx, FlKey_Home, true);
        slider_run_int_frame(ctx, it);
        slider_set_key(ctx, FlKey_Home, false);
        EXPECT_EQ_MSG(it->value, -100, "asymmetric int Home snaps to min");
    }

    // Exact right-hand thumb position with fractional geometry must still hit INT_MAX.
    IntSliderTest frac = {
        .label = FL_S("int_frac_right"),
        .value = 0,
        .min = -100,
        .max = INT_MAX,
        .cfg = { .format = "%d", .step = 1.0f, .thumb_size = 24.3f },
    };
    slider_run_int_frame(ctx, &frac);
    const u32 frac_id = ui_layout_id_to_clay_id((FlLayoutId) { .name = frac.label, .id = 0 });
    ItemState* frac_item = hashmap_get(&ctx->shared->item_state, frac_id);
    ASSERT_TRUE_MSG(frac_item != nullptr, "fractional int slider item registered");
    frac_item->state.pos.x = 0.1499996185f;
    frac_item->state.size.x = 400.0f;
    frac_item->state.hot = 1;
    pointer_frame_apply(ctx, (PointerFrame) { .x = 388.0f, .y = frac_item->state.pos.y + 12.0f, .released = true });
    ctx->active_id = frac_id;
    slider_run_int_frame(ctx, &frac);
    EXPECT_EQ_MSG(frac.value, INT_MAX, "exact right thumb center with fractional geometry hits INT_MAX");

    fl_app_destroy(app);
}

static void slider_check_non_finite_float_values(int* utest_result, FlUiCtx* ctx) {
    FlSliderConfig cfg = { .format = "%.2f" };
    FloatSliderTest t_nan = { .label = FL_S("nf_val_nan"), .value = NAN, .min = 1.0f, .max = 5.0f, .cfg = cfg };
    slider_run_float_frame(ctx, &t_nan);
    EXPECT_TRUE_MSG(slider_float_bits_equal(t_nan.value, 1.0f), "NaN value sanitizes to min");

    FloatSliderTest t_inf = { .label = FL_S("nf_val_inf"), .value = INFINITY, .min = 1.0f, .max = 5.0f, .cfg = cfg };
    slider_run_float_frame(ctx, &t_inf);
    EXPECT_TRUE_MSG(slider_float_bits_equal(t_inf.value, 1.0f), "Inf value sanitizes to min");

    FloatSliderTest t_min_nan = { .label = FL_S("nf_min_nan"), .value = 2.5f, .min = NAN, .max = 5.0f, .cfg = cfg };
    slider_run_float_frame(ctx, &t_min_nan);
    EXPECT_TRUE_MSG(slider_float_bits_equal(t_min_nan.value, 2.5f), "NaN min leaves finite value untouched");

    FloatSliderTest t_max_nan = { .label = FL_S("nf_max_nan"), .value = 2.5f, .min = 1.0f, .max = NAN, .cfg = cfg };
    slider_run_float_frame(ctx, &t_max_nan);
    EXPECT_TRUE_MSG(slider_float_bits_equal(t_max_nan.value, 2.5f), "NaN max leaves finite value untouched");

    FloatSliderTest t_max_inf
        = { .label = FL_S("nf_max_inf"), .value = 2.5f, .min = 1.0f, .max = INFINITY, .cfg = cfg };
    slider_run_float_frame(ctx, &t_max_inf);
    EXPECT_TRUE_MSG(slider_float_bits_equal(t_max_inf.value, 2.5f), "Inf max leaves finite value untouched");

    FloatSliderTest t_eq = { .label = FL_S("nf_eq"), .value = 7.0f, .min = 3.0f, .max = 3.0f, .cfg = cfg };
    slider_run_float_frame(ctx, &t_eq);
    EXPECT_TRUE_MSG(slider_float_bits_equal(t_eq.value, 3.0f), "equal range clamps out-of-range value to min");

    FloatSliderTest t_inv = { .label = FL_S("nf_inv"), .value = 5.0f, .min = 10.0f, .max = 0.0f, .cfg = cfg };
    slider_run_float_frame(ctx, &t_inv);
    slider_focus_label(ctx, t_inv.label);
    slider_set_key(ctx, FlKey_End, true);
    slider_run_float_frame(ctx, &t_inv);
    slider_set_key(ctx, FlKey_End, false);
    EXPECT_TRUE_MSG(slider_float_bits_equal(t_inv.value, 5.0f), "inverted range leaves value untouched");

    IntSliderTest it_inv = { .label = FL_S("nf_int_inv"), .value = 5, .min = 10, .max = 0, .cfg = { .format = "%d" } };
    slider_run_int_frame(ctx, &it_inv);
    EXPECT_EQ_MSG(it_inv.value, 5, "inverted int range leaves value untouched");

    IntSliderTest it_eq = { .label = FL_S("nf_int_eq"), .value = 7, .min = 3, .max = 3, .cfg = { .format = "%d" } };
    slider_run_int_frame(ctx, &it_eq);
    EXPECT_EQ_MSG(it_eq.value, 3, "equal int range clamps out-of-range value to min");
}

static void slider_check_invalid_step_wheel(int* utest_result, FlUiCtx* ctx, FlString label, float bad_step) {
    FloatSliderTest step_test = {
        .label = label,
        .value = 5.0f,
        .min = 0.0f,
        .max = 10.0f,
        .cfg = { .format = "%.2f", .step = bad_step },
    };
    for_count(i, 3) {
        const ItemState* row = hashmap_get(&ctx->shared->item_state,
                                           ui_layout_id_to_clay_id((FlLayoutId) { .name = step_test.label, .id = 0 }));
        if (row != nullptr) {
            ui_input_set_mouse_position(ctx, row->state.pos.x + 50.0f, row->state.pos.y + row->state.size.y * 0.5f);
        }
        ui_input_update(ctx, 1.0f / 60.0f);
        ctx->input_state.mouse.wheel_x_cached = 0.0f;
        ctx->input_state.mouse.wheel_y_cached = (i == 2) ? 1.0f : 0.0f;
        slider_run_float_frame(ctx, &step_test);
    }
    EXPECT_TRUE_MSG(isfinite(step_test.value), "invalid step keeps value finite on wheel");
    EXPECT_NEAR_MSG((double)step_test.value, 5.1, 1e-4, "invalid step falls back to 1% default step");
}

UTEST(ui_slider, non_finite_and_wide_span_inputs_stay_finite) {
    FlAppSettings settings
        = { .window_title = FL_S("slider_non_finite"), .width = 400, .height = 200, .headless = true };
    FlApp* app = fl_app_create(&settings);
    ASSERT_TRUE_MSG(app != nullptr, "fl_app_create(headless) failed");
    FlUiCtx* ctx = scrollbar_test_ctx();
    fill_rects_install(ctx);
    slider_clear_keys(ctx);

    slider_check_non_finite_float_values(utest_result, ctx);

    FloatSliderTest wide = {
        .label = FL_S("wide_span"),
        .value = 0.0f,
        .min = -FLT_MAX,
        .max = FLT_MAX,
        .cfg = { .format = "%.2f" },
    };
    for_count(pass, 2) {
        slider_run_float_frame(ctx, &wide);
    }
    ASSERT_EQ_MSG(s_fill_rects.count, 4, "wide span slider emits row, filled, thumb, and unfilled rects");
    EXPECT_TRUE_MSG(isfinite(wide.value), "wide finite span keeps value finite");
    EXPECT_TRUE_MSG(isfinite(s_fill_rects.rect[1].w) && isfinite(s_fill_rects.rect[3].w),
                    "wide finite span emits finite track widths");

    FloatSliderTest wide_step = {
        .label = FL_S("wide_span_step"),
        .value = 1.0f,
        .min = -FLT_MAX,
        .max = FLT_MAX,
        .cfg = { .format = "%.2f", .step = 1.0f },
    };
    slider_run_float_frame(ctx, &wide_step);
    slider_focus_label(ctx, wide_step.label);
    ctx->nav_frame.nav_right = true;
    slider_run_float_frame(ctx, &wide_step);
    EXPECT_TRUE_MSG(slider_float_bits_equal(wide_step.value, 2.0f),
                    "Right step on [-FLT_MAX, FLT_MAX] advances 1.0 to 2.0 instead of collapsing to 0.0");

    slider_check_invalid_step_wheel(utest_result, ctx, FL_S("nf_step_nan"), NAN);
    slider_check_invalid_step_wheel(utest_result, ctx, FL_S("nf_step_inf"), INFINITY);
    slider_check_invalid_step_wheel(utest_result, ctx, FL_S("nf_step_neg"), -1.0f);

    // Same-frame pointer drag to center + wheel up must compose (20 -> 50 + 5 = 55).
    FloatSliderTest combo = {
        .label = FL_S("combo_drag_wheel"),
        .value = 20.0f,
        .min = 0.0f,
        .max = 100.0f,
        .cfg = { .format = "%.2f", .step = 5.0f },
    };
    slider_run_float_frame(ctx, &combo);
    const u32 combo_id = ui_layout_id_to_clay_id((FlLayoutId) { .name = combo.label, .id = 0 });
    ItemState* combo_item = hashmap_get(&ctx->shared->item_state, combo_id);
    ASSERT_TRUE_MSG(combo_item != nullptr, "combo slider item registered");
    combo_item->state.pos.x = 0.0f;
    combo_item->state.size.x = 400.0f;
    combo_item->state.hot = 1;
    pointer_frame_apply(ctx, (PointerFrame) { .x = 200.0f, .y = combo_item->state.pos.y + 12.0f, .released = true });
    ctx->active_id = combo_id;
    ctx->hot_scroll_target_id = combo_id;
    ctx->input_state.mouse.wheel_y_cached = 1.0f;
    slider_run_float_frame(ctx, &combo);
    ctx->input_state.mouse.wheel_y_cached = 0.0f;
    EXPECT_NEAR_MSG((double)combo.value, 55.0, 1e-4, "same-frame pointer edit and wheel step compose");

    fl_app_destroy(app);
}

static void slider_check_hidpi_scale(int* utest_result, FlUiCtx* ctx, float ui_scale, float pixel_aspect,
                                     FlString label) {
    const float scale_x = ui_scale * pixel_aspect;
    const float phys_w = 800.0f;
    const float phys_h = 400.0f;
    ctx->layout_width = phys_w;
    ctx->layout_height = phys_h;
    Clay_SetLayoutDimensions((Clay_Dimensions) { .width = phys_w, .height = phys_h });
    ui_set_scale_ex(ui_scale, ui_scale, pixel_aspect);

    FloatSliderTest t = {
        .label = label,
        .value = 50.0f,
        .min = 0.0f,
        .max = 100.0f,
        .cfg = { .format = "%.2f", .thumb_size = 24.0f },
    };
    for_count(i, 3) {
        slider_run_float_frame(ctx, &t);
    }

    ASSERT_EQ_MSG(s_fill_rects.count, 4, "HiDPI slider emits row, filled, thumb, and unfilled rects");
    const float row_w = s_fill_rects.rect[0].w;
    const float filled_w = s_fill_rects.rect[1].w;
    const float thumb_w = s_fill_rects.rect[2].w;
    const float unfilled_w = s_fill_rects.rect[3].w;
    EXPECT_NEAR_MSG((double)thumb_w, (double)(24.0f * scale_x), 1.0, "thumb width scales by scale_x");
    EXPECT_NEAR_MSG((double)(filled_w + thumb_w + unfilled_w), (double)row_w, 1.5,
                    "filled + thumb + unfilled matches physical track width");
    EXPECT_NEAR_MSG((double)filled_w, (double)unfilled_w, 1.0, "50% value centers thumb on HiDPI track");

    // Drag to 25%, 75%, and both thumb-center endpoints in physical screen coordinates.
    const float half_thumb_phys = 12.0f * scale_x;
    const float usable_phys = row_w - 24.0f * scale_x;
    slider_drag_float_to_x(ctx, &t, half_thumb_phys + usable_phys * 0.25f);
    EXPECT_NEAR_MSG((double)t.value, 25.0, 0.5, "HiDPI drag to 25% maps accurately");

    slider_drag_float_to_x(ctx, &t, half_thumb_phys + usable_phys * 0.75f);
    EXPECT_NEAR_MSG((double)t.value, 75.0, 0.5, "HiDPI drag to 75% maps accurately");

    slider_drag_float_to_x(ctx, &t, half_thumb_phys);
    EXPECT_NEAR_MSG((double)t.value, 0.0, 0.5, "HiDPI drag to left thumb center hits min");

    slider_drag_float_to_x(ctx, &t, half_thumb_phys + usable_phys);
    EXPECT_NEAR_MSG((double)t.value, 100.0, 0.5, "HiDPI drag to right thumb center hits max");
}

UTEST(ui_slider, hidpi_and_pixel_aspect_track_and_pointer_geometry) {
    FlAppSettings settings = { .window_title = FL_S("slider_hidpi"), .width = 800, .height = 400, .headless = true };
    FlApp* app = fl_app_create(&settings);
    ASSERT_TRUE_MSG(app != nullptr, "fl_app_create(headless) failed");
    FlUiCtx* ctx = scrollbar_test_ctx();
    fill_rects_install(ctx);
    slider_clear_keys(ctx);

    slider_check_hidpi_scale(utest_result, ctx, 2.0f, 1.0f, FL_S("slider_hidpi_2x"));
    slider_check_hidpi_scale(utest_result, ctx, 2.0f, 1.5f, FL_S("slider_hidpi_2x_aspect"));

    ui_set_scale_ex(1.0f, 1.0f, 1.0f);
    fl_app_destroy(app);
}

static void scrollbar_click_frame(FlUiCtx* ctx, float* value, PointerFrame pointer) {
    pointer_frame_apply(ctx, pointer);

    ui_update_begin(ctx);
    ui_layout_area(.sizing = { sizing_fixed(100.0f), sizing_fixed(100.0f) }) {
        ui_scrollbar(value, .min = 0.0f, .max = 100.0f, .min_thumb_size = 200.0f);
    }
    ui_update_end(ctx, 1.0f / 60.0f);
}

UTEST(ui_scrollbar, grabbing_a_thumb_that_fills_the_track_keeps_the_value) {
    FlAppSettings settings = { .window_title = FL_S("scrollbar_short"), .width = 400, .height = 400, .headless = true };
    FlApp* app = fl_app_create(&settings);
    ASSERT_TRUE_MSG(app != nullptr, "fl_app_create(headless) failed");
    FlUiCtx* ctx = scrollbar_test_ctx();

    float value = 50.0f;
    for_count(i, 2) {
        scrollbar_click_frame(ctx, &value, (PointerFrame) { .x = -100.0f, .y = -100.0f });
    }
    const PointerFrame hover = { .x = 4.0f, .y = 50.0f };
    scrollbar_click_frame(ctx, &value, hover);
    scrollbar_click_frame(ctx, &value, hover);
    scrollbar_click_frame(ctx, &value, (PointerFrame) { .x = hover.x, .y = hover.y, .held = true, .pressed = true });
    scrollbar_click_frame(ctx, &value, (PointerFrame) { .x = hover.x, .y = hover.y, .released = true });

    ASSERT_NEAR_MSG((double)value, 50.0, 1e-4, "a press on a thumb that fills the track does not move the value");
    fl_app_destroy(app);
}

static void scrollbar_drag_frame(float* value, float my, bool held, bool pressed) {
    FlUiCtx* ctx = g_ui_ctx;
    pointer_frame_apply(ctx, (PointerFrame) { .x = 4.0f, .y = my, .held = held, .pressed = pressed });

    ui_update_begin(ctx);
    ui_layout_area(.sizing = { sizing_fixed(100.0f), sizing_fixed(100.0f) }) {
        ui_scrollbar(value, .min = 0.0f, .max = 100.0f, .viewport_ratio = 0.2f);
    }
    ui_update_end(ctx, 1.0f / 60.0f);
}

UTEST(ui_scrollbar, a_press_on_the_thumb_keeps_the_grabbed_point_under_the_mouse) {
    FlAppSettings settings = { .window_title = FL_S("scrollbar_grab"), .width = 400, .height = 400, .headless = true };
    FlApp* app = fl_app_create(&settings);
    ASSERT_TRUE_MSG(app != nullptr, "fl_app_create(headless) failed");
    scrollbar_test_ctx();

    float value = 50.0f;
    for_count(i, 3) {
        scrollbar_drag_frame(&value, 45.0f, false, false);
    }
    scrollbar_drag_frame(&value, 45.0f, true, true);
    scrollbar_drag_frame(&value, 45.0f, true, false);
    EXPECT_NEAR_MSG((double)value, 50.0, 1e-3, "a press 15 px below the thumb's top edge does not move the value");

    scrollbar_drag_frame(&value, 53.0f, true, false);
    EXPECT_NEAR_MSG((double)value, 50.0 + 800.0 / 60.0, 1e-3, "8 px of drag on a 60 px usable track");
    fl_app_destroy(app);
}

static void slider_gamepad_frame(FlUiCtx* ctx, FlString label, float* value, float axis_x, float dt) {
    ctx->delta_time = dt;
    ctx->input_state.gamepads[0].connected = true;
    ctx->input_state.gamepads[0].dead_zone = UI_INPUT_GAMEPAD_DEFAULT_DEAD_ZONE;
    ctx->input_state.gamepads[0].axes[FlGamepadAxis_Left_X] = axis_x;
    slider_focus_label(ctx, label);

    ui_update_begin(ctx);
    ui_layout_area(.sizing = { sizing_grow(), sizing_grow() }) {
        ui_slider_float(label, value, 0.0f, 100.0f, .step = 1.0f);
    }
    ui_update_end(ctx, dt);
}

UTEST(ui_slider, analog_stick_stepping_scales_with_delta_time) {
    FlUiCtx* ctx = render_fixture_get();
    ASSERT_TRUE_MSG(ctx != nullptr, "render fixture creation failed");
    ctx->layout_width = 400.0f;
    ctx->layout_height = 400.0f;
    ui_set_scale(1.0f, 1.0f);

    const FlString label = FL_S("slider_gp_dt");
    float v_60 = 20.0f;
    slider_gamepad_frame(ctx, label, &v_60, 0.0f, 1.0f / 60.0f);
    slider_gamepad_frame(ctx, label, &v_60, 0.5f, 1.0f / 60.0f);

    float v_120 = 20.0f;
    slider_gamepad_frame(ctx, label, &v_120, 0.5f, 1.0f / 120.0f);
    slider_gamepad_frame(ctx, label, &v_120, 0.5f, 1.0f / 120.0f);

    ctx->input_state.gamepads[0].axes[FlGamepadAxis_Left_X] = 0.0f;
    ctx->input_state.gamepads[0].connected = false;
    ctx->focused_id = 0;

    ASSERT_GT_MSG((double)v_60, 20.0, "deflected analog stick moves focused slider");
    ASSERT_NEAR_MSG((double)v_120, (double)v_60, 1e-4,
                    "two frames at 120Hz advance the same distance as one frame at 60Hz");
}

static void slider_int_gamepad_frame(FlUiCtx* ctx, IntSliderTest* t, float axis_x, float dt) {
    ctx->delta_time = dt;
    ctx->input_state.gamepads[0].connected = true;
    ctx->input_state.gamepads[0].dead_zone = UI_INPUT_GAMEPAD_DEFAULT_DEAD_ZONE;
    ctx->input_state.gamepads[0].axes[FlGamepadAxis_Left_X] = axis_x;
    slider_focus_label(ctx, t->label);

    ui_update_begin(ctx);
    ui_layout_area(.sizing = { sizing_grow(), sizing_grow() }) {
        ui_slider_int_impl(t->label, &t->value, t->min, t->max, t->cfg);
    }
    ui_update_end(ctx, dt);
}

static int run_int_slider_gamepad_duration(FlUiCtx* ctx, IntSliderTest t, float axis_x, u32 frames, float dt) {
    slider_int_gamepad_frame(ctx, &t, 0.0f, dt);
    for_count(i, frames) {
        slider_int_gamepad_frame(ctx, &t, axis_x, dt);
    }
    slider_int_gamepad_frame(ctx, &t, 0.0f, dt);
    return t.value;
}

UTEST(ui_slider, int_slider_analog_stick_accumulates_fractional_steps_across_frame_rates) {
    FlUiCtx* ctx = render_fixture_get();
    ASSERT_TRUE_MSG(ctx != nullptr, "render fixture creation failed");
    ctx->layout_width = 400.0f;
    ctx->layout_height = 400.0f;
    ui_set_scale(1.0f, 1.0f);

    const FlSliderConfig step1 = { .step = 1.0f };
    int partial_60 = run_int_slider_gamepad_duration(
        ctx, (IntSliderTest) { FL_S("slider_int_gp_p60"), 100, 0, 1000, step1 }, 0.25f, 30u, 1.0f / 60.0f);
    int partial_144 = run_int_slider_gamepad_duration(
        ctx, (IntSliderTest) { FL_S("slider_int_gp_p144"), 100, 0, 1000, step1 }, 0.25f, 72u, 1.0f / 144.0f);
    int full_60 = run_int_slider_gamepad_duration(
        ctx, (IntSliderTest) { FL_S("slider_int_gp_f60"), 100, 0, 1000, step1 }, 1.0f, 30u, 1.0f / 60.0f);
    int full_144 = run_int_slider_gamepad_duration(
        ctx, (IntSliderTest) { FL_S("slider_int_gp_f144"), 100, 0, 1000, step1 }, 1.0f, 72u, 1.0f / 144.0f);

    // Fractional linear step (1.5) over 0.5s: 60Hz and 144Hz must arrive at the same value (235).
    const FlSliderConfig step_frac = { .step = 1.5f };
    int frac_60 = run_int_slider_gamepad_duration(
        ctx, (IntSliderTest) { FL_S("slider_int_gp_frac60"), 100, 0, 1000, step_frac }, 1.0f, 30u, 1.0f / 60.0f);
    int frac_144 = run_int_slider_gamepad_duration(
        ctx, (IntSliderTest) { FL_S("slider_int_gp_frac144"), 100, 0, 1000, step_frac }, 1.0f, 72u, 1.0f / 144.0f);

    // Logarithmic int slider (1..100, step 4) over 0.1s: must advance without stalling at 1 at 144Hz.
    const FlSliderConfig log_cfg = { .step = 4.0f, .logarithmic = true };
    int log_60 = run_int_slider_gamepad_duration(
        ctx, (IntSliderTest) { FL_S("slider_int_gp_log60"), 1, 1, 100, log_cfg }, 0.5f, 6u, 1.0f / 60.0f);
    int log_144 = run_int_slider_gamepad_duration(
        ctx, (IntSliderTest) { FL_S("slider_int_gp_log144"), 1, 1, 100, log_cfg }, 0.5f, 14u, 1.0f / 144.0f);

    ctx->input_state.gamepads[0].axes[FlGamepadAxis_Left_X] = 0.0f;
    ctx->input_state.gamepads[0].connected = false;
    ctx->focused_id = 0;

    ASSERT_GT_MSG(partial_60, 100, "partial deflection advances int slider at 60Hz");
    ASSERT_GT_MSG(partial_144, 100, "partial deflection advances int slider at 144Hz without stalling");
    ASSERT_LE_MSG(abs(partial_60 - partial_144), 1, "partial deflection travels equal distance across 60Hz and 144Hz");

    ASSERT_GT_MSG(full_60, partial_60, "full deflection moves faster than partial deflection");
    ASSERT_LE_MSG(abs(full_60 - full_144), 1, "full deflection travels equal distance across 60Hz and 144Hz");

    ASSERT_EQ_MSG(frac_60, 235, "fractional step 1.5 over 0.5s reaches 235 at 60Hz");
    ASSERT_EQ_MSG(frac_144, 235, "fractional step 1.5 over 0.5s reaches 235 at 144Hz");

    ASSERT_GT_MSG(log_60, 1, "logarithmic int slider advances at 60Hz");
    ASSERT_GT_MSG(log_144, 1, "logarithmic int slider advances at 144Hz without stalling");
    ASSERT_LE_MSG(abs(log_60 - log_144), 1, "logarithmic int slider travels equal distance across 60Hz and 144Hz");

    // Holding stick while pressing End commits the normalized jump; switching log->linear reseeds from current value.
    IntSliderTest combo = { FL_S("slider_int_gp_reseed"), 10, 1, 100, log_cfg };
    slider_int_gamepad_frame(ctx, &combo, 0.5f, 1.0f / 60.0f);
    int after_log = combo.value;
    combo.cfg = step1;
    slider_int_gamepad_frame(ctx, &combo, 0.5f, 1.0f / 60.0f);
    ASSERT_GE_MSG(combo.value, after_log, "switching log to linear while holding stick reseeds without jumping down");

    slider_set_key(ctx, FlKey_End, true);
    slider_int_gamepad_frame(ctx, &combo, 0.5f, 1.0f / 60.0f);
    slider_clear_keys(ctx);
    ctx->input_state.gamepads[0].axes[FlGamepadAxis_Left_X] = 0.0f;
    ctx->input_state.gamepads[0].connected = false;
    ctx->focused_id = 0;
    ASSERT_EQ_MSG(combo.value, 100, "End key while holding stick commits normalized max instead of discarding it");
}

UTEST(ui_scrollbar, a_press_on_the_track_centres_the_thumb_on_the_mouse) {
    FlAppSettings settings = { .window_title = FL_S("scrollbar_track"), .width = 400, .height = 400, .headless = true };
    FlApp* app = fl_app_create(&settings);
    ASSERT_TRUE_MSG(app != nullptr, "fl_app_create(headless) failed");
    scrollbar_test_ctx();

    float value = 0.0f;
    for_count(i, 3) {
        scrollbar_drag_frame(&value, 70.0f, false, false);
    }
    scrollbar_drag_frame(&value, 70.0f, true, true);
    scrollbar_drag_frame(&value, 70.0f, true, false);
    EXPECT_NEAR_MSG((double)value, 5000.0 / 60.0, 1e-3, "the thumb's centre lands on the mouse");
    fl_app_destroy(app);
}
