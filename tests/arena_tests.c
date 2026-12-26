#include "utest/utest.h"
#include <core/arena.h>
#include <core/arena_typed.h>
#include <core/memory.h>
#include <stdint.h>
#include <string.h>

static bool arena_ptr_is_aligned(void* ptr, u64 alignment) {
    return ((uintptr_t)ptr & (alignment - 1)) == 0;
}

static void fill_memory_pattern(void* ptr, u64 size, u8 pattern) {
    memory_set(ptr, size, pattern, size);
}

static bool check_memory_pattern(void* ptr, u64 size, u8 pattern) {
    u8* bytes = (u8*)ptr;
    for (u64 i = 0; i < size; i++) {
        if (bytes[i] != pattern) {
            return false;
        }
    }
    return true;
}

UTEST(arena, new_and_destroy) {
    FlArena* arena = arena_new(.reserved_size = GB(2));
    ASSERT_NE(arena, nullptr);

    void* ptr = fl_arena_alloc_raw(arena, 64, 8);
    ASSERT_NE(ptr, nullptr);

    fl_arena_destroy(arena);
}

UTEST(arena, alloc_raw_basic) {
    FlArena* arena = arena_new(.reserved_size = GB(2));

    void* ptr = fl_arena_alloc_raw(arena, 1024, 16);
    ASSERT_NE(ptr, nullptr);
    ASSERT_TRUE(arena_ptr_is_aligned(ptr, 16));

    fill_memory_pattern(ptr, 1024, 0xAB);
    ASSERT_TRUE(check_memory_pattern(ptr, 1024, 0xAB));

    fl_arena_destroy(arena);
}

UTEST(arena, alloc_raw_alignment) {
    FlArena* arena = arena_new(.reserved_size = GB(2));

    void* ptr1 = fl_arena_alloc_raw(arena, 64, 1);
    ASSERT_TRUE(arena_ptr_is_aligned(ptr1, 1));

    void* ptr4 = fl_arena_alloc_raw(arena, 64, 4);
    ASSERT_TRUE(arena_ptr_is_aligned(ptr4, 4));

    void* ptr16 = fl_arena_alloc_raw(arena, 64, 16);
    ASSERT_TRUE(arena_ptr_is_aligned(ptr16, 16));

    void* ptr64 = fl_arena_alloc_raw(arena, 64, 64);
    ASSERT_TRUE(arena_ptr_is_aligned(ptr64, 64));

    fl_arena_destroy(arena);
}

UTEST(arena, alloc_array) {
    FlArena* arena = arena_new(.reserved_size = GB(2));

    u32* array = arena_alloc_array(arena, u32, 100);
    ASSERT_NE(array, nullptr);
    ASSERT_TRUE(arena_ptr_is_aligned(array, _Alignof(u32)));

    for (u64 i = 0; i < 100; i++) {
        array[i] = (u32)(i * 2);
    }

    for (u64 i = 0; i < 100; i++) {
        ASSERT_EQ(array[i], (u32)(i * 2));
    }

    fl_arena_destroy(arena);
}

// A wrapped count * sizeof(type) would reserve a fraction of the bytes the caller goes on to write
// count elements into. The saturated size reaches the allocator's fatal size-overflow path instead,
// which exits the process, so this case checks the size the macros compute and allocates nothing.
UTEST(arena, array_size_saturates_instead_of_wrapping) {
    ASSERT_EQ(arena_array_bytes(0, sizeof(u32)), (u64)0);
    ASSERT_EQ(arena_array_bytes(100, sizeof(u32)), (u64)100 * sizeof(u32));
    ASSERT_EQ(arena_array_bytes(UINT64_MAX, 1), (u64)UINT64_MAX);

    const u64 largest_representable = UINT64_MAX / sizeof(u64);
    ASSERT_EQ(arena_array_bytes(largest_representable, sizeof(u64)), largest_representable * sizeof(u64));
    ASSERT_EQ(arena_array_bytes(largest_representable + 1, sizeof(u64)), (u64)UINT64_MAX);
    ASSERT_EQ(arena_array_bytes(UINT64_MAX, sizeof(u64)), (u64)UINT64_MAX);
}

