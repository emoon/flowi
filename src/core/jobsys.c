#include "core.h"
#include "assert.h"
#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>

#include "jobsys.h"
#include "mcmpq.h"

#include "arena.h"
#include "log.h"
#include "os/os.h"
#include "pool_allocator.h"

#define JOB_DEP_HEAD_EMPTY 0xFFFFFFFFU
#define JOB_DEP_HEAD_CLOSED 0xFFFFFFFEU

_Static_assert(sizeof(FlJobHandle) == SLOT, "work queue slot must hold a FlJobHandle");

enum JobStatus {
    JOB_STATUS_NOT_STARTED = 0,
    JOB_STATUS_CLAIMED = 1,
    JOB_STATUS_COMPLETED = 2,
    JOB_STATUS_WAITING_FOR_DEPENDENCY = 3,
};

typedef struct JobInfo {
    CACHE_ALIGNED _Atomic(FlJobsFunc) function;
    CACHE_ALIGNED _Atomic(void*) user_data;
    // Packed (JobStatus << 32) | generation.
    CACHE_ALIGNED _Atomic u64 status_gen;
    // Packed (head_index << 32) | generation. head_index is an index into start_jobs,
    // JOB_DEP_HEAD_EMPTY when open and empty, or JOB_DEP_HEAD_CLOSED once promotion has started.
    CACHE_ALIGNED _Atomic u64 dependents_head;
    // Packed (JobPriority << 32) | generation.
    CACHE_ALIGNED _Atomic u64 priority_gen;
    struct JobInfo* next_dependent;
    struct JobInfo* next; // Free list pointer
} JobInfo;

struct WorkerData;

static void execute_job(Jobs* self, JobInfo* work_job, FlJobsWorkerInfo* worker_info, bool nested);

typedef struct {
    u8 data[1024];
} JobContext;

typedef struct Jobs {
    CACHE_ALIGNED _Atomic u32 shutdown;
    FlArena* arena;
    queue_t work_queues[JOB_PRIORITY_COUNT]; // Lock-free queues per priority level (Low, Normal, High)
    JobInfo* first_free_entity;              // Free job objects, guarded by free_list_mutex
    Mutex free_list_mutex;                   // Guards first_free_entity and job arena growth. Contended by producers
                                             // acquiring slots and workers recycling completed slots via job_recycle.
    Thread* threads;
    bool* threads_created; // Per-slot creation success; failed slots must never be joined
    JobInfo* start_jobs;
    struct WorkerData* thread_info;
    _Atomic u64 total_jobs_allocated; // Incremented under free_list_mutex when allocating new slots
    int num_threads;
    FlArena* context_arena;
    pool(JobContext) context_pool;
    Mutex context_mutex;
    void* context_pool_start;
    void* context_pool_end;
    Mutex idle_mutex; // Protects idle state transitions
    CondVar work_available;
    _Atomic u32 idle_workers;
} Jobs;

_Atomic(Jobs*) g_global_job_system = nullptr;

thread_local static bool s_is_main_thread = true;

// Thread-local pointer to current worker info (nullptr on main thread, valid on worker threads)
thread_local static FlJobsWorkerInfo* s_current_worker_info = nullptr;

void jobs_context_free(void* context) {
    if (!context)
        return;

    Jobs* self = g_global_job_system;
    FL_VALIDATE(self != nullptr);

    if (context >= self->context_pool_start && context < self->context_pool_end) {
        mutex_lock(&self->context_mutex);
        pool_free(&self->context_pool, (JobContext*)context);
        mutex_unlock(&self->context_mutex);
    }
    // A pointer from outside the pool is ignored.
}

static u64 pack_u32_pair(u32 hi, u32 lo) {
    return ((u64)hi << 32) | (u64)lo;
}

static u32 unpack_hi(u64 packed) {
    return (u32)(packed >> 32);
}

static u32 unpack_lo(u64 packed) {
    return (u32)(packed & 0xFFFFFFFFULL);
}

