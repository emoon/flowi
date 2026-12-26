#include "kb_route_fixture.h"
#include "vfs_test_support.h"
#include <core/stats.h>
#include <float.h>
#include <math.h>
#include <string.h>

#include "fixtures/fonts/fallback_test_font.h"
#include "fixtures/fonts/fixed_pitch_test_fonts.h"
#include "fixtures/fonts/glyph_test_fonts.h"

static u64 cache_stat(const KbRoute* route, FlString name) {
    return stats_get_value_by_name(font_cache_stats(route->cache), name, FL_S("shaped_run_cache"));
}

UTEST(shaped_run_font_cache, measure_and_draw_share_one_entry) {
    KbRoute route = kb_route_open();
    ASSERT_TRUE(route.roboto != FONT_ID_INVALID);
    const FlString text = FL_S("AVATAR Wave. To: fjord office");
    const FlTextStyle style = { .font_id = route.roboto, .font_size = 14.0f };

    const float measured = font_cache_measure_text(route.cache, text, style).width;
    const FlShapedRun drawn = font_cache_shape_run(route.cache, route.roboto, 56, text);
    const FlShapedRun again = font_cache_shape_run(route.cache, route.roboto, 56, text);
    font_cache_shape_run(route.cache, route.roboto, 88, text);

    ASSERT_EQ(measured, (float)drawn.width / 64.0f);
    ASSERT_TRUE(drawn.glyphs == again.glyphs);
    ASSERT_EQ(cache_stat(&route, FL_S("misses")), 2ULL);

    kb_route_close(&route);
}

UTEST(shaped_run_font_cache, unshaped_faces_never_reach_the_cache) {
    KbRoute route = kb_route_open();
    const FlFontId mono
        = font_cache_load_font_memory(route.cache, k_fixed_pitch_test_ttf, k_fixed_pitch_test_ttf_size, 16);
    const FlFontId builtin = font_cache_load_default_font(route.cache, 2);
    ASSERT_TRUE(font_cache_is_fixed_pitch(route.cache, mono));

    font_cache_shape_run(route.cache, mono, 56, FL_S("AB AB"));
    font_cache_shape_run(route.cache, builtin, 0, FL_S("AV"));
    font_cache_get_text_size(route.cache, FL_S("AB"), mono, 14);

    ASSERT_EQ(cache_stat(&route, FL_S("misses")), 0ULL);

    kb_route_close(&route);
}

UTEST(shaped_run_font_cache, a_new_fallback_empties_the_cache) {
    KbRoute route = kb_route_open();
    const FlFontId primary = font_cache_load_font_memory(route.cache, k_glyph_test_ttf, k_glyph_test_ttf_size, 32);
    const FlFontId fallback
        = font_cache_load_font_memory(route.cache, k_fallback_test_ttf, k_fallback_test_ttf_size, 32);
    const u32 unmapped = font_cache_shape_run(route.cache, primary, 128, FL_S("AoB")).glyphs[2].glyph_index;

    font_cache_set_fallback_font(route.cache, fallback);
    const FlShapedRun run = font_cache_shape_run(route.cache, primary, 128, FL_S("AoB"));

    ASSERT_EQ((int)unmapped, 0);
    ASSERT_EQ((int)run.glyphs[2].font, (int)fallback);
    ASSERT_EQ(cache_stat(&route, FL_S("misses")), 2ULL);

    kb_route_close(&route);
}

static u32 mount_live_ops(FlVfsMount* mount) {
    mutex_lock_auto(&g_vfs_state->handle_lock);
    return mount->ops_count;
}

static bool log_contains_font_msg(const char* log_text, const char* prefix, FlFontId id) {
    char needle[64];
    snprintf(needle, sizeof(needle), "%s %d", prefix, id);
    return strstr(log_text, needle) != nullptr;
}

