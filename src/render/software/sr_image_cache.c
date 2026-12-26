#include <core/arena.h>
#include <core/core.h>
#include <core/string.h>
#include <core/fixed_array.h>
#include <core/hashmap.h>
#include <core/jobsys.h>
#include <core/log.h>
#include <core/math.h>
#include <core/pool_allocator.h>
#include <core/sprintf.h>
#include <core/stats.h>
#include <core/string_allocator.h>
#include <tlsf/tlsf.h>
#include <ui/image/image_decode.h>
#include <ui/image/image_private.h>
#include <ui/image/image_registry.h>
#include "sr_image_convert.h"
#include <core/memory.h>
#include <core/os/os.h>
#include <assert.h>
#include <stdint.h>

#define IMAGE_CACHE_MEMORY_SIZE_MB 512
#define IMAGE_CACHE_MAX_POOL_BYTES GB(1)
#define IMAGE_CACHE_EVICTED_BUCKETS 256

// Atomic: written by main thread (cache_new/cache_destroy), read by worker threads (alloc_entry, mark_finished)
static _Atomic(struct ImageCache*) s_image_cache;

typedef struct ImageCacheStats {
    u32 cache_misses;
    u32 images_cached;
    u32 evictions;
    u32 allocations;
    u32 allocation_failures;
    u32 eviction_cleanup_runs;
} ImageCacheStats;

static void image_cache_register_stats(StatsRegistry* stats, ImageCacheStats* ids) {
    if (!stats) {
        return;
    }

    ids->cache_misses = stats_register_counter(stats, FL_S("cache_misses"), FL_S("image_cache"));
    ids->images_cached = stats_register_counter(stats, FL_S("images_cached"), FL_S("image_cache"));
    ids->evictions = stats_register_counter(stats, FL_S("evictions"), FL_S("image_cache"));
    ids->allocations = stats_register_counter(stats, FL_S("allocations"), FL_S("image_cache"));
    ids->allocation_failures = stats_register_counter(stats, FL_S("allocation_failures"), FL_S("image_cache"));
    ids->eviction_cleanup_runs = stats_register_counter(stats, FL_S("eviction_cleanup_runs"), FL_S("image_cache"));
}

struct ImageCache {
    CACHE_ALIGNED _Atomic u64 current_frame;
    u64 render_epoch;
    FlArena* arena;

    void* memory_pool;
    size_t max_alloc_size;
    tlsf_t tlsf;

    StringAllocator* string_allocator;
    hashmap(ImageHandle, ImageCacheEntry*) handle_lookup;
    hashmap(u64, ImageCacheEntry*) data_lookup;
    hashmap(ImageHandle, EvictedImageEntry*) evicted_lookup;

    pool(ImageCacheEntry) entry_pool;
    pool(EvictedImageEntry) evicted_pool;

    Mutex mutex;
    ImageCacheConfig config;

    // Deferred-free list drained at the next frame boundary (image_cache_begin_frame / image_cache_update).
    ImageCacheEntry** pending_free;
    u32 pending_free_count;
    u32 pending_free_cap;

    StatsRegistry* stats;
    ImageCacheStats stat_ids;
};

#define EVICTION_BATCH_SIZE 32

typedef struct EvictionBatch {
    ImageCacheEntry* entries[EVICTION_BATCH_SIZE];
    u64 epochs[EVICTION_BATCH_SIZE];
    u32 count;
} EvictionBatch;

static bool image_cache_entry_is_evictable(const ImageCache* self, const ImageCacheEntry* entry) {
    return entry->mount_id != 0 && atomic_load(&entry->last_access_frame) < self->render_epoch;
}

static void image_cache_release_entry_now(ImageCache* self, ImageCacheEntry* entry) {
    if (entry->public_data.data) {
        tlsf_free(self->tlsf, entry->public_data.data);
        entry->public_data.data = nullptr;
    }

    string_allocator_free(self->string_allocator, entry->relative_path);
    entry->relative_path = string_empty();
    pool_free(&self->entry_pool, entry);
}

static void image_cache_defer_free(ImageCache* self, ImageCacheEntry* entry) {
    if (self->pending_free_count == self->pending_free_cap) {
        u32 new_cap = self->pending_free_cap ? self->pending_free_cap * 2 : 16;
        ImageCacheEntry** grown = arena_alloc_array(self->arena, ImageCacheEntry*, new_cap);
        if (self->pending_free_count > 0) {
            memcpy(grown, self->pending_free, self->pending_free_count * sizeof(ImageCacheEntry*));
        }
        self->pending_free = grown;
        self->pending_free_cap = new_cap;
    }

    self->pending_free[self->pending_free_count++] = entry;
}