static FlJobHandle job_handle_of(const Jobs* self, JobInfo* job) {
    u32 job_index = (u32)(job - self->start_jobs);
    u32 generation = unpack_lo(atomic_load_explicit(&job->status_gen, memory_order_relaxed));
    return pack_u32_pair(job_index, generation);
}

static bool job_claim(JobInfo* job, u32 expected_gen) {
    u64 expected = pack_u32_pair(JOB_STATUS_NOT_STARTED, expected_gen);
    u64 desired = pack_u32_pair(JOB_STATUS_CLAIMED, expected_gen);
    return atomic_compare_exchange_strong(&job->status_gen, &expected, desired);
}

// An out-of-range priority (including FlJobPriority_Invalid) runs as High. Applied before the priority is stored so
// the stored value always names the queue the job sits in.
static JobPriority clamp_priority(JobPriority priority) {
    return (u32)priority >= JOB_PRIORITY_COUNT ? JobPriority_High : priority;
}

static void schedule_job_with_priority(Jobs* self, FlJobHandle handle, JobPriority priority) {
    u32 queue = (u32)priority;

    if (!try_enqueue(&self->work_queues[queue], &handle)) {
        // The queue is saturated and a worker must not block on a slot: with every worker stuck
        // promoting dependents into full queues, nothing is left to drain them. Claim the job with the
        // same generation-checked CAS a dequeuing worker uses and run it inline. This recurses one
        // stack frame per chained dependent while saturation persists.
        if (s_current_worker_info != nullptr) {
            JobInfo* job = &self->start_jobs[unpack_hi(handle)];
            if (job_claim(job, unpack_lo(handle))) {
                execute_job(self, job, s_current_worker_info, true);
            }
            // A failed CAS means another thread already owns or recycled the job.
            return;
        }
        // Non-worker producer (main thread, a subsystem's own threads): apply backpressure until a slot frees.
        // Workers never block on a full queue, so the queue keeps draining while queued jobs terminate.
        while (!try_enqueue(&self->work_queues[queue], &handle)) {
            fl_os_sleep_us(50);
        }
    }

    // Reading idle_workers unlocked is safe against the going-idle path: wait_for_work increments it
    // before its final queue re-check, so a re-check that misses this enqueue is observed here and
    // signalled under idle_mutex below.
    if (atomic_load(&self->idle_workers) > 0) {
        mutex_lock(&self->idle_mutex);
        condvar_signal(&self->work_available);
        mutex_unlock(&self->idle_mutex);
    }
}

static void promote_dependent_jobs(Jobs* self, JobInfo* completed_job) {
    u32 gen = unpack_lo(atomic_load_explicit(&completed_job->status_gen, memory_order_relaxed));
    u64 closed = pack_u32_pair(JOB_DEP_HEAD_CLOSED, gen);

    // Atomically close the list and take exclusive ownership of all registered dependents.
    u64 old = atomic_exchange_explicit(&completed_job->dependents_head, closed, memory_order_acq_rel);
    u32 head_idx = unpack_hi(old);
    if (head_idx == JOB_DEP_HEAD_EMPTY || head_idx == JOB_DEP_HEAD_CLOSED) {
        return;
    }

    JobInfo* dependent = &self->start_jobs[head_idx];
    while (dependent != nullptr) {
        JobInfo* next = dependent->next_dependent;
        FlJobHandle dep_handle = job_handle_of(self, dependent);
        u32 dep_gen = unpack_lo(dep_handle);
        atomic_store(&dependent->status_gen, pack_u32_pair(JOB_STATUS_NOT_STARTED, dep_gen));
        u64 pg = atomic_load(&dependent->priority_gen);
        if (unpack_lo(pg) == dep_gen) {
            schedule_job_with_priority(self, dep_handle, (JobPriority)unpack_hi(pg));
        }
        dependent = next;
    }
}