UTEST(shaped_run_font_cache, update_closes_loaded_and_failed_vfs_handles_and_logs_failures) {
    FlVfsMount* stub = stub_mount_ready();
    FlVfsMount* disk = vfs_mount_ready(FL_S(FLOWI_TEST_DATA_DIR));
    ASSERT_TRUE(disk != nullptr && stub != nullptr);

    ScratchDir log_dir = { 0 };
    ASSERT_TRUE(scratch_dir_create(&log_dir, FL_S("font_cache_update_log")));
    const bool log_open = fl_log_file_init(log_dir.dir);
    fl_log_set_level(LogLevel_Error);

    FlFontCache* cache = font_cache_new(s_arena);
    const FlFontId good = font_cache_load_font(cache, disk, FL_S("Roboto-Regular.ttf"), 16);
    const FlFontId missing = font_cache_load_font(cache, disk, FL_S("no_such_font.ttf"), 16);
    const FlFontId corrupt = font_cache_load_font(cache, stub, FL_S(STUB_VFS_FILE), 16);
    vfs_wait_all();

    const u32 ops_before = mount_live_ops(disk) + mount_live_ops(stub);

    font_cache_update(cache);

    const u32 ops_after = mount_live_ops(disk) + mount_live_ops(stub);
    const FontStatus good_status = font_cache_get_font_status(cache, good);
    const FontStatus missing_status = font_cache_get_font_status(cache, missing);
    const FontStatus corrupt_status = font_cache_get_font_status(cache, corrupt);

    u8 log_buf[16384] = { 0 };
    const i64 log_bytes = file_read_os(log_buf, fl_log_file_get_path(), (i64)sizeof(log_buf) - 1);
    const bool logged_missing
        = log_bytes > 0 && log_contains_font_msg((const char*)log_buf, "Font loading failed for FlFontId", missing);
    const bool logged_corrupt
        = log_bytes > 0 && log_contains_font_msg((const char*)log_buf, "Font loading failed for FlFontId", corrupt);

    fl_log_file_shutdown();
    scratch_dir_destroy(&log_dir);
    font_cache_destroy(cache);
    fl_vfs_mount_close(disk);
    fl_vfs_mount_close(stub);

    ASSERT_TRUE(log_open);
    ASSERT_EQ((int)ops_before, 3);
    ASSERT_EQ((int)ops_after, 0);
    ASSERT_EQ((int)good_status, (int)FontStatus_Ready);
    ASSERT_EQ((int)missing_status, (int)FontStatus_Failed);
    ASSERT_EQ((int)corrupt_status, (int)FontStatus_Failed);
    ASSERT_TRUE(logged_missing && logged_corrupt);
}

UTEST(shaped_run_font_cache, update_preserves_ready_status_after_mount_close) {
    fl_vfs_init(s_arena);
    FlVfsMount* disk = vfs_mount_ready(FL_S(FLOWI_TEST_DATA_DIR));
    ASSERT_TRUE(disk != nullptr);

    ScratchDir log_dir = { 0 };
    ASSERT_TRUE(scratch_dir_create(&log_dir, FL_S("font_cache_retired_log")));
    const bool log_open = fl_log_file_init(log_dir.dir);
    fl_log_set_level(LogLevel_Info);

    FlFontCache* cache = font_cache_new(s_arena);
    const FlFontId good = font_cache_load_font(cache, disk, FL_S("Roboto-Regular.ttf"), 16);
    vfs_wait_all();
    fl_vfs_mount_close(disk);

    font_cache_update(cache);
    const FontStatus status = font_cache_get_font_status(cache, good);

    u8 log_buf[16384] = { 0 };
    const i64 log_bytes = file_read_os(log_buf, fl_log_file_get_path(), (i64)sizeof(log_buf) - 1);
    const bool logged_ready
        = log_bytes > 0 && log_contains_font_msg((const char*)log_buf, "Font loaded successfully for FlFontId", good);

    fl_log_file_shutdown();
    scratch_dir_destroy(&log_dir);
    font_cache_destroy(cache);

    ASSERT_TRUE(log_open && logged_ready);
    ASSERT_EQ((int)status, (int)FontStatus_Ready);
}

typedef struct WorkerCloseParkCtx {
    FlVfsMount* mount;
    _Atomic bool in_callback;
    _Atomic bool close_mount;
    _Atomic bool mount_closed;
    _Atomic bool release;
} WorkerCloseParkCtx;

static FlVfsData park_and_close_mount_callback(void* data, i64 size, void* user_data) {
    WorkerCloseParkCtx* ctx = (WorkerCloseParkCtx*)user_data;
    atomic_store(&ctx->in_callback, true);
    if (vfs_await_flag(&ctx->close_mount) && ctx->mount != nullptr) {
        fl_vfs_mount_close(ctx->mount);
    }
    atomic_store(&ctx->mount_closed, true);
    (void)vfs_await_flag(&ctx->release);
    return (FlVfsData) { .data = data, .size = size, .success = true };
}