// The size goes through a function call, so a count with a side effect runs once. A ternary in the
// macro would run it twice.
UTEST(arena, array_macros_evaluate_count_once) {
    FlArena* arena = arena_new(.reserved_size = MB(1));

    u64 evaluations = 0;
    u64* array = arena_alloc_array(arena, u64, (evaluations++, 4));
    ASSERT_NE(array, nullptr);
    ASSERT_EQ(evaluations, (u64)1);

    fl_arena_destroy(arena);
}

UTEST(arena, typed_allocation_macros) {
    FlArena* arena = arena_new(.reserved_size = GB(2));

    u64* single = arena_alloc(arena, u64);
    ASSERT_NE(single, nullptr);
    ASSERT_TRUE(arena_ptr_is_aligned(single, _Alignof(u64)));

    *single = 0xDEADBEEFCAFEBABE;
    ASSERT_EQ(*single, 0xDEADBEEFCAFEBABE);

    f32* floats = arena_alloc_array(arena, f32, 50);
    ASSERT_NE(floats, nullptr);
    ASSERT_TRUE(arena_ptr_is_aligned(floats, _Alignof(f32)));

    for (u64 i = 0; i < 50; i++) {
        floats[i] = (f32)i * 1.5f;
    }

    for (u64 i = 0; i < 50; i++) {
        ASSERT_NEAR(floats[i], (f32)i * 1.5f, 1e-6f);
    }

    fl_arena_destroy(arena);
}

UTEST(arena, typed_rewind_stops_at_rewind_floor) {
    FlArena* arena = arena_new(.reserved_size = GB(2));

    arena_typed(u64) values;
    arena_typed_init(&values, arena);

    u64* header = arena_typed_alloc(&values);
    *header = 0xDEADBEEFCAFEBABE;

    // Pin the floor above the typed arena's start, the way arena_mt_new_ protects its wrapper.
    arena_pin_rewind_floor(arena);
    void* floor = fl_arena_current_pos(arena);

    u64* scratch = arena_typed_alloc(&values);
    *scratch = 1;

    arena_typed_rewind(&values);

    ASSERT_TRUE(fl_arena_current_pos(arena) == floor);
    ASSERT_EQ(*header, 0xDEADBEEFCAFEBABE);

    fl_arena_destroy(arena);
}

UTEST(arena, typed_rewind_releases_elements) {
    FlArena* arena = arena_new(.reserved_size = GB(2));

    arena_typed(u32) values;
    arena_typed_init(&values, arena);

    for (u32 i = 0; i < 16; i++) {
        *arena_typed_alloc(&values) = i;
    }
    ASSERT_EQ(arena_typed_count(&values), 16u);

    arena_typed_rewind(&values);
    ASSERT_EQ(arena_typed_count(&values), 0u);

    fl_arena_destroy(arena);
}

UTEST(arena, multiple_allocations) {
    FlArena* arena = arena_new(.reserved_size = GB(2));

    void* ptrs[10];

    for (int i = 0; i < 10; i++) {
        ptrs[i] = fl_arena_alloc_raw(arena, 256, 8);
        ASSERT_NE(ptrs[i], nullptr);

        fill_memory_pattern(ptrs[i], 256, (u8)(i + 1));
    }

    for (int i = 0; i < 10; i++) {
        ASSERT_TRUE(check_memory_pattern(ptrs[i], 256, (u8)(i + 1)));
    }

    fl_arena_destroy(arena);
}

UTEST(arena, rewind) {
    FlArena* arena = arena_new(.reserved_size = GB(2));

    void* ptr1 = fl_arena_alloc_raw(arena, 1024, 8);
    ASSERT_NE(ptr1, nullptr);
    fill_memory_pattern(ptr1, 1024, 0xCC);

    void* ptr2 = fl_arena_alloc_raw(arena, 512, 8);
    ASSERT_NE(ptr2, nullptr);
    fill_memory_pattern(ptr2, 512, 0xDD);

    fl_arena_rewind(arena);

    void* ptr3 = fl_arena_alloc_raw(arena, 2048, 8);
    ASSERT_NE(ptr3, nullptr);

    // In debug mode ptr3 may differ from ptr1 due to memory protection swapping
    fill_memory_pattern(ptr3, 2048, 0xEE);
    ASSERT_TRUE(check_memory_pattern(ptr3, 2048, 0xEE));

    fl_arena_destroy(arena);
}

