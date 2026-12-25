// CollapsibleHeader widget tests: chevron state (SVG icon via fl_icon_load + fallback), hover/focus feedback,
// click/keyboard toggle.

#include "render_seam.h"
#include "widgets/common.h"
#include <flowi/ui/collapsible_header.h>
#include <flowi/ui/icon.h>
#include <string.h>

static void header_setup_ctx(FlUiCtx* ctx) {
    ctx->layout_width = 400.0f;
    ctx->layout_height = 200.0f;
    ui_set_scale(1.0f, 1.0f);
    ctx->delta_time = 1.0f / 60.0f;
    Clay_SetLayoutDimensions((Clay_Dimensions) { .width = 400.0f, .height = 200.0f });
    ctx->focused_id = 0;
    ctx->hot_id = 0;
    ctx->active_id = 0;
    ctx->nav_activate_pressed = false;
    ctx->mouse_pressed_this_frame = false;
    ctx->mouse_released_this_frame = false;
    pointer_frame_apply(ctx, (PointerFrame) { .x = 350.0f, .y = 180.0f });
}

static FlSignal header_run_frame(FlUiCtx* ctx, FlString label, bool expanded, FlCollapsibleHeaderConfig cfg) {
    FlSignal sig = { 0 };
    ui_update_begin(ctx);
    ui_layout_area(.sizing = { sizing_grow(), sizing_grow() }, .direction = LayoutDirection_TopToBottom,
                   .color = ui_color(0, 0, 0, 255)) {
        sig = fl_collapsible_header_impl(label, expanded, cfg);
    }
    ui_update_end(ctx, 1.0f / 60.0f);
    return sig;
}

static int count_render_cmds(UiRenderCommandType type) {
    int matches = 0;
    const int count = ui_get_render_command_count();
    for_count(i, count) {
        UiRenderCommand cmd;
        if (ui_get_render_command((i32)i, &cmd) && cmd.type == type) {
            matches++;
        }
    }
    return matches;
}

static const u8* header_pixel_at(const FlPixelReadback* buf, int x, int y) {
    return buf->pixels + (size_t)y * (size_t)buf->stride + (size_t)x * 3u;
}

static bool header_wait_icon_ready(FlImageHandle handle) {
    for_count(i, 5000) {
        if (image_get_status(image_get_data((ImageHandle)handle)) == ImageStatus_Ready) {
            return true;
        }
        sleep_ms(1);
    }
    return false;
}

static bool has_visible_border_cmd(void) {
    const int cmd_count = ui_get_render_command_count();
    for_count(i, cmd_count) {
        UiRenderCommand cmd;
        if (!ui_get_render_command((i32)i, &cmd)) {
            continue;
        }
        if (cmd.type == UiRenderCmd_Border && cmd.border_color.a > 0) {
            return true;
        }
    }
    return false;
}

UTEST(ui_collapsible_header, renders_fallback_chevron_for_collapsed_and_expanded) {
    FlUiCtx* ctx = render_fixture_get();
    ASSERT_TRUE_MSG(ctx != nullptr, "render fixture creation failed");
    header_setup_ctx(ctx);

    ImageHandle saved_icons[FlIcon_Count];
    memcpy(saved_icons, ctx->shared->icons, sizeof(saved_icons));
    ctx->shared->icons[FlIcon_ChevronDown] = 0;
    ctx->shared->icons[FlIcon_ChevronRight] = 0;

    FlCollapsibleHeaderConfig cfg = { .icon_color = ui_color(255, 255, 255, 255) };
    header_run_frame(ctx, FL_S("Audio"), false, cfg);
    ASSERT_EQ_MSG(count_render_cmds(UiRenderCmd_Image), 0, "unloaded icon must not emit image command");
    ASSERT_EQ_MSG(count_render_cmds(UiRenderCmd_Custom), 1, "unloaded icon must emit fallback painter command");

    FlPixelReadback buf;
    ASSERT_TRUE_MSG(render_seam_read_pixels(&ctx->shared->renderer, ctx->surface, &buf), "read_pixels failed");
    // Chevron box is at x=[8..24), y=[14..30) inside the 44px-tall (FlWidgetHeight_SM) row with 8px left padding.
    // Right-pointing chevron occupies x=[14..18), y=[18..26); down-pointing occupies x=[12..20), y=[20..24).
    ASSERT_GT_MSG(header_pixel_at(&buf, 14, 18)[0], 200, "collapsed chevron must draw vertical bar at (14, 18)");
    ASSERT_LT_MSG(header_pixel_at(&buf, 12, 20)[0], 20, "collapsed chevron must not draw horizontal wing at (12, 20)");

    header_run_frame(ctx, FL_S("Audio"), true, cfg);
    ASSERT_TRUE_MSG(render_seam_read_pixels(&ctx->shared->renderer, ctx->surface, &buf), "read_pixels failed");
    ASSERT_LT_MSG(header_pixel_at(&buf, 14, 18)[0], 20, "expanded chevron must not draw vertical top at (14, 18)");
    ASSERT_GT_MSG(header_pixel_at(&buf, 12, 20)[0], 200, "expanded chevron must draw horizontal wing at (12, 20)");

    memcpy(ctx->shared->icons, saved_icons, sizeof(saved_icons));
}

