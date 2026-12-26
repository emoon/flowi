// Regression tests for the software renderer's TLSF image cache: pressure eviction, fragmented pool preflight,
// atomic frame pinning, bounded entry/evicted pools across reload cycles, async/sync reload failure, dimension
// overflow checks across sw_prepare_image and image_cache_alloc_entry, and failed init cleanup.

#include "render/common.h"
#include <render/software/sr_image_backend.h>

typedef struct CacheScope {
    ImageCache* cache;
    ImageCache* prev;
} CacheScope;

static CacheScope cache_scope_begin(ImageCacheConfig config) {
    ImageCache* cache = image_cache_test_create(nullptr, config);
    ImageCache* prev = cache ? image_cache_test_swap_singleton(cache) : nullptr;
    return (CacheScope) { .cache = cache, .prev = prev };
}

static void cache_scope_end(CacheScope* scope) {
    if (!scope->cache) {
        return;
    }
    image_cache_test_swap_singleton(scope->prev);
    image_cache_test_destroy(scope->cache);
    scope->cache = nullptr;
}

static InternalImageData make_rgba_desc(int w, int h) {
    return (InternalImageData) {
        .width = w,
        .height = h,
        .padded_width = w,
        .padded_height = h,
        .stride = w * 4,
        .channels = 4,
        .format = FlImageFormat_Deinterleaved,
        .status = VFS_STATE_SUCCESS,
    };
}

// 56x73x4 + 32 guard = 16384 bytes (exact TLSF 16 KB size class).
static InternalImageData make_exact_16k_desc(void) {
    return make_rgba_desc(56, 73);
}

static ImageCacheEntry* insert_mounted_entry(ImageHandle handle, FlString path) {
    InternalImageData desc = make_exact_16k_desc();
    ImageCacheEntry* entry = image_cache_alloc_entry(&desc);
    if (!entry) {
        return nullptr;
    }
    entry->mount_id = 1;
    entry->relative_path = image_cache_copy_string(path);
    image_cache_mark_request_finished(handle, entry);
    return entry;
}

static bool insert_synthetic_entry(ImageHandle handle, InternalImageData desc) {
    ImageCacheEntry* entry = image_cache_alloc_entry(&desc);
    if (!entry) {
        return false;
    }
    image_cache_mark_request_finished(handle, entry);
    return true;
}

static void mount_stub_red_png(int* utest_result, FlString path, FlVfsMount** out_mount) {
    *out_mount = nullptr;
    ASSERT_TRUE_MSG(render_fixture_get() != nullptr, "render fixture creation failed");
    vfs_test_register_driver(&s_stub_vfs_plugin);
    s_stub_vfs_override_data = k_png_red;
    s_stub_vfs_override_size = sizeof(k_png_red);

    FlVfsMountResult mount_res = vfs_mount(path);
    ASSERT_EQ(mount_res.status, FlVfsMountErrorStatus_Success);
    vfs_wait_all();
    *out_mount = mount_res.mount;
}

static bool wait_registry_cleared(ImageHandle handle) {
    for_count(i, 5000) {
        if (!image_registry_is_ready(handle, nullptr, nullptr)) {
            return true;
        }
        sleep_ms(1);
    }
    return !image_registry_is_ready(handle, nullptr, nullptr);
}