typedef struct DestroyOrderProbe {
    FlFontCache* cache;
    FlFontId live_id;
    FlFontId queued_id;
    _Atomic bool* release_flag;
    _Atomic bool live_destroy_seen;
    _Atomic bool queued_was_loading;
} DestroyOrderProbe;

static DestroyOrderProbe s_destroy_probe;

static void observe_before_destroy_face(FlFontId id) {
    if (id != s_destroy_probe.live_id) {
        return;
    }
    const bool loading
        = font_cache_get_font_status(s_destroy_probe.cache, s_destroy_probe.queued_id) == FontStatus_Loading;
    atomic_store(&s_destroy_probe.queued_was_loading, loading);
    atomic_store(&s_destroy_probe.live_destroy_seen, true);
    if (loading) {
        atomic_store(s_destroy_probe.release_flag, true);
    }
}

typedef struct DestroyDrainCtx {
    _Atomic bool* release_flag;
    _Atomic bool done;
} DestroyDrainCtx;

static void* destroy_drain_releaser(void* arg) {
    DestroyDrainCtx* ctx = (DestroyDrainCtx*)arg;
    (void)vfs_await_flag_for(&ctx->done, 50000000ull);
    atomic_store(ctx->release_flag, true);
    return nullptr;
}

static bool start_worker_park(WorkerCloseParkCtx* park, FlVfsMount* mount, bool close_mount_on_worker,
                              FlVfsHandle* parker) {
    *park = (WorkerCloseParkCtx) { .mount = close_mount_on_worker ? mount : nullptr };
    atomic_init(&park->in_callback, false);
    atomic_init(&park->close_mount, false);
    atomic_init(&park->mount_closed, false);
    atomic_init(&park->release, false);

    *parker = vfs_mount_read_all_prepare(mount, FL_S(STUB_VFS_FILE), park_and_close_mount_callback, park, nullptr,
                                         FL_VFS_HANDLE_INVALID);
    if (*parker == FL_VFS_HANDLE_INVALID) {
        return false;
    }
    vfs_dispatch(*parker);
    return vfs_await_flag_for(&park->in_callback, VFS_AWAIT_SHORT_NS);
}

static bool destroy_with_releaser(FlFontCache* cache, _Atomic bool* release_flag) {
    DestroyDrainCtx drain = { .release_flag = release_flag };
    atomic_init(&drain.done, false);
    Thread releaser = { 0 };
    const bool started = os_thread_create(&releaser, destroy_drain_releaser, &drain);
    if (!started) {
        atomic_store(release_flag, true);
    }

    font_cache_destroy(cache);
    atomic_store(&drain.done, true);
    if (started) {
        os_thread_join(&releaser);
    }
    return started;
}

static bool run_destroy_drain_case(bool close_mount_on_worker, bool* saw_live_destroy, bool* saw_queued_loading) {
    FlVfsMount* mount = stub_mount_ready();
    if (mount == nullptr) {
        return false;
    }

    WorkerCloseParkCtx park;
    FlVfsHandle parker = FL_VFS_HANDLE_INVALID;
    const bool parked = start_worker_park(&park, mount, close_mount_on_worker, &parker);

    FlFontCache* cache = font_cache_new(s_arena);
    const FlFontId live = font_cache_load_font_memory(cache, k_glyph_test_ttf, k_glyph_test_ttf_size, 32);
    const FlFontId queued = font_cache_load_font(cache, mount, FL_S(STUB_VFS_FILE), 16);

    atomic_store(&park.close_mount, true);
    const bool closed = vfs_await_flag_for(&park.mount_closed, VFS_AWAIT_SHORT_NS);

    s_destroy_probe = (DestroyOrderProbe) {
        .cache = cache,
        .live_id = live,
        .queued_id = queued,
        .release_flag = &park.release,
    };
    atomic_init(&s_destroy_probe.live_destroy_seen, false);
    atomic_init(&s_destroy_probe.queued_was_loading, true);
    g_font_cache_test_before_destroy_face = observe_before_destroy_face;

    const bool started = destroy_with_releaser(cache, &park.release);
    g_font_cache_test_before_destroy_face = nullptr;

    fl_vfs_wait(parker);
    vfs_wait_all();
    fl_vfs_close(parker);
    if (!close_mount_on_worker || !closed) {
        fl_vfs_mount_close(mount);
    }

    *saw_live_destroy = atomic_load(&s_destroy_probe.live_destroy_seen);
    *saw_queued_loading = atomic_load(&s_destroy_probe.queued_was_loading);
    const bool fonts_ok = live != FONT_ID_INVALID && queued != FONT_ID_INVALID;
    return parked && closed && started && fonts_ok;
}