static void job_recycle(Jobs* self, JobInfo* job) {
    u32 gen = unpack_lo(atomic_load_explicit(&job->status_gen, memory_order_relaxed));
    mutex_lock(&self->free_list_mutex);
    if (gen < UINT32_MAX) {
        job->next = self->first_free_entity;
        self->first_free_entity = job;
    }
    atomic_store_explicit(&job->status_gen, pack_u32_pair(JOB_STATUS_COMPLETED, gen), memory_order_release);
    mutex_unlock(&self->free_list_mutex);
}

// Dequeues from the priority queues, High first. An entry whose slot generation or current priority no
// longer matches its queue is skipped.
static bool try_dequeue_prioritized(Jobs* self, JobInfo** out_job) {
    for (int p = JOB_PRIORITY_COUNT - 1; p >= 0; p--) {
        FlJobHandle handle = 0;
        while (try_dequeue(&self->work_queues[p], &handle)) {
            JobInfo* job = &self->start_jobs[unpack_hi(handle)];
            u32 expected_gen = unpack_lo(handle);
            u64 pg = atomic_load(&job->priority_gen);
            if (pg != pack_u32_pair((u32)p, expected_gen)) {
                continue;
            }

            if (job_claim(job, expected_gen)) {
                *out_job = job;
                return true;
            }
        }
    }
    return false;
}

static void execute_job(Jobs* self, JobInfo* work_job, FlJobsWorkerInfo* worker_info, bool nested) {
    FlJobsFunc func = atomic_load(&work_job->function);
    void* user_data = atomic_load(&work_job->user_data);
    FlTempArena scratch_scope = fl_arena_temp_begin(worker_info->scratch);
    func(user_data, *worker_info);

    jobs_context_free(user_data);
    // A nested run is inline on a worker whose outer job is still on the stack holding its own scratch
    // allocations, so it may only give back what it took. fl_arena_rewind would take the whole arena: it drops
    // to the rewind floor, poisons everything above it and releases the pages.
    if (nested) {
        fl_arena_temp_end(scratch_scope);
    } else {
        fl_arena_rewind(worker_info->scratch);
    }
    // Close and drain dependents while status is still CLAIMED, then return the slot and publish COMPLETED.
    promote_dependent_jobs(self, work_job);
    job_recycle(self, work_job);
}

static void wait_for_work(Jobs* self, FlJobsWorkerInfo* worker_info) {
    mutex_lock(&self->idle_mutex);

    // Register as idle before re-checking the queues, all under idle_mutex. A producer enqueuing after
    // the re-check then observes this increment (the relevant atomics, including the seq_cst queue in
    // mcmpq.h, share one total order) and signals under idle_mutex instead of skipping. Counting a
    // worker idle while it is still re-checking is harmless: the re-check below claims any queued job.
    atomic_fetch_add(&self->idle_workers, 1);

    JobInfo* work_job = nullptr;
    if (try_dequeue_prioritized(self, &work_job)) {
        atomic_fetch_sub(&self->idle_workers, 1);
        mutex_unlock(&self->idle_mutex);
        execute_job(self, work_job, worker_info, false);
        return;
    }

    // Check shutdown flag while holding mutex to prevent race condition
    // between shutdown signal and going to sleep
    if (atomic_load(&self->shutdown)) {
        atomic_fetch_sub(&self->idle_workers, 1);
        mutex_unlock(&self->idle_mutex);
        return;
    }

    condvar_wait(&self->work_available, &self->idle_mutex);
    atomic_fetch_sub(&self->idle_workers, 1);

    mutex_unlock(&self->idle_mutex);
}

typedef struct WorkerData {
    Jobs* jobs;
    int index;
} WorkerData;