// Under TLSF pool pressure, eviction frees the oldest unused mounted entries without wiping current-frame
// visible images.
UTEST(sr_image_cache, pressure_evicts_oldest_and_preserves_visible) {
    // 64 KB pool (~58 KB usable): fits three 16 KB (56x73x4) entries; a 4th forces eviction.
    CacheScope scope = cache_scope_begin((ImageCacheConfig) { .memory_pool_bytes = 64 * 1024 });
    ASSERT_TRUE_MSG(scope.cache != nullptr, "small test cache must initialize");

    const ImageHandle h1 = 9001, h2 = 9002, h3 = 9003, h4 = 9004;

    image_cache_update(scope.cache, 1);
    ASSERT_TRUE_MSG(insert_mounted_entry(h1, FL_S("a.png")) != nullptr, "h1 alloc succeeds");
    image_cache_update(scope.cache, 2);
    ASSERT_TRUE_MSG(insert_mounted_entry(h2, FL_S("b.png")) != nullptr, "h2 alloc succeeds");
    image_cache_update(scope.cache, 3);
    ASSERT_TRUE_MSG(insert_mounted_entry(h3, FL_S("c.png")) != nullptr, "h3 alloc succeeds");

    ASSERT_TRUE_MSG(image_cache_get_data(h3) != nullptr, "h3 is resident");
    ASSERT_TRUE_MSG(insert_mounted_entry(h4, FL_S("d.png")) != nullptr,
                    "h4 succeeds by immediately reclaiming oldest entry h1");

    const BoolCase post_evict[] = {
        { image_cache_get_data(h2) != nullptr, true, "newer entry h2 survives pressure" },
        { image_cache_get_data(h3) != nullptr, true, "visible entry h3 survives pressure" },
        { image_cache_get_data(h4) != nullptr, true, "new entry h4 is resident" },
        { image_cache_test_stats(scope.cache).evicted_count == 1, true, "only oldest entry h1 was evicted" },
    };
    check_bool_cases(utest_result, post_evict, sizeof_array(post_evict));

    InternalImageData fifth = make_exact_16k_desc();
    ASSERT_TRUE_MSG(image_cache_alloc_entry(&fifth) == nullptr, "alloc must not evict visible current-frame images");
    ASSERT_EQ_MSG((int)image_cache_test_stats(scope.cache).resident_count, 3,
                  "all three visible images remain resident after rejected allocation");

    cache_scope_end(&scope);
}

// In a fragmented pool where a pinned block separates two evictable blocks, a request that cannot fit in any
// contiguous reclaimable run fails without evicting anything; adjacent evictable blocks coalesce cleanly.
UTEST(sr_image_cache, fragmented_pool_preflight_and_coalesce) {
    CacheScope scope = cache_scope_begin((ImageCacheConfig) { .memory_pool_bytes = 64 * 1024 });
    ASSERT_TRUE_MSG(scope.cache != nullptr, "small test cache must initialize");

    const ImageHandle h1 = 9051, h2 = 9052, h3 = 9053;

    image_cache_update(scope.cache, 1);
    ASSERT_TRUE_MSG(insert_mounted_entry(h1, FL_S("left.png")) != nullptr, "left 16K block");
    ASSERT_TRUE_MSG(insert_mounted_entry(h2, FL_S("mid.png")) != nullptr, "middle 16K block");
    ASSERT_TRUE_MSG(insert_mounted_entry(h3, FL_S("right.png")) != nullptr, "right 16K block");

    // Pin only the middle block in frame 2: [Evictable 16K][Pinned 16K][Evictable 16K + ~9K tail].
    // Neither side can satisfy a 28 KB contiguous block, so allocation must fail with zero evictions.
    const ImageHandle mid_only[] = { h2 };
    image_cache_begin_frame(scope.cache, 2, mid_only, sizeof_array(mid_only));

    InternalImageData big = make_rgba_desc(84, 84); // 28224 + 32 = 28256 B (min_fit 28672 B)
    ASSERT_TRUE_MSG(image_cache_alloc_entry(&big) == nullptr, "impossible contiguous request fails in fragmented pool");
    const BoolCase unharmed[] = {
        { image_cache_test_stats(scope.cache).evicted_count == 0, true, "fragmented preflight evicts zero entries" },
        { image_cache_test_stats(scope.cache).resident_count == 3, true, "all three blocks remain resident" },
    };
    check_bool_cases(utest_result, unharmed, sizeof_array(unharmed));

    // Pin only the right block in frame 3: [Evictable 16K][Evictable 16K][Pinned 16K].
    // Left + middle coalesce to 32 KB >= 28672 B, so the 28 KB allocation succeeds while right survives.
    const ImageHandle right_only[] = { h3 };
    image_cache_begin_frame(scope.cache, 3, right_only, sizeof_array(right_only));

    ImageCacheEntry* coalesced = image_cache_alloc_entry(&big);
    ASSERT_TRUE_MSG(coalesced != nullptr, "adjacent evictable blocks coalesce to satisfy 28 KB allocation");
    image_cache_mark_request_finished(9054, coalesced);
    const BoolCase post_coalesce[] = {
        { image_cache_get_data(h3) != nullptr, true, "pinned right block survives coalescing eviction" },
        { image_cache_get_data(9054) != nullptr, true, "coalesced 28 KB entry is resident" },
        { image_cache_test_stats(scope.cache).evicted_count == 2, true, "both adjacent blocks evicted cleanly" },
    };
    check_bool_cases(utest_result, post_coalesce, sizeof_array(post_coalesce));

    cache_scope_end(&scope);
}