UTEST(arena, large_allocation) {
    FlArena* arena = arena_new(.reserved_size = GB(2));

    void* large_ptr = fl_arena_alloc_raw(arena, MB(8), 64);
    ASSERT_NE(large_ptr, nullptr);
    ASSERT_TRUE(arena_ptr_is_aligned(large_ptr, 64));

    u8* bytes = (u8*)large_ptr;
    bytes[0] = 0xAA;
    bytes[MB(4)] = 0xBB;
    bytes[MB(8) - 1] = 0xCC;

    ASSERT_EQ(bytes[0], 0xAA);
    ASSERT_EQ(bytes[MB(4)], 0xBB);
    ASSERT_EQ(bytes[MB(8) - 1], 0xCC);

    fl_arena_destroy(arena);
}

UTEST(arena, many_small_allocations) {
    FlArena* arena = arena_new(.reserved_size = GB(2));

    const int num_allocs = 1000;
    // MSVC has no VLAs, so this is heap allocated.
    void** ptrs = (void**)malloc(num_allocs * sizeof(void*));
    ASSERT_NE(ptrs, nullptr);

    for (int i = 0; i < num_allocs; i++) {
        ptrs[i] = fl_arena_alloc_raw(arena, 64, 8);
        ASSERT_NE(ptrs[i], nullptr);

        *(u32*)ptrs[i] = (u32)i;
    }

    for (int i = 0; i < num_allocs; i++) {
        ASSERT_EQ(*(u32*)ptrs[i], (u32)i);
    }

    free(ptrs);
    fl_arena_destroy(arena);
}

UTEST(arena, stress_alloc_rewind_cycle) {
    FlArena* arena = arena_new(.reserved_size = GB(2));

    for (int cycle = 0; cycle < 100; cycle++) {
        void* ptr1 = fl_arena_alloc_raw(arena, 1024, 8);
        ASSERT_NE(ptr1, nullptr);

        void* ptr2 = fl_arena_alloc_raw(arena, 2048, 16);
        ASSERT_NE(ptr2, nullptr);

        void* ptr3 = fl_arena_alloc_raw(arena, 512, 32);
        ASSERT_NE(ptr3, nullptr);

        fill_memory_pattern(ptr1, 1024, 0x11);
        fill_memory_pattern(ptr2, 2048, 0x22);
        fill_memory_pattern(ptr3, 512, 0x33);

        ASSERT_TRUE(check_memory_pattern(ptr1, 1024, 0x11));
        ASSERT_TRUE(check_memory_pattern(ptr2, 2048, 0x22));
        ASSERT_TRUE(check_memory_pattern(ptr3, 512, 0x33));

        fl_arena_rewind(arena);
    }

    fl_arena_destroy(arena);
}

UTEST(arena, mixed_size_allocations) {
    FlArena* arena = arena_new(.reserved_size = GB(2));

    u8* small_value = (u8*)fl_arena_alloc_raw(arena, 1, 1);
    *small_value = 0xAA;

    u16* medium = (u16*)fl_arena_alloc_raw(arena, sizeof(u16), _Alignof(u16));
    *medium = 0xBBCC;

    u64* large = (u64*)fl_arena_alloc_raw(arena, sizeof(u64), _Alignof(u64));
    *large = 0xDDEEFF0011223344;

    void* misaligned = fl_arena_alloc_raw(arena, 13, 1);
    fill_memory_pattern(misaligned, 13, 0x55);

    ASSERT_EQ(*small_value, 0xAA);
    ASSERT_EQ(*medium, 0xBBCC);
    ASSERT_EQ(*large, 0xDDEEFF0011223344);
    ASSERT_TRUE(check_memory_pattern(misaligned, 13, 0x55));

    fl_arena_destroy(arena);
}

UTEST(arena, compacting) {
    FlArena* arena = arena_new(.reserved_size = GB(2));

    u64 initial_pos = arena->pos;

    const u64 max_size = 100;
    int* array = arena_alloc_array(arena, int, max_size);
    ASSERT_NE(array, nullptr);

    u64 pos_after_alloc = arena->pos;
    ASSERT_EQ(pos_after_alloc - initial_pos, max_size * sizeof(int));

    const u64 actual_count = 30;
    for (u64 i = 0; i < actual_count; i++) {
        array[i] = (int)(i * 10);
    }

    const u64 unused_count = max_size - actual_count;
    arena_compact(arena, int, unused_count);

    u64 pos_after_compact = arena->pos;
    ASSERT_EQ(pos_after_compact - initial_pos, actual_count * sizeof(int));

    for (u64 i = 0; i < actual_count; i++) {
        ASSERT_EQ(array[i], (int)(i * 10));
    }

    double* next_alloc = arena_alloc(arena, double);
    ASSERT_NE(next_alloc, nullptr);
    *next_alloc = 3.14159;
    ASSERT_EQ(*next_alloc, 3.14159);

    fl_arena_destroy(arena);
}