static void image_cache_retire_entry_locked(ImageCache* self, ImageCacheEntry* entry) {
    if (atomic_load(&entry->last_access_frame) >= self->render_epoch) {
        image_cache_defer_free(self, entry);
    } else {
        image_cache_release_entry_now(self, entry);
    }
}

static void image_cache_drain_pending_free_locked(ImageCache* self) {
    for_count(i, self->pending_free_count) {
        image_cache_release_entry_now(self, self->pending_free[i]);
    }
    self->pending_free_count = 0;
}

// Maintains batch sorted oldest-first (ascending epoch) up to EVICTION_BATCH_SIZE entries.
static void image_cache_insert_batch_candidate(EvictionBatch* batch, ImageCacheEntry* entry, u64 last_epoch) {
    if (batch->count == EVICTION_BATCH_SIZE && last_epoch >= batch->epochs[EVICTION_BATCH_SIZE - 1]) {
        return;
    }

    u32 pos = batch->count < EVICTION_BATCH_SIZE ? batch->count++ : EVICTION_BATCH_SIZE - 1;
    while (pos > 0 && batch->epochs[pos - 1] > last_epoch) {
        batch->entries[pos] = batch->entries[pos - 1];
        batch->epochs[pos] = batch->epochs[pos - 1];
        pos--;
    }
    batch->entries[pos] = entry;
    batch->epochs[pos] = last_epoch;
}

// Collects up to EVICTION_BATCH_SIZE oldest evictable entries (oldest first).
static void find_oldest_evictable_entries(ImageCache* self, EvictionBatch* batch) {
    batch->count = 0;

    for_each_hashmap(&self->handle_lookup, handle, entry) {
        (void)handle;
        ImageCacheEntry* item = *entry;
        if (!image_cache_entry_is_evictable(self, item)) {
            continue;
        }
        image_cache_insert_batch_candidate(batch, item, atomic_load(&item->last_access_frame));
    }
}

// Returns the minimum TLSF free-block size that mapping_search() accepts for alloc_size, or 0 if out of range.
static size_t tlsf_required_block_size(size_t alloc_size) {
    const size_t align = tlsf_align_size();
    const size_t min_block = tlsf_block_size_min();
    const size_t max_block = tlsf_block_size_max();

    if (alloc_size == 0 || alloc_size > max_block - align) {
        return 0;
    }

    size_t adjusted = (alloc_size + align - 1) & ~(align - 1);
    if (adjusted < min_block) {
        adjusted = min_block;
    }

    // TLSF SL_INDEX_COUNT = 32 (log2 = 5); SMALL_BLOCK_SIZE = 32 * align.
    const size_t small_block_size = 32 * align;
    if (adjusted < small_block_size) {
        return adjusted;
    }

    const u32 fl = 63u - (u32)clz_u64((u64)adjusted);
    const size_t step = (size_t)1 << (fl - 5u);
    const size_t rounded = (adjusted + step - 1) & ~(step - 1);
    if (rounded < adjusted || rounded >= max_block) {
        return 0;
    }
    return rounded;
}

typedef struct ReclaimScan {
    ImageCache* cache;
    size_t min_fit;
    size_t alloc_overhead;
    size_t run_bytes;
    u32 run_blocks;
    bool can_fit;
} ReclaimScan;

static void tlsf_reclaim_walker(void* ptr, size_t size, int used, void* user) {
    ReclaimScan* scan = (ReclaimScan*)user;
    if (scan->can_fit) {
        return;
    }

    bool reclaimable = !used;
    if (used) {
        ImageCacheEntry** lookup = hashmap_get(&scan->cache->data_lookup, (u64)(uintptr_t)ptr);
        reclaimable = lookup != nullptr && image_cache_entry_is_evictable(scan->cache, *lookup);
    }

    if (!reclaimable) {
        scan->run_bytes = 0;
        scan->run_blocks = 0;
        return;
    }

    scan->run_bytes = scan->run_blocks == 0 ? size : (scan->run_bytes + size + scan->alloc_overhead);
    scan->run_blocks++;
    if (scan->run_bytes >= scan->min_fit) {
        scan->can_fit = true;
    }
}