// image_cache_begin_frame() atomically pins the incoming frame's visible handles and makes unreferenced
// previous-frame entries immediately reclaimable without blocking workers or wiping visible images.
UTEST(sr_image_cache, begin_frame_pins_visible_and_exposes_dropped_entries) {
    CacheScope scope = cache_scope_begin((ImageCacheConfig) { .memory_pool_bytes = 64 * 1024 });
    ASSERT_TRUE_MSG(scope.cache != nullptr, "small test cache must initialize");

    const ImageHandle keep_h = 9101, drop_a = 9102, drop_b = 9103;

    image_cache_begin_frame(scope.cache, 1, nullptr, 0);
    ASSERT_TRUE_MSG(insert_mounted_entry(keep_h, FL_S("keep.png")) != nullptr, "keep alloc");
    ASSERT_TRUE_MSG(insert_mounted_entry(drop_a, FL_S("drop_a.png")) != nullptr, "drop_a alloc");
    ASSERT_TRUE_MSG(insert_mounted_entry(drop_b, FL_S("drop_b.png")) != nullptr, "drop_b alloc");

    // Frame 2 view switch: only keep_h stays visible; drop_a and drop_b are unreferenced.
    const ImageHandle frame2_visible[] = { keep_h };
    image_cache_begin_frame(scope.cache, 2, frame2_visible, sizeof_array(frame2_visible));

    // A brand-new allocation before any image_cache_get_data() call succeeds immediately without evicting keep_h.
    ASSERT_TRUE_MSG(insert_mounted_entry(9104, FL_S("new.png")) != nullptr,
                    "new allocation succeeds immediately by reclaiming an unreferenced previous-frame entry");
    const BoolCase post_switch[] = {
        { image_cache_get_data(keep_h) != nullptr, true, "frame-2 visible image pinned by begin_frame survived" },
        { image_cache_get_data(9104) != nullptr, true, "new image is resident" },
        { image_cache_test_stats(scope.cache).evicted_count == 1, true, "one unreferenced entry was evicted" },
    };
    check_bool_cases(utest_result, post_switch, sizeof_array(post_switch));

    cache_scope_end(&scope);
}

static bool run_evict_reload_cycle(ImageCache* cache, u64* frame, ImageHandle keep_h, ImageHandle victim_h,
                                   ImageHandle pressure_h) {
    const ImageHandle keep[] = { keep_h };
    image_cache_begin_frame(cache, ++(*frame), keep, sizeof_array(keep));

    if (!insert_synthetic_entry(pressure_h, make_rgba_desc(65, 65))) {
        return false;
    }

    image_cache_free_handle(pressure_h);
    image_cache_update(cache, ++(*frame));

    if (image_cache_get_data(victim_h) != nullptr) {
        return false;
    }
    return wait_image_ready(victim_h);
}