UTEST(ui_collapsible_header, renders_svg_icon_chevron_via_fl_icon_load) {
    FlUiCtx* ctx = render_fixture_get();
    ASSERT_TRUE_MSG(ctx != nullptr, "render fixture creation failed");
    header_setup_ctx(ctx);

    ImageHandle saved_icons[FlIcon_Count];
    memcpy(saved_icons, ctx->shared->icons, sizeof(saved_icons));

    FlArena* arena = arena_new();
    FlString root_dir = file_build_path_os(arena, get_current_directory_os(arena), FL_S("unit_test_chevron_icons"));
    file_remove_directory_recursive_os(root_dir);
    FlString images_dir = file_build_path_os(arena, root_dir, FL_S("images"));
    FlString icons_dir = file_build_path_os(arena, images_dir, FL_S("icons"));
    ASSERT_TRUE(file_create_directory_os(root_dir));
    ASSERT_TRUE(file_create_directory_os(images_dir));
    ASSERT_TRUE(file_create_directory_os(icons_dir));

    static const char k_chevron_right_svg[]
        = "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"16\" height=\"16\" viewBox=\"0 0 16 16\">"
          "<polygon points=\"5,1 13,8 5,15\" fill=\"#ffffff\"/></svg>";
    static const char k_chevron_down_svg[]
        = "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"16\" height=\"16\" viewBox=\"0 0 16 16\">"
          "<polygon points=\"1,5 15,5 8,13\" fill=\"#ffffff\"/></svg>";

    FlString right_path = file_build_path_os(arena, icons_dir, FL_S("chevron-right.svg"));
    FlString down_path = file_build_path_os(arena, icons_dir, FL_S("chevron-down.svg"));
    ASSERT_EQ((int)sizeof(k_chevron_right_svg) - 1,
              (int)file_write_os(right_path, (const u8*)k_chevron_right_svg, (i64)sizeof(k_chevron_right_svg) - 1));
    ASSERT_EQ((int)sizeof(k_chevron_down_svg) - 1,
              (int)file_write_os(down_path, (const u8*)k_chevron_down_svg, (i64)sizeof(k_chevron_down_svg) - 1));

    FlVfsMountResult mount = vfs_mount(root_dir);
    ASSERT_EQ_MSG(mount.status, FlVfsMountErrorStatus_Success, "chevron icon scratch dir must mount");
    vfs_wait_all();

    fl_icon_load(mount.mount);
    const FlImageHandle h_right = fl_icon_get(FlIcon_ChevronRight);
    const FlImageHandle h_down = fl_icon_get(FlIcon_ChevronDown);
    ASSERT_TRUE_MSG(header_wait_icon_ready(h_right), "images/icons/chevron-right.svg must decode to Ready");
    ASSERT_TRUE_MSG(header_wait_icon_ready(h_down), "images/icons/chevron-down.svg must decode to Ready");

    FlCollapsibleHeaderConfig cfg = { .icon_color = ui_color(255, 255, 255, 255) };
    FlPixelReadback buf;
    header_run_frame(ctx, FL_S("Audio"), false, cfg);
    ASSERT_EQ_MSG(count_render_cmds(UiRenderCmd_Image), 1, "collapsed header must emit chevron image when ready");
    ASSERT_TRUE_MSG(render_seam_read_pixels(&ctx->shared->renderer, ctx->surface, &buf), "read_pixels failed");
    ASSERT_GT_MSG(header_pixel_at(&buf, 14, 18)[0], 200, "chevron-right.svg must fill right-triangle upper base");
    ASSERT_LT_MSG(header_pixel_at(&buf, 11, 20)[0], 20, "chevron-right.svg must leave left wing empty");

    header_run_frame(ctx, FL_S("Audio"), true, cfg);
    ASSERT_EQ_MSG(count_render_cmds(UiRenderCmd_Image), 1, "expanded header must emit chevron image when ready");
    ASSERT_TRUE_MSG(render_seam_read_pixels(&ctx->shared->renderer, ctx->surface, &buf), "read_pixels failed");
    ASSERT_LT_MSG(header_pixel_at(&buf, 14, 18)[0], 20, "chevron-down.svg must leave upper-middle above base empty");
    ASSERT_GT_MSG(header_pixel_at(&buf, 11, 20)[0], 200, "chevron-down.svg must fill left wing of down triangle");

    fl_vfs_mount_close(mount.mount);
    for_count(i, FlIcon_Count) {
        if (ctx->shared->icons[i] != 0 && ctx->shared->icons[i] != saved_icons[i]) {
            image_free(ctx->shared->icons[i]);
        }
    }
    memcpy(ctx->shared->icons, saved_icons, sizeof(saved_icons));
    file_remove_directory_recursive_os(root_dir);
    fl_arena_destroy(arena);
}