UTEST(arena, zero_size_allocation) {
    FlArena* arena = arena_new(.reserved_size = GB(2));

    void* ptr = fl_arena_alloc_raw(arena, 0, 8);
    ASSERT_NE(ptr, nullptr);

    fl_arena_destroy(arena);
}

UTEST(arena, alignment_edge_cases) {
    FlArena* arena = arena_new(.reserved_size = GB(2));

    void* ptr1 = fl_arena_alloc_raw(arena, 1, 1);
    ASSERT_TRUE(arena_ptr_is_aligned(ptr1, 1));

    void* ptr2 = fl_arena_alloc_raw(arena, 64, 256);
    ASSERT_TRUE(arena_ptr_is_aligned(ptr2, 256));

    fl_arena_destroy(arena);
}

UTEST(arena, page_boundary_allocations) {
    FlArena* arena = arena_new(.reserved_size = GB(2));

    void* ptr1 = fl_arena_alloc_raw(arena, KB(4), 8);
    ASSERT_NE(ptr1, nullptr);

    void* ptr2 = fl_arena_alloc_raw(arena, KB(4), 8);
    ASSERT_NE(ptr2, nullptr);

    fill_memory_pattern(ptr1, KB(4), 0xAA);
    fill_memory_pattern(ptr2, KB(4), 0xBB);

    ASSERT_TRUE(check_memory_pattern(ptr1, KB(4), 0xAA));
    ASSERT_TRUE(check_memory_pattern(ptr2, KB(4), 0xBB));

    fl_arena_destroy(arena);
}

UTEST(arena, memory_size_macros) {
    FlArena* arena1 = arena_new(.reserved_size = GB(2));
    fl_arena_destroy(arena1);

    FlArena* arena2 = arena_new(.reserved_size = GB(2));

    void* ptr = fl_arena_alloc_raw(arena2, KB(512), 8);
    ASSERT_NE(ptr, nullptr);

    fl_arena_destroy(arena2);
}

// Thread safety

#include <core/os/os.h>
typedef struct ThreadTestData {
    FlArenaMt* arena_mt;
    int thread_id;
    int num_allocations;
    _Atomic u32 errors;
} ThreadTestData;

static void* thread_alloc_test(void* arg) {
    ThreadTestData* data = (ThreadTestData*)arg;
    FlArenaMt* arena_mt = data->arena_mt;

    for (int i = 0; i < data->num_allocations; i++) {
        size_t size = 256 + (i % 512);
        u8 pattern = (u8)((data->thread_id << 4) | (i & 0xF));

        void* ptr = arena_mt_alloc_raw(arena_mt, size, 8);
        if (!ptr) {
            atomic_fetch_add(&data->errors, 1);
            continue;
        }

        fill_memory_pattern(ptr, size, pattern);

        if (!check_memory_pattern(ptr, size, pattern)) {
            atomic_fetch_add(&data->errors, 1);
        }
    }

    return nullptr;
}

static bool markers_match(const u8* bytes, const size_t* markers, u8 pattern) {
    for (int m = 0; m < 3; m++) {
        if (bytes[markers[m]] != pattern) {
            return false;
        }
    }
    return true;
}

static void* thread_large_alloc_test(void* arg) {
    ThreadTestData* data = (ThreadTestData*)arg;
    FlArenaMt* arena_mt = data->arena_mt;
    const int large_allocation_size = MB(2);

    for (int i = 0; i < data->num_allocations; i++) {
        void* ptr = arena_mt_alloc_raw(arena_mt, large_allocation_size, 64);
        if (!ptr) {
            atomic_fetch_add(&data->errors, 1);
            continue;
        }

        u8* bytes = (u8*)ptr;
        u8 pattern = (u8)(data->thread_id + i);
        const size_t markers[3] = { 0, large_allocation_size / 2, large_allocation_size - 1 };
        for (int m = 0; m < 3; m++) {
            bytes[markers[m]] = pattern;
        }

        if (!markers_match(bytes, markers, pattern)) {
            atomic_fetch_add(&data->errors, 1);
        }
    }

    return nullptr;
}