// Repeated evict/reload cycles keep arena usage flat across entry, evicted, and string pools.
UTEST(sr_image_cache, evict_reload_cycles_keep_pool_memory_bounded) {
    FlVfsMount* mount = nullptr;
    mount_stub_red_png(utest_result, FL_S("/stub-cache-churn"), &mount);
    RETURN_IF_FAILED();

    CacheScope scope = cache_scope_begin((ImageCacheConfig) { .memory_pool_bytes = 48 * 1024 });
    ASSERT_TRUE_MSG(scope.cache != nullptr, "small test cache must initialize");

    const FlImageLoadOptions opts_a = { .target_width = 64, .target_height = 64 };
    const FlImageLoadOptions opts_b = { .target_width = 64, .target_height = 64, .detect_black_border = true };
    ImageHandle img_a = image_load_async_with_options(mount, FL_S(STUB_VFS_FILE), opts_a);
    ImageHandle img_b = image_load_async_with_options(mount, FL_S(STUB_VFS_FILE), opts_b);
    ASSERT_TRUE_MSG(wait_image_ready(img_a) && wait_image_ready(img_b), "initial mounted images realize");

    u64 frame = 1;
    const ImageHandle pressure_h = 0x7fff0001u;
    for_count(i, 5) {
        ASSERT_TRUE_MSG(run_evict_reload_cycle(scope.cache, &frame, img_a, img_b, pressure_h),
                        "warmup evict/reload cycle succeeds");
    }

    const ImageCacheTestStats before = image_cache_test_stats(scope.cache);
    for_count(i, 60) {
        ASSERT_TRUE_MSG(run_evict_reload_cycle(scope.cache, &frame, img_a, img_b, pressure_h),
                        "steady-state evict/reload cycle succeeds");
    }
    const ImageCacheTestStats after = image_cache_test_stats(scope.cache);

    const BoolCase bounded[] = {
        { after.arena_bytes_used == before.arena_bytes_used, true,
          "arena bytes stay flat across 60 evict/reload cycles (pools recycle entries and evicted nodes)" },
        { after.evicted_count == 0, true, "evicted lookup is empty once reloaded" },
        { after.resident_count == 2, true, "both images remain resident" },
        { image_cache_get_data(img_a) != nullptr && image_cache_get_data(img_b) != nullptr, true,
          "reloaded images stay readable" },
    };
    check_bool_cases(utest_result, bounded, sizeof_array(bounded));

    image_free(img_a);
    image_free(img_b);
    image_cache_update(scope.cache, ++frame);
    cache_scope_end(&scope);
    fl_vfs_mount_close(mount);
}

// Reload against a closed mount resolves by mount_id safely without UAF, drops the evicted node, and clears readiness.
UTEST(sr_image_cache, failed_reload_on_closed_mount_is_safe_and_surfaces_loss) {
    FlVfsMount* mount = nullptr;
    mount_stub_red_png(utest_result, FL_S("/stub-cache-closed-mount"), &mount);
    RETURN_IF_FAILED();

    CacheScope scope = cache_scope_begin((ImageCacheConfig) { .memory_pool_bytes = 48 * 1024 });
    ASSERT_TRUE_MSG(scope.cache != nullptr, "small test cache must initialize");

    const FlImageLoadOptions opts = { .target_width = 64, .target_height = 64 };
    ImageHandle handle = image_load_async_with_options(mount, FL_S(STUB_VFS_FILE), opts);
    ASSERT_TRUE_MSG(wait_image_ready(handle), "initial mounted load realizes");

    image_cache_update(scope.cache, 2);
    ASSERT_TRUE_MSG(insert_synthetic_entry(0x7fff0011u, make_rgba_desc(90, 90)),
                    "pressure allocation evicts the mounted image");
    ASSERT_EQ_MSG((int)image_cache_test_stats(scope.cache).evicted_count, 1, "handle entered evicted_lookup");

    // Closing the mount frees FlVfsMount; reload looks up mount_id and fails cleanly without dereferencing it.
    fl_vfs_mount_close(mount);

    ASSERT_TRUE_MSG(image_cache_get_data(handle) == nullptr, "failed reload returns nullptr");
    const BoolCase post_fail[] = {
        { image_cache_test_stats(scope.cache).evicted_count == 0, true,
          "failed reload removes and frees the EvictedImageEntry instead of retrying every frame" },
        { image_registry_is_ready(handle, nullptr, nullptr), false,
          "failed reload removes stale readiness from image_registry" },
        { fl_image_status((FlImageHandle)handle) == FlImageStatus_Error, true, "public status reports Error" },
        { image_cache_get_data(handle) == nullptr, true, "subsequent lookups stay clean misses" },
    };
    check_bool_cases(utest_result, post_fail, sizeof_array(post_fail));

    image_free(handle);
    cache_scope_end(&scope);
}