// Walks physical TLSF blocks to verify whether coalescing free and evictable blocks can produce a contiguous
// block of at least min_fit bytes without touching pinned or current-frame entries.
static bool image_cache_can_reclaim_contiguous(ImageCache* self, size_t min_fit) {
    ReclaimScan scan = {
        .cache = self,
        .min_fit = min_fit,
        .alloc_overhead = tlsf_alloc_overhead(),
    };
    tlsf_walk_pool(tlsf_get_pool(self->tlsf), tlsf_reclaim_walker, &scan);
    return scan.can_fit;
}

FlString image_cache_copy_string(FlString str) {
    ImageCache* self = atomic_load(&s_image_cache);

    // No pool exists until a software backend is created.
    if (!self) {
        return string_empty();
    }

    // The cache mutex guards the string allocator's arena
    mutex_lock(&self->mutex);
    FlString result = string_allocator_copy(self->string_allocator, str);
    mutex_unlock(&self->mutex);

    return result;
}

static bool image_cache_init_tlsf(ImageCache* self, size_t pool_size) {
    const size_t align = tlsf_align_size();
    const size_t overhead = tlsf_size() + tlsf_pool_overhead();
    const size_t min_pool_size = overhead + tlsf_block_size_min() + align;

    if (pool_size < min_pool_size || pool_size > IMAGE_CACHE_MAX_POOL_BYTES) {
        log_error("Invalid image cache pool size: %zu bytes", pool_size);
        return false;
    }

    const size_t pool_bytes = pool_size - tlsf_size();
    const size_t usable = (pool_size - overhead) & ~(align - 1);
    const size_t max_block = tlsf_block_size_max();

    self->memory_pool = fl_arena_alloc_raw(self->arena, pool_size, align);
    self->tlsf = tlsf_create(self->memory_pool);
    if (!self->tlsf) {
        log_error("Failed to initialize TLSF control structure");
        return false;
    }

    if (!tlsf_add_pool(self->tlsf, (u8*)self->memory_pool + tlsf_size(), pool_bytes)) {
        log_error("Failed to initialize TLSF memory pool (%zu bytes)", pool_size);
        tlsf_destroy(self->tlsf);
        self->tlsf = nullptr;
        return false;
    }

    self->max_alloc_size = usable < max_block ? usable : max_block;
    return true;
}

static void image_cache_destroy_instance(ImageCache* self) {
    if (!self) {
        return;
    }

    mutex_lock(&self->mutex);
    image_cache_drain_pending_free_locked(self);
    mutex_unlock(&self->mutex);

    if (self->tlsf) {
        tlsf_destroy(self->tlsf);
        self->tlsf = nullptr;
    }
    if (self->string_allocator) {
        mutex_destroy(&self->string_allocator->lock);
    }
    mutex_destroy(&self->mutex);
    fl_arena_destroy(self->arena);
}

static ImageCache* image_cache_create_instance(StatsRegistry* stats, ImageCacheConfig config) {
    const size_t pool_size = config.memory_pool_bytes ? config.memory_pool_bytes : MB(IMAGE_CACHE_MEMORY_SIZE_MB);

    FlArena* arena = arena_new();
    ImageCache* self = arena_alloc_zero(arena, ImageCache);

    self->arena = arena;
    self->render_epoch = 1;
    self->config = config;
    self->stats = stats;

    image_cache_register_stats(stats, &self->stat_ids);

    if (self->config.max_evicted_entries == 0) {
        self->config.max_evicted_entries = 10000;
        if (self->config.evicted_cleanup_frames == 0) {
            self->config.evicted_cleanup_frames = 36000;
        }
        self->config.enable_evicted_cache = true;
    }

    mutex_init(&self->mutex);

    self->string_allocator = string_allocator_new(arena);
    hashmap_new(&self->handle_lookup, arena, 64);
    hashmap_new(&self->data_lookup, arena, 64);
    hashmap_new(&self->evicted_lookup, arena, IMAGE_CACHE_EVICTED_BUCKETS);
    pool_new(&self->entry_pool, arena);
    pool_new(&self->evicted_pool, arena);

    if (!image_cache_init_tlsf(self, pool_size)) {
        image_cache_destroy_instance(self);
        return nullptr;
    }

    log_debug("Image cache initialized with %zu byte TLSF pool", pool_size);
    return self;
}