static void run_thread_test_data(int* utest_result, void* (*thread_fn)(void*), int num_threads, int num_allocations,
                                 int* total_errors) {
    FlArenaMt* arena_mt = arena_mt_new();

    // MSVC has no VLAs, so this is heap allocated.
    Thread* threads = (Thread*)malloc(num_threads * sizeof(Thread));
    ASSERT_NE(threads, nullptr);
    ThreadTestData* thread_data = (ThreadTestData*)malloc(num_threads * sizeof(ThreadTestData));
    ASSERT_NE(thread_data, nullptr);

    for (int i = 0; i < num_threads; i++) {
        thread_data[i].arena_mt = arena_mt;
        thread_data[i].thread_id = i;
        thread_data[i].num_allocations = num_allocations;
        atomic_store(&thread_data[i].errors, 0);
    }

    for (int i = 0; i < num_threads; i++) {
        os_thread_create(&threads[i], thread_fn, &thread_data[i]);
    }

    for (int i = 0; i < num_threads; i++) {
        os_thread_join(&threads[i]);
    }

    *total_errors = 0;
    for (int i = 0; i < num_threads; i++) {
        *total_errors += atomic_load(&thread_data[i].errors);
    }

    free(threads);
    free(thread_data);
    arena_mt_destroy(arena_mt);
}

UTEST(arena, thread_safe_allocation) {
    int total_errors = -1;
    run_thread_test_data(utest_result, thread_alloc_test, 8, 100, &total_errors);

    ASSERT_EQ(total_errors, 0);
}

UTEST(arena, arena_mt_growth) {
    int total_errors = -1;
    run_thread_test_data(utest_result, thread_large_alloc_test, 4, 5, &total_errors);

    ASSERT_EQ(total_errors, 0);
}

// High contention on the lock-free allocation path

typedef struct HighContentionTestData {
    FlArenaMt* arena_mt;
    int thread_id;
    int num_allocations;
    int allocation_size;
    _Atomic u32 errors;
    _Atomic u32 allocation_count;
    _Atomic u32 completion_count;
} HighContentionTestData;

static void* high_contention_alloc_test(void* arg) {
    HighContentionTestData* data = (HighContentionTestData*)arg;
    FlArenaMt* arena_mt = data->arena_mt;

    for (int i = 0; i < data->num_allocations; i++) {
        // Variable sizes to increase contention
        size_t size = data->allocation_size + (i % 128);
        u8 pattern = (u8)((data->thread_id << 4) | (i & 0xF));

        void* ptr = arena_mt_alloc_raw(arena_mt, size, 8);
        if (!ptr) {
            atomic_fetch_add(&data->errors, 1);
            continue;
        }

        // Count the allocations only; storing the pointers would race.
        atomic_fetch_add(&data->allocation_count, 1);

        fill_memory_pattern(ptr, size, pattern);

        if (!check_memory_pattern(ptr, size, pattern)) {
            atomic_fetch_add(&data->errors, 1);
        }

        // A short spin widens the race window.
        for (volatile int j = 0; j < 10; j++)
            ;
    }

    atomic_fetch_add(&data->completion_count, 1);
    return nullptr;
}

static void* rapid_small_alloc_test(void* arg) {
    HighContentionTestData* data = (HighContentionTestData*)arg;
    FlArenaMt* arena_mt = data->arena_mt;

    // Small back-to-back allocations maximize CAS contention.
    for (int i = 0; i < data->num_allocations; i++) {
        size_t size = 8 + (i % 32);
        void* ptr = arena_mt_alloc_raw(arena_mt, size, 4);

        if (!ptr) {
            atomic_fetch_add(&data->errors, 1);
            continue;
        }

        *(u32*)ptr = (u32)((data->thread_id << 16) | i);

        if (*(u32*)ptr != (u32)((data->thread_id << 16) | i)) {
            atomic_fetch_add(&data->errors, 1);
        }

        atomic_fetch_add(&data->allocation_count, 1);
    }

    atomic_fetch_add(&data->completion_count, 1);
    return nullptr;
}

static size_t mixed_allocation_size(int i) {
    switch (i % 3) {
        case 0:
            return 8 + (i % 64);
        case 1:
            return 1024 + (i % 2048);
        default:
            return KB(64) + (i % KB(32));
    }
}