UTEST(ui_collapsible_header, click_and_keyboard_toggle_with_hover_and_focus_feedback) {
    FlUiCtx* ctx = render_fixture_get();
    ASSERT_TRUE_MSG(ctx != nullptr, "render fixture creation failed");
    header_setup_ctx(ctx);

    const FlString label = FL_S("Inspector");
    const FlLayoutId header_id = { .name = label, .id = 0 };
    const u32 clay_id = ui_layout_id_to_clay_id(header_id);
    bool expanded = false;

    // Frame 1: rest state, pointer outside.
    pointer_frame_apply(ctx, (PointerFrame) { .x = 350.0f, .y = 180.0f });
    FlSignal sig = header_run_frame(ctx, label, expanded, (FlCollapsibleHeaderConfig) { 0 });
    ASSERT_FALSE_MSG(sig.hovered, "header must not be hovered when pointer is outside");
    ASSERT_FALSE_MSG(sig.clicked, "header must not be clicked at rest");
    ASSERT_FALSE_MSG(sig.focused, "header must not be focused at rest");

    // Hover over the header row (y = 16 is inside the 44px row). Hover propagates hover -> hot_id -> state.hot
    // across two frames.
    pointer_frame_apply(ctx, (PointerFrame) { .x = 40.0f, .y = 16.0f });
    header_run_frame(ctx, label, expanded, (FlCollapsibleHeaderConfig) { 0 });
    pointer_frame_apply(ctx, (PointerFrame) { .x = 40.0f, .y = 16.0f });
    header_run_frame(ctx, label, expanded, (FlCollapsibleHeaderConfig) { 0 });
    pointer_frame_apply(ctx, (PointerFrame) { .x = 40.0f, .y = 16.0f });
    sig = header_run_frame(ctx, label, expanded, (FlCollapsibleHeaderConfig) { 0 });
    ASSERT_TRUE_MSG(sig.hovered, "header must report hovered when pointer is over the row");

    // Click (press then release) toggles expanded state.
    pointer_frame_apply(ctx, (PointerFrame) { .x = 40.0f, .y = 16.0f, .held = true, .pressed = true });
    sig = header_run_frame(ctx, label, expanded, (FlCollapsibleHeaderConfig) { 0 });
    ASSERT_TRUE_MSG(sig.pressed, "header must report pressed on mouse down");

    pointer_frame_apply(ctx, (PointerFrame) { .x = 40.0f, .y = 16.0f, .held = false, .released = true });
    sig = header_run_frame(ctx, label, expanded, (FlCollapsibleHeaderConfig) { 0 });
    ASSERT_TRUE_MSG(sig.clicked, "header must report clicked on mouse release");
    if (sig.clicked) {
        expanded = !expanded;
    }
    ASSERT_TRUE_MSG(expanded, "click must toggle header to expanded");

    // Focus the header and verify focused signal + keyboard activation on the following frame.
    pointer_frame_apply(ctx, (PointerFrame) { .x = 350.0f, .y = 180.0f });
    ctx->focused_id = clay_id;
    header_run_frame(ctx, label, expanded, (FlCollapsibleHeaderConfig) { 0 });
    sig = header_run_frame(ctx, label, expanded, (FlCollapsibleHeaderConfig) { 0 });
    ASSERT_TRUE_MSG(sig.focused, "header must report focused when focused_id matches");
    ASSERT_FALSE_MSG(sig.activated, "header must not activate without nav_activate_pressed");

    // Activate via keyboard (Space/Enter sets nav_activate_pressed).
    ctx->nav_activate_pressed = true;
    sig = header_run_frame(ctx, label, expanded, (FlCollapsibleHeaderConfig) { 0 });
    ctx->nav_activate_pressed = false;
    ASSERT_TRUE_MSG(sig.activated, "focused header must activate on keyboard activate");
    ASSERT_TRUE_MSG(sig.clicked, "keyboard activation must also set signal.clicked");
    if (sig.clicked) {
        expanded = !expanded;
    }
    ASSERT_FALSE_MSG(expanded, "keyboard activation must toggle header back to collapsed");

    ASSERT_TRUE_MSG(has_visible_border_cmd(), "focused header must emit a visible focus border");
}