static void* worker_thread(void* arg) {
    WorkerData* worker_info = arg;
    Jobs* self = worker_info->jobs;

    char thread_name[16];
    snprintf(thread_name, sizeof(thread_name), "job-worker-%d", worker_info->index);
    os_thread_set_name(thread_name);

    s_is_main_thread = false;

    arena_scratch_init();

    FlJobsWorkerInfo info = {
        .worker_index = worker_info->index,
        .scratch = arena_new(),
    };

    // Set thread-local worker info pointer for immediate execution detection
    s_current_worker_info = &info;

    while (true) {
        if (atomic_load(&self->shutdown)) {
            fl_arena_destroy(info.scratch);
            arena_scratch_destroy();
            return nullptr;
        }

        JobInfo* work_job = nullptr;
        if (try_dequeue_prioritized(self, &work_job)) {
            execute_job(self, work_job, &info, false);
        } else {
            wait_for_work(self, &info);
        }
    }

    return nullptr;
}

void fl_jobs_create(FlArena* arena, const int num_threads) {
    // One job system per process, first caller wins. A dlopen'd plugin reaches the foundation through
    // its own copy of the Rust facade, whose "is the foundation up?" flag is a static in that module,
    // so it calls in here again on a process that already has a pool.
    if (atomic_load(&g_global_job_system) != nullptr) {
        return;
    }

    Jobs* self = arena_alloc_zero(arena, Jobs);
    self->arena = arena_new();

    self->first_free_entity = nullptr;
    self->total_jobs_allocated = 0;
    mutex_init(&self->free_list_mutex);

    mutex_init(&self->idle_mutex);
    condvar_init(&self->work_available);
    atomic_store(&self->idle_workers, 0);

    self->threads = arena_alloc_array_zero(self->arena, Thread, num_threads);
    self->threads_created = arena_alloc_array_zero(self->arena, bool, num_threads);
    self->num_threads = num_threads;
    self->thread_info = arena_alloc_array(self->arena, struct WorkerData, num_threads);

    self->context_arena = arena_new();
    mutex_init(&self->context_mutex);
    pool_new(&self->context_pool, self->context_arena);

    // Pointer range used by jobs_context_free to tell pool contexts from foreign pointers
    self->context_pool_start = self->context_arena->ptr;
    self->context_pool_end = (u8*)self->context_arena->ptr + self->context_arena->reserved_size;

    // Align up the arena so we know that we start at the correct offset
    fl_arena_align(self->arena, 64);

    self->start_jobs = (JobInfo*)((u8*)self->arena->ptr + self->arena->pos);

    // Set global system before starting threads to avoid race condition
    g_global_job_system = self;

    for_count(i, num_threads) {
        self->thread_info[i].jobs = self;
        self->thread_info[i].index = i;
        bool success = os_thread_create(&self->threads[i], worker_thread, &self->thread_info[i]);
        self->threads_created[i] = success;
        if (!success) {
            log_error("Failed to create worker thread %d", i);
        }
    }
}

static JobInfo* job_acquire(Jobs* self, FlJobsFunc func, void* user_data, JobPriority priority) {
    mutex_lock(&self->free_list_mutex);
    JobInfo* job = self->first_free_entity;
    u32 gen;
    if (job != nullptr) {
        self->first_free_entity = self->first_free_entity->next;
        gen = unpack_lo(atomic_load_explicit(&job->status_gen, memory_order_relaxed)) + 1;
        atomic_store_explicit(&job->status_gen, pack_u32_pair(JOB_STATUS_COMPLETED, gen), memory_order_release);
    } else {
        job = arena_alloc_zero(self->arena, JobInfo);
        gen = 1;
        atomic_store_explicit(&job->status_gen, pack_u32_pair(JOB_STATUS_COMPLETED, gen), memory_order_release);
        atomic_fetch_add_explicit(&self->total_jobs_allocated, 1, memory_order_release);
    }
    mutex_unlock(&self->free_list_mutex);

    atomic_store_explicit(&job->function, func, memory_order_relaxed);
    atomic_store_explicit(&job->user_data, user_data, memory_order_relaxed);
    atomic_store_explicit(&job->priority_gen, pack_u32_pair((u32)priority, gen), memory_order_release);
    atomic_store_explicit(&job->dependents_head, pack_u32_pair(JOB_DEP_HEAD_EMPTY, gen), memory_order_release);
    job->next_dependent = nullptr;

    return job;
}