UTEST(shaped_run_font_cache, destroy_drains_in_flight_load_before_destroying_live_face) {
    bool saw_live = false;
    bool saw_loading = true;
    ASSERT_TRUE(run_destroy_drain_case(false, &saw_live, &saw_loading));
    ASSERT_TRUE(saw_live);
    ASSERT_FALSE(saw_loading);
}

UTEST(shaped_run_font_cache, destroy_drains_in_flight_load_after_worker_mount_close) {
    bool saw_live = false;
    bool saw_loading = true;
    ASSERT_TRUE(run_destroy_drain_case(true, &saw_live, &saw_loading));
    ASSERT_TRUE(saw_live);
    ASSERT_FALSE(saw_loading);
}

UTEST(shaped_run_font_cache, set_fallback_while_another_face_is_loading_switches_ready_faces) {
    FlVfsMount* mount = stub_mount_ready();
    ASSERT_TRUE(mount != nullptr);

    VfsParkCtx park;
    FlVfsHandle parker = FL_VFS_HANDLE_INVALID;
    const bool parked = vfs_park_worker(&park, mount, &parker, FL_S(STUB_VFS_FILE));

    FlFontCache* cache = font_cache_new(s_arena);
    const FlFontId primary = font_cache_load_font_memory(cache, k_glyph_test_ttf, k_glyph_test_ttf_size, 32);
    const FlFontId fallback = font_cache_load_font_memory(cache, k_fallback_test_ttf, k_fallback_test_ttf_size, 32);
    const FlFontId loading = font_cache_load_font(cache, mount, FL_S(STUB_VFS_FILE), 16);

    font_cache_shape_run(cache, primary, 128, FL_S("AoB"));
    font_cache_set_fallback_font(cache, fallback);

    const FontStatus loading_status = font_cache_get_font_status(cache, loading);
    const FlShapedRun run = font_cache_shape_run(cache, primary, 128, FL_S("AoB"));
    const FlFontId resolved_font = run.count > 2 ? run.glyphs[2].font : FONT_ID_INVALID;

    atomic_store(&park.release, true);
    fl_vfs_wait(parker);
    vfs_wait_all();
    fl_vfs_close(parker);
    font_cache_destroy(cache);
    fl_vfs_mount_close(mount);

    ASSERT_TRUE(parked);
    ASSERT_EQ((int)loading_status, (int)FontStatus_Loading);
    ASSERT_EQ((int)resolved_font, (int)fallback);
}

UTEST(shaped_run_font_cache, quantize_size_clamps_near_u16_max_without_wrapping) {
    for (u32 size = 65531; size <= UINT16_MAX; size++) {
        ASSERT_EQ((int)font_cache_quantize_size((u16)size), 65528);
    }
    ASSERT_EQ((int)font_cache_whole_px_to_q4(65535), 65535);
}

UTEST(shaped_run_font_cache, non_finite_tab_width_leaves_tabs_as_shaped) {
    FlFontCache* cache = font_cache_new(s_arena);
    const FlFontId mono = font_cache_load_font_memory(cache, k_fixed_pitch_test_ttf, k_fixed_pitch_test_ttf_size, 16);
    const FlString text = FL_S("a\tb");
    const FlShapedRun plain = font_cache_shape_run(cache, mono, 52, text);
    const i64 plain_width = plain.width;
    const u32 plain_count = plain.count;
    const FlTextStyle base_style = { .font_id = mono, .font_size = 13.0f, .tab_width = 0.0f };
    const float plain_measured = font_cache_measure_text(cache, text, base_style).width;

    const float bad_widths[] = { NAN, INFINITY, -INFINITY, FLT_MAX };
    for_count(i, sizeof_array(bad_widths)) {
        const FlShapedRun line = font_cache_shape_line(cache, mono, 52, (TabbedLine) { text, bad_widths[i] });
        const FlTextStyle style = { .font_id = mono, .font_size = 13.0f, .tab_width = bad_widths[i] };
        const FlTextMetrics measured = font_cache_measure_text(cache, text, style);

        ASSERT_TRUE(line.width == plain_width && line.count == plain_count);
        ASSERT_TRUE(isfinite(measured.width));
        ASSERT_NEAR(measured.width, plain_measured, 0.0001f);
    }

    font_cache_destroy(cache);
}