static void* mixed_size_contention_test(void* arg) {
    HighContentionTestData* data = (HighContentionTestData*)arg;
    FlArenaMt* arena_mt = data->arena_mt;

    for (int i = 0; i < data->num_allocations; i++) {
        size_t size = mixed_allocation_size(i);

        void* ptr = arena_mt_alloc_raw(arena_mt, size, 16);
        if (!ptr) {
            atomic_fetch_add(&data->errors, 1);
            continue;
        }

        u8* bytes = (u8*)ptr;
        u8 pattern = (u8)(data->thread_id + i);

        bytes[0] = pattern;
        if (size > 64)
            bytes[64] = pattern;
        if (size > 1024)
            bytes[1024] = pattern;
        bytes[size - 1] = pattern;

        if (bytes[0] != pattern || bytes[size - 1] != pattern) {
            atomic_fetch_add(&data->errors, 1);
        }

        atomic_fetch_add(&data->allocation_count, 1);
    }

    atomic_fetch_add(&data->completion_count, 1);
    return nullptr;
}

typedef struct ContentionConfig {
    void* (*thread_fn)(void*);
    int num_threads;
    int allocations_per_thread;
    int allocation_size;
} ContentionConfig;

typedef struct ContentionTotals {
    int errors;
    int allocations;
    int completions;
} ContentionTotals;

static ContentionTotals contention_totals(const HighContentionTestData* thread_data, int num_threads) {
    ContentionTotals totals = { 0 };
    for (int i = 0; i < num_threads; i++) {
        totals.errors += atomic_load(&thread_data[i].errors);
        totals.allocations += atomic_load(&thread_data[i].allocation_count);
        totals.completions += atomic_load(&thread_data[i].completion_count);
    }
    return totals;
}

static void run_contention(int* utest_result, const ContentionConfig* config, ContentionTotals* totals) {
    FlArenaMt* arena_mt = arena_mt_new();
    const int num_threads = config->num_threads;

    // MSVC has no VLAs, so this is heap allocated.
    Thread* threads = (Thread*)malloc(num_threads * sizeof(Thread));
    ASSERT_NE(threads, nullptr);
    HighContentionTestData* thread_data
        = (HighContentionTestData*)calloc((size_t)num_threads, sizeof(HighContentionTestData));
    ASSERT_NE(thread_data, nullptr);

    for (int i = 0; i < num_threads; i++) {
        thread_data[i].arena_mt = arena_mt;
        thread_data[i].thread_id = i;
        thread_data[i].num_allocations = config->allocations_per_thread;
        thread_data[i].allocation_size = config->allocation_size;
        atomic_store(&thread_data[i].errors, 0);
        atomic_store(&thread_data[i].allocation_count, 0);
        atomic_store(&thread_data[i].completion_count, 0);
    }

    for (int i = 0; i < num_threads; i++) {
        os_thread_create(&threads[i], config->thread_fn, &thread_data[i]);
    }

    for (int i = 0; i < num_threads; i++) {
        os_thread_join(&threads[i]);
    }

    *totals = contention_totals(thread_data, num_threads);

    free(threads);
    free(thread_data);
    arena_mt_destroy(arena_mt);
}

UTEST(arena, high_contention_lock_free) {
    const ContentionConfig config = { high_contention_alloc_test, 32, 1000, 256 };
    ContentionTotals totals = { -1, -1, -1 };
    run_contention(utest_result, &config, &totals);

    ASSERT_EQ(totals.errors, 0);
    ASSERT_EQ(totals.completions, config.num_threads);
    ASSERT_GE(totals.allocations, config.num_threads * config.allocations_per_thread * 0.95); // Allow for some variance
}

UTEST(arena, rapid_small_allocations) {
    const ContentionConfig config = { rapid_small_alloc_test, 16, 5000, 0 };
    ContentionTotals totals = { -1, -1, -1 };
    run_contention(utest_result, &config, &totals);

    ASSERT_EQ(totals.errors, 0);
    ASSERT_EQ(totals.allocations, config.num_threads * config.allocations_per_thread);
}

UTEST(arena, mixed_size_high_contention) {
    const ContentionConfig config = { mixed_size_contention_test, 24, 500, 0 };
    ContentionTotals totals = { -1, -1, -1 };
    run_contention(utest_result, &config, &totals);

    ASSERT_EQ(totals.errors, 0);
    ASSERT_EQ(totals.allocations, config.num_threads * config.allocations_per_thread);
}