ImageCache* image_cache_new(FlArena* parent_arena, StatsRegistry* stats, ImageCacheConfig config) {
    (void)parent_arena;

    // Process-singleton pool: the existing one is shared and never torn down.
    ImageCache* existing = atomic_load(&s_image_cache);
    if (existing) {
        return existing;
    }

    ImageCache* self = image_cache_create_instance(stats, config);
    if (!self) {
        return nullptr;
    }

    // Publish if the slot is still empty. A thread that loses the race destroys its own unpublished pool
    // (no other thread has seen it) and returns the winner's; the slot never goes from a pool back to empty.
    ImageCache* winner = nullptr;
    if (atomic_compare_exchange_strong(&s_image_cache, &winner, self)) {
        return self;
    }

    image_cache_destroy_instance(self);
    return winner;
}

// The pool is a process singleton that outlives every backend; nothing is freed here and process exit
// reclaims it.
void image_cache_destroy(ImageCache* self) {
    FL_VALIDATE(self != nullptr);
    (void)self;
}

static bool image_cache_remove_evicted(ImageCache* self, ImageHandle handle) {
    EvictedImageEntry** evicted_ptr = hashmap_get(&self->evicted_lookup, handle);
    if (!evicted_ptr) {
        return false;
    }

    EvictedImageEntry* evicted = *evicted_ptr;
    string_allocator_free(self->string_allocator, evicted->relative_path);
    evicted->relative_path = string_empty();
    pool_free(&self->evicted_pool, evicted);
    hashmap_remove(&self->evicted_lookup, handle);
    return true;
}

// Called with the cache mutex held. Returns the number of entries removed.
static int image_cache_remove_stale_evicted(ImageCache* self) {
    arena_scratch_auto(temp);

    const u32 evicted_count = hashmap_count(&self->evicted_lookup);
    if (evicted_count == 0) {
        return 0;
    }

    const u64 current = atomic_load(&self->current_frame);
    const u64 cleanup_threshold = self->config.evicted_cleanup_frames;

    fixed_array(ImageHandle) to_remove;
    fixed_array_new(&to_remove, temp.arena, evicted_count);

    // Collect keys to remove (to avoid modifying hashmap during iteration)
    for_each_hashmap(&self->evicted_lookup, handle, evicted_ptr) {
        if (image_registry_is_ready(*handle, nullptr, nullptr)) {
            continue;
        }
        const u64 evicted_at = atomic_load(&(*evicted_ptr)->eviction_frame);
        if (current >= evicted_at && (current - evicted_at) > cleanup_threshold) {
            fixed_array_add(&to_remove, *handle);
        }
    }

    int removed_count = 0;
    for_each_fixed_array(handle, &to_remove) {
        removed_count += image_cache_remove_evicted(self, handle) ? 1 : 0;
    }

    return removed_count;
}

static void image_cache_cleanup_evicted(ImageCache* self) {
    mutex_lock(&self->mutex);

    const int removed_count = image_cache_remove_stale_evicted(self);
    if (removed_count > 0) {
        log_debug("Evicted cache cleanup: Removed %d stale entries (threshold: %llu frames)", removed_count,
                  (u64)self->config.evicted_cleanup_frames);
    }

    stats_inc(self->stats, self->stat_ids.eviction_cleanup_runs);
    mutex_unlock(&self->mutex);
}

void image_cache_begin_frame(ImageCache* self, u64 frame_counter, const ImageHandle* visible_handles,
                             u32 visible_count) {
    if (!self) {
        return;
    }

    atomic_store(&self->current_frame, frame_counter);

    mutex_lock(&self->mutex);
    self->render_epoch++;
    image_cache_drain_pending_free_locked(self);
    for_count(i, visible_count) {
        ImageCacheEntry** lookup = hashmap_get(&self->handle_lookup, visible_handles[i]);
        if (lookup) {
            atomic_store(&(*lookup)->last_access_frame, self->render_epoch);
        }
    }
    mutex_unlock(&self->mutex);

    // Cleanup runs every 600 frames (10 seconds at 60fps)
    if (frame_counter % 600 == 0 && self->config.enable_evicted_cache) {
        image_cache_cleanup_evicted(self);
    }
}

void image_cache_update(ImageCache* self, u64 frame_counter) {
    image_cache_begin_frame(self, frame_counter, nullptr, 0);
}

