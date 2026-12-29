#include "widgets/common.h"

typedef struct DropdownScrollbarState {
    bool is_open;
    int choice;
    FlUiCtx* ctx;
    FlString* options;
    int option_count;
    int max_visible_rows;
} DropdownScrollbarState;

static void dropdown_scrollbar_frame(void* user_data) {
    DropdownScrollbarState* st = (DropdownScrollbarState*)user_data;
    st->ctx = g_ui_ctx;
    FlDropdownConfig cfg = {
        .min_width = 200.0f,
        .max_visible_rows = st->max_visible_rows,
    };
    ui_layout_area(.sizing = { .width = sizing_grow(), .height = sizing_grow() }) {
        fl_dropdown_impl(FL_S("Pick"), &st->is_open, st->options, st->option_count, &st->choice, cfg);
    }
}

static void dropdown_scrollbar_ticks(FlApp* app, DropdownScrollbarState* st, int count) {
    for_count(f, count) {
        fl_app_tick(app, st, dropdown_scrollbar_frame);
    }
}

UTEST(dropdown, shows_scrollbar_only_when_options_overflow) {
    ASSERT_TRUE_MSG(render_fixture_get() != nullptr, "render fixture creation failed");
    FlAppSettings settings = { .window_title = FL_S("dd_sb"), .width = 600, .height = 600, .headless = true };
    FlApp* app = fl_app_create(&settings);
    ASSERT_TRUE_MSG(app != nullptr, "fl_app_create(headless) failed");

    FlString many[20];
    for_count(i, 20) {
        many[i] = FL_S("Option");
    }

    DropdownScrollbarState st = {
        .is_open = true,
        .options = many,
        .option_count = 20,
        .max_visible_rows = 5,
    };
    dropdown_scrollbar_ticks(app, &st, 4);
    const u32 owner = fl_input_hashed_id((FlLayoutId) { .name = FL_S("Pick_dropdown_list"), .id = 0 });
    const FlLayoutId bar_id = { .name = fl_sprintf_arena(st.ctx->render_frame_allocator, "_sb_%u", owner) };
    const Clay_ElementData bar = Clay_GetElementData((Clay_ElementId) { .id = fl_input_hashed_id(bar_id) });
    const Clay_ElementData view = Clay_GetElementData((Clay_ElementId) { .id = owner });
    ASSERT_TRUE_CHECKS(TRUE_CHECK(bar.found && bar.boundingBox.height > 0.0f,
                                  "overflowing dropdown always lays out a vertical scrollbar"),
                       TRUE_CHECK(view.found
                                      && bar.boundingBox.x + bar.boundingBox.width
                                             <= view.boundingBox.x + view.boundingBox.width + 0.5f,
                                  "dropdown scrollbar stays inside the list bounds"));

    DropdownScrollbarState fits = {
        .is_open = true,
        .options = many,
        .option_count = 3,
        .max_visible_rows = 5,
    };
    dropdown_scrollbar_ticks(app, &fits, 4);
    const FlLayoutId fits_bar_id = { .name = fl_sprintf_arena(fits.ctx->render_frame_allocator, "_sb_%u", owner) };
    const Clay_ElementData fits_bar = Clay_GetElementData((Clay_ElementId) { .id = fl_input_hashed_id(fits_bar_id) });
    ASSERT_TRUE_MSG(!fits_bar.found || fits_bar.boundingBox.height <= 0.0f,
                    "non-overflowing dropdown omits the vertical scrollbar");

    fl_app_destroy(app);
}