static JobInfo* get_job_from_handle(Jobs* self, FlJobHandle handle, u64* out_status_gen) {
    if (handle == 0 || handle == JOB_HANDLE_IMMEDIATE_COMPLETE) {
        return nullptr;
    }

    const u64 index = unpack_hi(handle);
    const u32 generation = unpack_lo(handle);

    if (index >= atomic_load_explicit(&self->total_jobs_allocated, memory_order_acquire)) {
        return nullptr;
    }

    JobInfo* job = &self->start_jobs[index];
    u64 sg = atomic_load_explicit(&job->status_gen, memory_order_acquire);
    if (unpack_lo(sg) != generation) {
        return nullptr;
    }

    if (out_status_gen) {
        *out_status_gen = sg;
    }
    return job;
}

static bool try_attach_dependent(Jobs* self, JobInfo* dep_job, u32 dep_generation, JobInfo* dependent) {
    u32 dependent_index = (u32)(dependent - self->start_jobs);
    u64 expected = atomic_load_explicit(&dep_job->dependents_head, memory_order_acquire);

    for (;;) {
        u32 head_idx = unpack_hi(expected);
        u32 head_gen = unpack_lo(expected);
        if (head_gen != dep_generation || head_idx == JOB_DEP_HEAD_CLOSED) {
            return false;
        }

        dependent->next_dependent = head_idx == JOB_DEP_HEAD_EMPTY ? nullptr : &self->start_jobs[head_idx];
        u64 desired = pack_u32_pair(dependent_index, dep_generation);
        if (atomic_compare_exchange_weak_explicit(&dep_job->dependents_head, &expected, desired, memory_order_acq_rel,
                                                  memory_order_acquire)) {
            return true;
        }
    }
}

FlJobHandle fl_jobs_add_job_with_priority(FlJobsFunc func, void* user_data, JobPriority priority) {
    Jobs* self = g_global_job_system;
    priority = clamp_priority(priority);

    FL_VALIDATE_RET(self != nullptr, 0);
    FL_VALIDATE_RET(func != nullptr, 0);

    // fl_arena_temp_begin/end, not fl_arena_rewind: the caller may hold allocations made on info.scratch
    // before this job was scheduled.
    if (!fl_jobs_is_main_thread() && s_current_worker_info) {
        FlTempArena temp = fl_arena_temp_begin(s_current_worker_info->scratch);
        func(user_data, *s_current_worker_info);
        jobs_context_free(user_data);
        fl_arena_temp_end(temp);
        return JOB_HANDLE_IMMEDIATE_COMPLETE;
    }

    // Get a job from the free list or allocate. Guarded: jobs are added from any non-worker thread.
    JobInfo* job = job_acquire(self, func, user_data, priority);
    FlJobHandle handle = job_handle_of(self, job);
    // Status must be the last write: NOT_STARTED makes the job claimable by any worker, so every
    // field a worker reads when executing must already be published (matches the dependency path).
    atomic_store(&job->status_gen, pack_u32_pair(JOB_STATUS_NOT_STARTED, unpack_lo(handle)));

    schedule_job_with_priority(self, handle, priority);

    return handle;
}

FlJobHandle fl_jobs_add_job(FlJobsFunc func, void* user_data) {
    return fl_jobs_add_job_with_priority(func, user_data, JobPriority_Normal);
}