static bool image_cache_track_eviction(ImageCache* self, ImageCacheEntry* entry, ImageHandle handle) {
    if (!self->config.enable_evicted_cache || entry->mount_id == 0) {
        return false;
    }

    EvictedImageEntry* evicted = nullptr;
    EvictedImageEntry** existing = hashmap_get(&self->evicted_lookup, handle);
    if (existing) {
        evicted = *existing;
        if (evicted->relative_path.data != entry->relative_path.data) {
            string_allocator_free(self->string_allocator, evicted->relative_path);
        }
    } else {
        if (hashmap_count(&self->evicted_lookup) >= self->config.max_evicted_entries) {
            return false;
        }
        evicted = pool_alloc(&self->evicted_pool);
        hashmap_insert(&self->evicted_lookup, handle, evicted);
    }

    evicted->mount_id = entry->mount_id;
    evicted->relative_path = entry->relative_path;
    evicted->options = entry->options;
    atomic_store(&evicted->eviction_frame, atomic_load(&self->current_frame));
    return true;
}

static void evict_entry_immediate(ImageCache* self, ImageCacheEntry* entry) {
    ImageHandle handle = entry->handle;
    bool tracked = false;
    if (handle != IMAGE_HANDLE_INVALID) {
        tracked = image_cache_track_eviction(self, entry, handle);
        hashmap_remove(&self->handle_lookup, handle);
        if (!tracked) {
            image_registry_remove(handle);
        }
    }
    if (entry->public_data.data) {
        hashmap_remove(&self->data_lookup, (u64)(uintptr_t)entry->public_data.data);
    }

    if (tracked) {
        entry->relative_path = string_empty();
    }
    image_cache_release_entry_now(self, entry);
    stats_inc(self->stats, self->stat_ids.evictions);
}

static bool image_cache_fits_required_size(const ImageCache* self, size_t required_size, size_t* out_alloc,
                                           size_t* out_min_fit) {
    if (required_size == 0 || required_size > SIZE_MAX - SR_SCALE_PLANE_LOAD_GUARD) {
        return false;
    }

    const size_t alloc_size = required_size + SR_SCALE_PLANE_LOAD_GUARD;
    const size_t min_fit = tlsf_required_block_size(alloc_size);
    if (min_fit == 0 || min_fit > self->max_alloc_size) {
        return false;
    }

    *out_alloc = alloc_size;
    *out_min_fit = min_fit;
    return true;
}

bool image_cache_can_fit_size(size_t required_size) {
    ImageCache* self = atomic_load(&s_image_cache);
    if (!self) {
        return false;
    }

    size_t alloc_size = 0;
    size_t min_fit = 0;
    return image_cache_fits_required_size(self, required_size, &alloc_size, &min_fit);
}

static bool image_cache_compute_alloc_size(const ImageCache* self, const InternalImageData* image, size_t* out_required,
                                           size_t* out_alloc, size_t* out_min_fit) {
    if (image->width < 0 || image->height < 0 || image->channels <= 0 || image->channels > 4) {
        return false;
    }

    size_t required_size = 0;
    if (!image_checked_pixel_size(image->padded_width, image->padded_height, (size_t)image->channels, &required_size)) {
        return false;
    }

    if (!image_cache_fits_required_size(self, required_size, out_alloc, out_min_fit)) {
        return false;
    }

    *out_required = required_size;
    return true;
}

static void* image_cache_alloc_pixels_locked(ImageCache* self, size_t alloc_size, size_t min_fit) {
    void* data = tlsf_malloc(self->tlsf, alloc_size);
    if (data) {
        return data;
    }

    if (!image_cache_can_reclaim_contiguous(self, min_fit)) {
        return nullptr;
    }

    for (;;) {
        EvictionBatch batch = { 0 };
        find_oldest_evictable_entries(self, &batch);
        if (batch.count == 0) {
            return nullptr;
        }

        for_count(i, batch.count) {
            evict_entry_immediate(self, batch.entries[i]);
            data = tlsf_malloc(self->tlsf, alloc_size);
            if (data) {
                return data;
            }
        }
    }
}