typedef struct HeaderPair {
    FlSignal a;
    FlSignal b;
} HeaderPair;

static HeaderPair header_run_pair_frame(FlUiCtx* ctx, FlString label, FlCollapsibleHeaderConfig cfg_a,
                                        FlCollapsibleHeaderConfig cfg_b) {
    HeaderPair pair = { 0 };
    ui_update_begin(ctx);
    ui_layout_area(.sizing = { sizing_grow(), sizing_grow() }, .direction = LayoutDirection_TopToBottom) {
        pair.a = fl_collapsible_header_impl(label, false, cfg_a);
        pair.b = fl_collapsible_header_impl(label, false, cfg_b);
    }
    ui_update_end(ctx, 1.0f / 60.0f);
    return pair;
}

static FlSignal header_click_row(FlUiCtx* ctx, FlString label, bool expanded, FlCollapsibleHeaderConfig cfg) {
    pointer_frame_apply(ctx, (PointerFrame) { .x = 40.0f, .y = 16.0f });
    header_run_frame(ctx, label, expanded, cfg);
    pointer_frame_apply(ctx, (PointerFrame) { .x = 40.0f, .y = 16.0f });
    header_run_frame(ctx, label, expanded, cfg);
    pointer_frame_apply(ctx, (PointerFrame) { .x = 40.0f, .y = 16.0f, .held = true, .pressed = true });
    header_run_frame(ctx, label, expanded, cfg);
    pointer_frame_apply(ctx, (PointerFrame) { .x = 40.0f, .y = 16.0f, .held = false, .released = true });
    return header_run_frame(ctx, label, expanded, cfg);
}

static bool header_chevron_matches(FlUiCtx* ctx, bool expanded) {
    FlPixelReadback buf;
    if (!render_seam_read_pixels(&ctx->shared->renderer, ctx->surface, &buf)) {
        return false;
    }
    const u8 bg = header_pixel_at(&buf, 10, 18)[0];
    const u8 top = header_pixel_at(&buf, 14, 18)[0];
    const u8 wing = header_pixel_at(&buf, 12, 20)[0];
    const u8 clear_max = (u8)(bg < 250 ? bg + 5 : 255);
    if (expanded) {
        return top <= clear_max && wing > 200;
    }
    return top > 200 && wing <= clear_max;
}