// When an async reload is dispatched on a live mount and later fails decode, sw_prepare_image clears stale
// readiness so the handle transitions to Error instead of staying Ready with no pixels.
UTEST(sr_image_cache, async_reload_decode_failure_surfaces_loss_without_retry) {
    FlVfsMount* mount = nullptr;
    mount_stub_red_png(utest_result, FL_S("/stub-cache-async-fail"), &mount);
    RETURN_IF_FAILED();

    CacheScope scope = cache_scope_begin((ImageCacheConfig) { .memory_pool_bytes = 48 * 1024 });
    ASSERT_TRUE_MSG(scope.cache != nullptr, "small test cache must initialize");

    const FlImageLoadOptions opts = { .target_width = 64, .target_height = 64 };
    ImageHandle handle = image_load_async_with_options(mount, FL_S(STUB_VFS_FILE), opts);
    ASSERT_TRUE_MSG(wait_image_ready(handle), "initial mounted load realizes");

    image_cache_update(scope.cache, 2);
    ASSERT_TRUE_MSG(insert_synthetic_entry(0x7fff0021u, make_rgba_desc(90, 90)),
                    "pressure allocation evicts the mounted image");
    ASSERT_EQ_MSG((int)image_cache_test_stats(scope.cache).evicted_count, 1, "handle entered evicted_lookup");

    // Corrupt the backing data on the live mount so the dispatched async reload fails decode.
    static const u8 k_corrupt[] = { 0xde, 0xad, 0xbe, 0xef, 0x01, 0x02, 0x03, 0x04 };
    s_stub_vfs_override_data = k_corrupt;
    s_stub_vfs_override_size = sizeof(k_corrupt);

    ASSERT_TRUE_MSG(image_cache_get_data(handle) == nullptr, "evicted access dispatches async reload");
    ASSERT_TRUE_MSG(wait_registry_cleared(handle), "failed async reload clears image_registry readiness");
    vfs_wait_all();

    const BoolCase post_async_fail[] = {
        { image_cache_test_stats(scope.cache).evicted_count == 0, true, "evicted node was freed and not re-queued" },
        { wait_public_image_terminal((FlImageHandle)handle) == FlImageStatus_Error, true,
          "public status transitions to Error once VFS settles" },
        { image_cache_get_data(handle) == nullptr, true, "subsequent lookups stay clean misses" },
    };
    check_bool_cases(utest_result, post_async_fail, sizeof_array(post_async_fail));

    image_free(handle);
    cache_scope_end(&scope);
    fl_vfs_mount_close(mount);
}

// Live handles keep reload metadata across periodic cleanup; untracked evictions clear readiness.
UTEST(sr_image_cache, live_metadata_survives_cleanup_and_untracked_loss_surfaces) {
    ASSERT_TRUE_MSG(render_fixture_get() != nullptr, "render fixture creation failed");

    const ImageHandle live_h = 0x7ffe0001u, orphan_h = 0x7ffe0002u;

    {
        CacheScope scope = cache_scope_begin((ImageCacheConfig) {
            .enable_evicted_cache = true,
            .max_evicted_entries = 16,
            .evicted_cleanup_frames = 100,
            .memory_pool_bytes = 48 * 1024,
        });
        ASSERT_TRUE_MSG(scope.cache != nullptr, "test cache init");

        image_cache_update(scope.cache, 1);
        ASSERT_TRUE_MSG(insert_mounted_entry(live_h, FL_S("live.png")) != nullptr, "live alloc");
        ASSERT_TRUE_MSG(insert_mounted_entry(orphan_h, FL_S("orphan.png")) != nullptr, "orphan alloc");
        image_registry_mark_realized(live_h, 64, 64);

        image_cache_update(scope.cache, 2);
        ASSERT_TRUE_MSG(insert_synthetic_entry(0x7ffe0010u, make_exact_16k_desc())
                            && insert_synthetic_entry(0x7ffe0011u, make_exact_16k_desc()),
                        "pressure evicts both entries");
        ASSERT_EQ_MSG((int)image_cache_test_stats(scope.cache).evicted_count, 2, "both entries tracked as evicted");

        image_cache_update(scope.cache, 600);
        ASSERT_EQ_MSG((int)image_cache_test_stats(scope.cache).evicted_count, 1,
                      "live handle metadata preserved while stale orphan handle was cleaned up");
        ASSERT_TRUE_MSG(image_registry_is_ready(live_h, nullptr, nullptr), "live handle remains ready");

        image_cache_free_handle(live_h);
        image_registry_remove(live_h);
        ASSERT_EQ_MSG((int)image_cache_test_stats(scope.cache).evicted_count, 0,
                      "freeing handle releases its evicted metadata");
        cache_scope_end(&scope);
    }

    {
        CacheScope scope = cache_scope_begin((ImageCacheConfig) {
            .enable_evicted_cache = false,
            .max_evicted_entries = 1,
            .memory_pool_bytes = 48 * 1024,
        });
        ASSERT_TRUE_MSG(scope.cache != nullptr, "disabled-evicted cache init");

        const ImageHandle untracked_h = 0x7ffe0020u;
        image_cache_update(scope.cache, 1);
        ASSERT_TRUE_MSG(insert_mounted_entry(untracked_h, FL_S("u.png")) != nullptr, "alloc");
        image_registry_mark_realized(untracked_h, 64, 64);

        image_cache_update(scope.cache, 2);
        ASSERT_TRUE_MSG(insert_synthetic_entry(0x7ffe0021u, make_exact_16k_desc())
                            && insert_synthetic_entry(0x7ffe0022u, make_exact_16k_desc()),
                        "pressure evicts untracked entry");

        ASSERT_FALSE_MSG(image_registry_is_ready(untracked_h, nullptr, nullptr),
                         "eviction without reload metadata clears readiness so loss is surfaced cleanly");
        cache_scope_end(&scope);
    }
}