FlJobHandle fl_jobs_add_job_with_priority_and_dependency(FlJobsFunc func, void* user_data, JobPriority priority,
                                                         FlJobHandle dependency) {
    Jobs* self = g_global_job_system;
    priority = clamp_priority(priority);

    FL_VALIDATE_RET(self != nullptr, 0);
    FL_VALIDATE_RET(func != nullptr, 0);

    u64 dep_sg = 0;
    JobInfo* dep_job = get_job_from_handle(self, dependency, &dep_sg);
    if (dep_job == nullptr || unpack_hi(dep_sg) == JOB_STATUS_COMPLETED) {
        return fl_jobs_add_job_with_priority(func, user_data, priority);
    }

    // Get a job from the free list or allocate. Guarded: a worker reaches this too, so the free list is
    // contended by workers and producers alike.
    JobInfo* job = job_acquire(self, func, user_data, priority);
    FlJobHandle handle = job_handle_of(self, job);
    u32 gen = unpack_lo(handle);
    u32 dep_generation = unpack_lo(dependency);

    atomic_store_explicit(&job->status_gen, pack_u32_pair(JOB_STATUS_WAITING_FOR_DEPENDENCY, gen),
                          memory_order_release);

    if (try_attach_dependent(self, dep_job, dep_generation, job)) {
        return handle;
    }

    // The dependency already closed its list or was recycled, so this job was never linked and runs now.
    atomic_store(&job->status_gen, pack_u32_pair(JOB_STATUS_NOT_STARTED, gen));
    schedule_job_with_priority(self, handle, priority);
    return handle;
}

FlJobHandle fl_jobs_add_job_with_dependency(FlJobsFunc func, void* user_data, FlJobHandle dependency) {
    return fl_jobs_add_job_with_priority_and_dependency(func, user_data, JobPriority_Normal, dependency);
}

FlJobsResult fl_jobs_is_finished(FlJobHandle handle) {
    if (handle == JOB_HANDLE_IMMEDIATE_COMPLETE) {
        return FlJobsResult_Finished;
    }

    Jobs* self = g_global_job_system;

    FL_VALIDATE_RET(self != nullptr, FlJobsResult_Invalid);

    u64 sg = 0;
    if (!get_job_from_handle(self, handle, &sg)) {
        return FlJobsResult_Invalid;
    }

    return unpack_hi(sg) == JOB_STATUS_COMPLETED ? FlJobsResult_Finished : FlJobsResult_NotFinished;
}

#define JOBS_WAIT_YIELD_NS 1000000ULL

void fl_jobs_wait(FlJobHandle handle) {
    if (handle == JOB_HANDLE_IMMEDIATE_COMPLETE) {
        return;
    }

    // A worker must not block here: the waited-on job may need a worker thread to run.
    if (!fl_jobs_is_main_thread()) {
        return;
    }

    // Most waited-on jobs finish within microseconds, so yield for a while before sleeping. A sleep costs a
    // whole scheduler tick on Windows, about 15 ms, however short the requested time.
    const u64 yield_until_ns = fl_os_monotonic_ns() + JOBS_WAIT_YIELD_NS;
    while (fl_jobs_is_finished(handle) == FlJobsResult_NotFinished) {
        if (fl_os_monotonic_ns() < yield_until_ns) {
            os_thread_yield();
        } else {
            fl_os_sleep_us(100);
        }
    }
}

void fl_jobs_destroy(void) {
    Jobs* self = g_global_job_system;
    FL_VALIDATE(self != nullptr);
    atomic_store(&self->shutdown, 1);

    // Wake up all sleeping workers so they can see the shutdown flag
    mutex_lock(&self->idle_mutex);
    condvar_broadcast(&self->work_available);
    mutex_unlock(&self->idle_mutex);

    for_count(i, self->num_threads) {
        if (self->threads_created[i]) {
            os_thread_join(&self->threads[i]);
        }
    }

    mutex_destroy(&self->free_list_mutex);
    condvar_destroy(&self->work_available);
    mutex_destroy(&self->idle_mutex);

    mutex_destroy(&self->context_mutex);
    if (self->context_arena) {
        fl_arena_destroy(self->context_arena);
        self->context_arena = nullptr;
    }

    if (self->arena) {
        fl_arena_destroy(self->arena);
        self->arena = nullptr;
    }

    g_global_job_system = nullptr;
}

bool jobs_global_exists(void) {
    return atomic_load(&g_global_job_system) != nullptr;
}