ImageCacheEntry* image_cache_alloc_entry(InternalImageData* image) {
    ImageCache* self = atomic_load(&s_image_cache);

    FL_VALIDATE_RET(self != nullptr && image != nullptr, nullptr);

    size_t required_size = 0;
    size_t alloc_size = 0;
    size_t min_fit = 0;
    if (!image_cache_compute_alloc_size(self, image, &required_size, &alloc_size, &min_fit)) {
        log_error("Invalid or overflowing image dimensions (%dx%d, channels=%d)", image->padded_width,
                  image->padded_height, image->channels);
        stats_inc(self->stats, self->stat_ids.allocation_failures);
        return nullptr;
    }

    mutex_lock(&self->mutex);

    void* data = image_cache_alloc_pixels_locked(self, alloc_size, min_fit);
    if (!data) {
        log_error("Failed to allocate %zu bytes from image cache", alloc_size);
        stats_inc(self->stats, self->stat_ids.allocation_failures);
        mutex_unlock(&self->mutex);
        return nullptr;
    }

    ImageCacheEntry* entry = pool_alloc(&self->entry_pool);
    entry->public_data.data = data;
    entry->public_data.width = image->width;
    entry->public_data.height = image->height;
    entry->public_data.padded_width = image->padded_width;
    entry->public_data.padded_height = image->padded_height;
    entry->public_data.stride = image->stride;
    entry->public_data.channels = image->channels;
    entry->public_data.format = image->format;
    entry->allocated_size = tlsf_block_size(data);

    stats_inc(self->stats, self->stat_ids.allocations);

    atomic_store(&entry->last_access_frame, self->render_epoch);

    // The entry is not yet in handle_lookup, so the mutex is released before the large copy.
    mutex_unlock(&self->mutex);

    memset((u8*)data + required_size, 0, SR_SCALE_PLANE_LOAD_GUARD);
    if (image->data) {
        memcpy(data, image->data, required_size);
    }

    return entry;
}

// Pixels for a handle. Returns nullptr until the request is marked finished. An evicted handle starts a reload
// and returns nullptr until that completes.

ImageData* image_cache_get_data(ImageHandle handle) {
    ImageCache* self = atomic_load(&s_image_cache);

    FL_VALIDATE_RET(self != nullptr, nullptr);

    u64 reload_mount_id = 0;
    FlString reload_path = string_empty();
    FlImageLoadOptions reload_options = { 0 };
    bool trigger_reload = false;

    mutex_lock(&self->mutex);

    ImageCacheEntry** entry_lookup = hashmap_get(&self->handle_lookup, handle);
    if (entry_lookup) {
        ImageCacheEntry* entry = *entry_lookup;
        atomic_store(&entry->last_access_frame, self->render_epoch);
        ImageData* data = &entry->public_data;
        mutex_unlock(&self->mutex);
        return data;
    }

    EvictedImageEntry** evicted_lookup = hashmap_get(&self->evicted_lookup, handle);
    if (evicted_lookup) {
        EvictedImageEntry* evicted = *evicted_lookup;
        reload_mount_id = evicted->mount_id;
        reload_path = evicted->relative_path;
        reload_options = evicted->options;
        evicted->relative_path = string_empty();
        image_cache_remove_evicted(self, handle);
        trigger_reload = true;
    } else {
        stats_inc(self->stats, self->stat_ids.cache_misses);
    }

    mutex_unlock(&self->mutex);

    if (trigger_reload) {
        ImageHandle reloaded_handle = image_reload_evicted(reload_mount_id, reload_path, reload_options, handle);
        string_allocator_free(self->string_allocator, reload_path);
        if (reloaded_handle != handle) {
            image_registry_remove(handle);
        }
    }

    return nullptr;
}

// Record a cache miss for an initial image load. Data is stored in the cache before image_get_data() is
// called, so the miss has to be counted when the load is initiated.

void image_cache_record_initial_miss(void) {
    ImageCache* self = atomic_load(&s_image_cache);
    if (self) {
        stats_inc(self->stats, self->stat_ids.cache_misses);
    }
}

// Called once we know the vfs has finished processing the image