// Invalid, negative, overflowing, or pool-exceeding padded dimensions are rejected before eviction,
// and sw_prepare_image rejects overflowing decoded shapes before padding/deinterleaving scratch allocation.
UTEST(sr_image_cache, invalid_or_overflowing_dimensions_rejected_before_alloc) {
    ASSERT_TRUE_MSG(render_fixture_get() != nullptr, "render fixture creation failed");

    CacheScope scope = cache_scope_begin((ImageCacheConfig) { .memory_pool_bytes = 64 * 1024 });
    ASSERT_TRUE_MSG(scope.cache != nullptr, "small test cache must initialize");

    const ImageHandle resident_h = 9201;
    image_cache_update(scope.cache, 1);
    ASSERT_TRUE_MSG(insert_mounted_entry(resident_h, FL_S("stay.png")) != nullptr, "seed entry");
    image_cache_update(scope.cache, 2);

    InternalImageData bad_cache_cases[] = {
        { .width = 4, .height = 4, .padded_width = 0, .padded_height = 4, .channels = 4 },
        { .width = 4, .height = 4, .padded_width = -4, .padded_height = 4, .channels = 4 },
        { .width = 4, .height = 4, .padded_width = 4, .padded_height = -1, .channels = 4 },
        { .width = 4, .height = 4, .padded_width = 4, .padded_height = 4, .channels = 0 },
        { .width = 4, .height = 4, .padded_width = 4, .padded_height = 4, .channels = -1 },
        { .width = 4, .height = 4, .padded_width = 4, .padded_height = 4, .channels = 5 },
        { .width = -1, .height = 4, .padded_width = 4, .padded_height = 4, .channels = 4 },
        { .width = INT_MAX, .height = INT_MAX, .padded_width = INT_MAX, .padded_height = INT_MAX, .channels = 4 },
        { .width = 1024, .height = 1024, .padded_width = 1024, .padded_height = 1024, .channels = 4 },
    };

    for_count(i, sizeof_array(bad_cache_cases)) {
        ASSERT_TRUE_MSG(image_cache_alloc_entry(&bad_cache_cases[i]) == nullptr,
                        "invalid or overflowing cache descriptor must be rejected");
    }

    // Production prepare_image path: reject overflowing width+1, stride, pixel-count, interleaved int-offset,
    // and cache-oversize shapes before allocating scratch pixels.
    u8 dummy_pixel[4] = { 0 };
    const FlImageLoadRequest req = { .relative_path = FL_S("bad.png") };
    const FlImageDecodeResult bad_decoded[] = {
        { .pixels = dummy_pixel, .width = INT_MAX, .height = 4, .stride = 4, .channels = 4 },
        { .pixels = dummy_pixel, .width = 50000, .height = 50000, .stride = 50000 * 4, .channels = 4 },
        // Padded pixel count (536M) and row stride (131 KB) fit in int, but interleaved bytes (2.15 GB) exceed INT_MAX.
        { .pixels = dummy_pixel, .width = 32768, .height = 16383, .stride = 32768 * 4, .channels = 4 },
        // Fits in int (~1 MB) but exceeds the 64 KB test cache pool; must fail before scratch allocation.
        { .pixels = dummy_pixel, .width = 512, .height = 512, .stride = 512 * 4, .channels = 4 },
        { .pixels = dummy_pixel, .width = 16, .height = 16, .stride = 8, .channels = 4 },
        { .pixels = dummy_pixel, .width = 0, .height = 4, .stride = 4, .channels = 4 },
        { .pixels = dummy_pixel, .width = 4, .height = 4, .stride = 16, .channels = 0 },
    };
    const ImageHandle bad_h = 0x7ffe0099u;
    arena_scratch_auto(scratch);
    for_count(i, sizeof_array(bad_decoded)) {
        image_registry_mark_realized(bad_h, 4, 4);
        ASSERT_FALSE_MSG(sw_prepare_image(nullptr, bad_h, &bad_decoded[i], scratch.arena, &req),
                         "sw_prepare_image must reject invalid or overflowing decoded shape before padding");
        ASSERT_FALSE_MSG(image_registry_is_ready(bad_h, nullptr, nullptr), "rejected prepare clears stale readiness");
    }

    ASSERT_TRUE_MSG(image_cache_get_data(resident_h) != nullptr,
                    "rejected allocations must not evict existing cached entries");
    cache_scope_end(&scope);
}