UTEST(ui_collapsible_header, chevron_flips_on_click_and_follows_caller_state) {
    FlUiCtx* ctx = render_fixture_get();
    ASSERT_TRUE_MSG(ctx != nullptr, "render fixture creation failed");
    header_setup_ctx(ctx);

    ImageHandle saved_icons[FlIcon_Count];
    memcpy(saved_icons, ctx->shared->icons, sizeof(saved_icons));
    ctx->shared->icons[FlIcon_ChevronDown] = 0;
    ctx->shared->icons[FlIcon_ChevronRight] = 0;

    const FlString label = FL_S("Details");
    const FlCollapsibleHeaderConfig cfg = { .icon_color = ui_color(255, 255, 255, 255) };

    // Clicking while collapsed draws the expanded chevron on the click frame itself.
    FlSignal sig = header_click_row(ctx, label, false, cfg);
    EXPECT_TRUE_MSG(sig.clicked, "release on header row must report clicked");
    EXPECT_TRUE_MSG(header_chevron_matches(ctx, true), "click frame must draw expanded chevron immediately");

    // Normal caller toggles expanded to true on the following frame.
    pointer_frame_apply(ctx, (PointerFrame) { .x = 350.0f, .y = 180.0f });
    header_run_frame(ctx, label, true, cfg);
    EXPECT_TRUE_MSG(header_chevron_matches(ctx, true), "next frame must stay expanded when caller toggles");

    // Clicking while expanded draws collapsed immediately, then snaps back if caller ignores the click.
    sig = header_click_row(ctx, label, true, cfg);
    EXPECT_TRUE_MSG(sig.clicked, "second click on header row must report clicked");
    EXPECT_TRUE_MSG(header_chevron_matches(ctx, false), "click frame must draw collapsed chevron immediately");

    pointer_frame_apply(ctx, (PointerFrame) { .x = 350.0f, .y = 180.0f });
    header_run_frame(ctx, label, true, cfg);
    EXPECT_TRUE_MSG(header_chevron_matches(ctx, true), "next frame must follow caller state if click is ignored");

    // Keyboard activation flips the chevron immediately on the activation frame too.
    ctx->focused_id = ui_layout_id_to_clay_id((FlLayoutId) { .name = label, .id = 0 });
    header_run_frame(ctx, label, true, cfg);
    header_run_frame(ctx, label, true, cfg);
    ctx->nav_activate_pressed = true;
    sig = header_run_frame(ctx, label, true, cfg);
    ctx->nav_activate_pressed = false;
    EXPECT_TRUE_MSG(sig.activated && sig.clicked, "keyboard activate must set activated and clicked");
    EXPECT_TRUE_MSG(header_chevron_matches(ctx, false), "activate frame must draw collapsed chevron immediately");

    memcpy(ctx->shared->icons, saved_icons, sizeof(saved_icons));
}

UTEST(ui_collapsible_header, respects_custom_height_and_id_index) {
    FlUiCtx* ctx = render_fixture_get();
    ASSERT_TRUE_MSG(ctx != nullptr, "render fixture creation failed");
    header_setup_ctx(ctx);

    const FlString label = FL_S("Section");
    const FlCollapsibleHeaderConfig cfg_a = { .height = 24.0f, .widget = { .id_index = 1 } };
    const FlCollapsibleHeaderConfig cfg_b = { .height = 24.0f, .widget = { .id_index = 2 } };

    // Lay out both headers once so their rects are known.
    pointer_frame_apply(ctx, (PointerFrame) { .x = 350.0f, .y = 180.0f });
    header_run_pair_frame(ctx, label, cfg_a, cfg_b);

    // Hover the second header (y = 36 is inside [24, 48]) so hot_id resolves, then press and release.
    pointer_frame_apply(ctx, (PointerFrame) { .x = 40.0f, .y = 36.0f });
    header_run_pair_frame(ctx, label, cfg_a, cfg_b);

    pointer_frame_apply(ctx, (PointerFrame) { .x = 40.0f, .y = 36.0f, .held = true, .pressed = true });
    header_run_pair_frame(ctx, label, cfg_a, cfg_b);

    pointer_frame_apply(ctx, (PointerFrame) { .x = 40.0f, .y = 36.0f, .held = false, .released = true });
    HeaderPair pair = header_run_pair_frame(ctx, label, cfg_a, cfg_b);

    ASSERT_FALSE_MSG(pair.a.clicked, "first header must not be clicked when second is clicked");
    ASSERT_TRUE_MSG(pair.b.clicked, "second header must be clicked independently via id_index");
}