u64 jobs_total_allocated(void) {
    Jobs* self = g_global_job_system;
    FL_VALIDATE_RET(self != nullptr, 0);
    return atomic_load_explicit(&self->total_jobs_allocated, memory_order_acquire);
}

bool jobs_set_free_head_generation(u32 generation) {
    Jobs* self = g_global_job_system;
    FL_VALIDATE_RET(self != nullptr, false);
    if (generation >= UINT32_MAX) {
        return false;
    }

    mutex_lock(&self->free_list_mutex);
    JobInfo* job = self->first_free_entity;
    if (job != nullptr) {
        atomic_store_explicit(&job->status_gen, pack_u32_pair(JOB_STATUS_COMPLETED, generation), memory_order_release);
    }
    mutex_unlock(&self->free_list_mutex);
    return job != nullptr;
}

int fl_jobs_num_threads(void) {
    Jobs* self = g_global_job_system;
    FL_VALIDATE_RET(self != nullptr, 0);
    return self->num_threads;
}

void* fl_jobs_alloc_context(size_t size) {
    Jobs* self = g_global_job_system;

    FL_VALIDATE_RET(self != nullptr, nullptr);
    FL_VALIDATE_RET(size <= sizeof(JobContext), nullptr);

    mutex_lock(&self->context_mutex);
    JobContext* context = pool_alloc(&self->context_pool);
    mutex_unlock(&self->context_mutex);

    return context;
}

bool fl_jobs_is_main_thread(void) {
    return s_is_main_thread;
}

static bool job_reprioritize_cas(JobInfo* job, u32 generation, JobPriority new_priority, bool* changed) {
    u64 cur = atomic_load(&job->priority_gen);
    for (;;) {
        if (unpack_lo(cur) != generation) {
            return false;
        }
        if (unpack_hi(cur) == (u32)new_priority) {
            *changed = false;
            return true;
        }
        u64 desired = pack_u32_pair((u32)new_priority, generation);
        if (atomic_compare_exchange_weak(&job->priority_gen, &cur, desired)) {
            *changed = true;
            return true;
        }
    }
}

bool fl_jobs_set_priority(FlJobHandle handle, JobPriority new_priority) {
    Jobs* self = g_global_job_system;
    new_priority = clamp_priority(new_priority);

    FL_VALIDATE_RET(self != nullptr, false);

    u64 sg = 0;
    JobInfo* job = get_job_from_handle(self, handle, &sg);
    if (!job) {
        return false;
    }

    u32 status = unpack_hi(sg);
    if (status != JOB_STATUS_NOT_STARTED && status != JOB_STATUS_WAITING_FOR_DEPENDENCY) {
        return false; // Too late: the job is running or done
    }

    u32 generation = unpack_lo(handle);
    bool changed = false;
    if (!job_reprioritize_cas(job, generation, new_priority, &changed)) {
        return false;
    }
    if (!changed) {
        return true;
    }

    // Re-check status and generation after updating priority: a worker may have claimed or
    // recycled the job since the first check.
    if (atomic_load(&job->status_gen) == pack_u32_pair(JOB_STATUS_NOT_STARTED, generation)) {
        schedule_job_with_priority(self, handle, new_priority);
    }

    // A WAITING_FOR_DEPENDENCY job is in no work queue yet, so its new priority takes effect when it
    // is promoted.

    return true;
}

FlJobPriority fl_jobs_get_priority(FlJobHandle handle) {
    Jobs* self = g_global_job_system;
    FL_VALIDATE_RET(self != nullptr, FlJobPriority_Invalid);

    JobInfo* job = get_job_from_handle(self, handle, nullptr);
    if (!job) {
        return FlJobPriority_Invalid;
    }

    u32 generation = unpack_lo(handle);
    u64 pg = atomic_load_explicit(&job->priority_gen, memory_order_acquire);
    if (unpack_lo(pg) != generation) {
        return FlJobPriority_Invalid;
    }

    return (FlJobPriority)unpack_hi(pg);
}