// Failed TLSF initialization cleans up its arena and mutex without leaking tracked arenas.
UTEST(sr_image_cache, failed_init_cleans_up_resources) {
    FlMemoryStats before = { 0 };
    FlMemoryStats after = { 0 };
    fl_memory_tracker_get_stats(&before);

    ImageCache* too_small = image_cache_test_create(nullptr, (ImageCacheConfig) { .memory_pool_bytes = 64 });
    ImageCache* too_large = image_cache_test_create(nullptr, (ImageCacheConfig) { .memory_pool_bytes = GB(2) });

    fl_memory_tracker_get_stats(&after);

    const BoolCase checks[] = {
        { too_small == nullptr, true, "undersized TLSF pool fails cleanly" },
        { too_large == nullptr, true, "oversized TLSF pool fails cleanly" },
        { after.live_arena_count == before.live_arena_count, true, "failed cache init leaks zero arenas" },
    };
    check_bool_cases(utest_result, checks, sizeof_array(checks));
}

// Freeing handles recycles ImageCacheEntry nodes with flat arena usage.
UTEST(sr_image_cache, free_handle_recycles_entries_with_bounded_memory) {
    CacheScope scope = cache_scope_begin((ImageCacheConfig) { .memory_pool_bytes = 64 * 1024 });
    ASSERT_TRUE_MSG(scope.cache != nullptr, "small test cache must initialize");

    u64 frame = 1;
    const ImageHandle h = 9301;

    for_count(i, 5) {
        image_cache_update(scope.cache, ++frame);
        ASSERT_TRUE_MSG(insert_mounted_entry(h, FL_S("free.png")) != nullptr, "warmup alloc");
        image_cache_free_handle(h);
        ASSERT_EQ_MSG((int)image_cache_test_pending_free_count(), 1, "same-frame free defers");
        image_cache_update(scope.cache, ++frame);
        ASSERT_EQ_MSG((int)image_cache_test_pending_free_count(), 0, "frame update drains deferred entry");
    }

    const u64 bytes_before = image_cache_test_stats(scope.cache).arena_bytes_used;
    for_count(i, 100) {
        image_cache_update(scope.cache, ++frame);
        ASSERT_TRUE_MSG(insert_mounted_entry(h, FL_S("free.png")) != nullptr, "loop alloc");
        image_cache_update(scope.cache, ++frame);
        image_cache_free_handle(h);
    }
    const ImageCacheTestStats after = image_cache_test_stats(scope.cache);

    const BoolCase checks[] = {
        { after.arena_bytes_used == bytes_before, true, "entry pool reuses slots across 100 alloc/free cycles" },
        { after.evicted_count == 0, true, "explicitly freed handles do not pollute evicted_lookup" },
        { after.pending_free_count == 0, true, "older-frame frees release immediately without queuing" },
    };
    check_bool_cases(utest_result, checks, sizeof_array(checks));

    cache_scope_end(&scope);
}