UTEST(arena, stress_lock_free_rounds) {
    const int num_rounds = 50;

    for (int round = 0; round < num_rounds; round++) {
        const ContentionConfig config = { high_contention_alloc_test, 16, 100, 128 + (round % 256) };
        ContentionTotals totals = { -1, -1, -1 };
        run_contention(utest_result, &config, &totals);

        if (totals.errors != 0) {
            ASSERT_EQ(totals.errors, 0);
        }
    }
}

UTEST(arena, st_alloc_and_align_commit_across_pages) {
    FlArena* arena = arena_new(.reserved_size = MB(1));

    void* p1 = fl_arena_alloc_raw_st(arena, KB(16), 8);
    ASSERT_NE(p1, nullptr);
    fill_memory_pattern(p1, KB(16), 0x5A);

    fl_arena_align(arena, KB(64));
    void* p2 = fl_arena_alloc_raw_st(arena, KB(8), 16);
    ASSERT_EQ(((uintptr_t)p2 - (uintptr_t)arena->ptr) % KB(64), (uintptr_t)0);
    fill_memory_pattern(p2, KB(8), 0xA5);

    ASSERT_TRUE(check_memory_pattern(p1, KB(16), 0x5A));
    ASSERT_TRUE(check_memory_pattern(p2, KB(8), 0xA5));

    fl_arena_destroy(arena);
}

#if defined(__linux__)
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>

typedef enum ArenaOomCase {
    ArenaOomCase_RawNearMaxWrap,
    ArenaOomCase_StNearMaxWrap,
    ArenaOomCase_RawExceedsReserved,
    ArenaOomCase_AlignExceedsReserved,
} ArenaOomCase;

static void arena_oom_run_child(ArenaOomCase which, int write_fd) {
    setrlimit(RLIMIT_CORE, &(struct rlimit) { .rlim_cur = 0, .rlim_max = 0 });
    dup2(write_fd, STDOUT_FILENO);
    dup2(write_fd, STDERR_FILENO);
    close(write_fd);
    FlArena* arena = arena_new(.reserved_size = KB(64));
    if (which == ArenaOomCase_RawNearMaxWrap) {
        (void)fl_arena_alloc_raw(arena, UINT64_MAX - 1024, 8);
    } else if (which == ArenaOomCase_StNearMaxWrap) {
        (void)fl_arena_alloc_raw_st(arena, UINT64_MAX - 1024, 8);
    } else if (which == ArenaOomCase_RawExceedsReserved) {
        (void)fl_arena_alloc_raw(arena, KB(64), 8);
    } else {
        fl_arena_align(arena, KB(128));
    }
    _exit(0);
}

static void arena_oom_read_pipe(int read_fd, char* buf, size_t cap) {
    size_t total = 0;
    while (total + 1 < cap) {
        ssize_t n = read(read_fd, buf + total, cap - 1 - total);
        if (n <= 0) {
            break;
        }
        total += (size_t)n;
    }
    buf[total] = '\0';
}

static bool arena_oom_case_terminates(ArenaOomCase which) {
    int pipe_fds[2];
    if (pipe(pipe_fds) != 0) {
        return false;
    }
    fflush(nullptr);
    pid_t pid = fork();
    if (pid == 0) {
        close(pipe_fds[0]);
        arena_oom_run_child(which, pipe_fds[1]);
    }
    close(pipe_fds[1]);
    char output[512];
    arena_oom_read_pipe(pipe_fds[0], output, sizeof(output));
    close(pipe_fds[0]);
    int status = 0;
    if (waitpid(pid, &status, 0) != pid) {
        return false;
    }
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 1) {
        return false;
    }
    return strstr(output, "Out of reserved memory in arena") != nullptr;
}

UTEST(arena, rejects_sizes_exceeding_reserved_without_wrap) {
    ASSERT_TRUE(arena_oom_case_terminates(ArenaOomCase_RawNearMaxWrap));
    ASSERT_TRUE(arena_oom_case_terminates(ArenaOomCase_StNearMaxWrap));
    ASSERT_TRUE(arena_oom_case_terminates(ArenaOomCase_RawExceedsReserved));
    ASSERT_TRUE(arena_oom_case_terminates(ArenaOomCase_AlignExceedsReserved));
}
#endif