void image_cache_mark_request_finished(ImageHandle handle, ImageCacheEntry* cache_entry) {
    ImageCache* self = atomic_load(&s_image_cache);

    if (!self) {
        log_error("image_cache_mark_request_finished: cache not initialized (handle=%u)", (unsigned)handle);
        return;
    }

    mutex_lock(&self->mutex);
    ImageCacheEntry** existing = hashmap_get(&self->handle_lookup, handle);
    if (existing && *existing != cache_entry) {
        ImageCacheEntry* old_entry = *existing;
        if (old_entry->public_data.data) {
            hashmap_remove(&self->data_lookup, (u64)(uintptr_t)old_entry->public_data.data);
        }
        image_cache_retire_entry_locked(self, old_entry);
    }
    image_cache_remove_evicted(self, handle);
    cache_entry->handle = handle;
    hashmap_insert(&self->handle_lookup, handle, cache_entry);
    if (cache_entry->public_data.data) {
        hashmap_insert(&self->data_lookup, (u64)(uintptr_t)cache_entry->public_data.data, cache_entry);
    }
    stats_inc(self->stats, self->stat_ids.images_cached);
    mutex_unlock(&self->mutex);
}

void image_cache_free_handle(ImageHandle handle) {
    ImageCache* self = atomic_load(&s_image_cache);
    if (!self) {
        return;
    }

    mutex_lock(&self->mutex);

    ImageCacheEntry** entry_lookup = hashmap_get(&self->handle_lookup, handle);
    if (entry_lookup) {
        ImageCacheEntry* entry = *entry_lookup;
        hashmap_remove(&self->handle_lookup, handle);
        if (entry->public_data.data) {
            hashmap_remove(&self->data_lookup, (u64)(uintptr_t)entry->public_data.data);
        }
        image_cache_retire_entry_locked(self, entry);
    }

    image_cache_remove_evicted(self, handle);
    mutex_unlock(&self->mutex);
}

// Pool-residency hooks for tests (see image_cache.h): evict_keep removes an entry from the lookup but keeps its
// pixels, and restore makes it resident again.

void* image_cache_test_evict_keep(ImageHandle handle) {
    ImageCache* self = atomic_load(&s_image_cache);
    if (!self) {
        return nullptr;
    }

    mutex_lock(&self->mutex);
    ImageCacheEntry** lookup = hashmap_get(&self->handle_lookup, handle);
    ImageCacheEntry* entry = lookup ? *lookup : nullptr;
    if (entry) {
        hashmap_remove(&self->handle_lookup, handle);
        if (entry->public_data.data) {
            hashmap_remove(&self->data_lookup, (u64)(uintptr_t)entry->public_data.data);
        }
        stats_inc(self->stats, self->stat_ids.evictions);
    }
    mutex_unlock(&self->mutex);
    return entry;
}

bool image_cache_test_restore(ImageHandle handle, void* entry) {
    ImageCache* self = atomic_load(&s_image_cache);
    if (!self || !entry) {
        return false;
    }

    ImageCacheEntry* restored = (ImageCacheEntry*)entry;
    mutex_lock(&self->mutex);
    hashmap_insert(&self->handle_lookup, handle, restored);
    if (restored->public_data.data) {
        hashmap_insert(&self->data_lookup, (u64)(uintptr_t)restored->public_data.data, restored);
    }
    mutex_unlock(&self->mutex);
    return true;
}

// Test accessors.

ImageCache* image_cache_get_sys(void) {
    return atomic_load(&s_image_cache);
}

// Number of entries queued for the deferred-free drain in image_cache_begin_frame / image_cache_update.
u32 image_cache_test_pending_free_count(void) {
    ImageCache* self = atomic_load(&s_image_cache);
    if (!self) {
        return 0;
    }

    mutex_lock(&self->mutex);
    u32 count = self->pending_free_count;
    mutex_unlock(&self->mutex);
    return count;
}

ImageCache* image_cache_test_create(StatsRegistry* stats, ImageCacheConfig config) {
    return image_cache_create_instance(stats, config);
}

void image_cache_test_destroy(ImageCache* self) {
    image_cache_destroy_instance(self);
}

ImageCache* image_cache_test_swap_singleton(ImageCache* replacement) {
    return atomic_exchange(&s_image_cache, replacement);
}

ImageCacheTestStats image_cache_test_stats(const ImageCache* self) {
    ImageCacheTestStats out = { 0 };
    if (!self) {
        return out;
    }

    ImageCache* cache = (ImageCache*)self;
    mutex_lock(&cache->mutex);
    FlArenaStats astats = { 0 };
    arena_stats(cache->arena, &astats);
    out.arena_bytes_used = astats.pos;
    out.resident_count = hashmap_count(&cache->handle_lookup);
    out.evicted_count = hashmap_count(&cache->evicted_lookup);
    out.pending_free_count = cache->pending_free_count;
    mutex_unlock(&cache->mutex);
    return out;
}
