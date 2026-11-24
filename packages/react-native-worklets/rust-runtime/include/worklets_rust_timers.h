#ifndef WORKLETS_RUST_TIMERS_H
#define WORKLETS_RUST_TIMERS_H
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

typedef struct WorkletsRustTimers WorkletsRustTimers;
typedef struct WorkletsRustTimerBatch WorkletsRustTimerBatch;
/* Exclusive opaque callback ownership. Rust never invokes/interprets context.
 * drop must not unwind and must support the submitting/cancelling/final-release
 * thread, as in EventLoop cancellation. No JSI Send/Sync claim is made. */
typedef struct WorkletsRustTimer {
  uintptr_t context;
  void (*drop)(uintptr_t);
} WorkletsRustTimer;

WorkletsRustTimers *worklets_rust_timers_new(void);
/* Live handle required throughout every call, including blocking/reentrant
 * callbacks. C++ shared state may pin it; never release a borrowed handle.
 * Final release drops pending callbacks outside any lock, without stopping
 * another caller: stop and wake workers before releasing their shared state.
 * Final-release drops must not reenter the released handle. NULL is allowed. */
void worklets_rust_timers_release(WorkletsRustTimers *timers);
/* 1 accepted, 0 stopped, -1 invalid. A valid drop callback transfers ownership
 * even for NULL/stopped handles; NULL drop is invalid and retains ownership.
 * System-clock Unix ms; addition saturates at int64 limits. Equal absolute
 * deadlines are FIFO in insertion-lock order. No foreign callback under lock. */
int32_t worklets_rust_timers_push(const WorkletsRustTimers *timers, WorkletsRustTimer timer, int64_t delay_ms);
int32_t worklets_rust_timers_push_at(const WorkletsRustTimers *timers, WorkletsRustTimer timer, int64_t unix_ms);
/* Blocks until a nonempty due batch or stop; NULL means stopped/NULL handle.
 * Atomically detaches ALL currently due timers in deadline/FIFO order. A batch
 * is no longer cancelled by stop (same as EventLoop's extracted jobs vector).
 * Uses system-clock deadlines and relative waits, rechecking after wakeups;
 * very long waits are chunked to one day to avoid platform timeout overflow. */
WorkletsRustTimerBatch *worklets_rust_timers_wait(const WorkletsRustTimers *timers);
/* 1 transfers one timer to *out, 0 exhausted, -1 NULL argument. On failure out
 * is unchanged. Aligned writable output must not alias other borrowed data.
 * C++ drops each transferred timer exactly once, even on an exception. */
int32_t worklets_rust_timer_batch_pop(WorkletsRustTimerBatch *batch, WorkletsRustTimer *out);
/* Drops unconsumed timers; no reentrant access to this batch. NULL allowed. */
void worklets_rust_timer_batch_release(WorkletsRustTimerBatch *batch);
/* Idempotent permanent stop, also used for EventLoop abortPending. Detaches
 * pending timers, wakes ALL waiters, drops outside lock; returns count detached.
 * Popped batches unaffected. Drops can reenter through a still-live handle. */
size_t worklets_rust_timers_stop(const WorkletsRustTimers *timers);
/* Runtime task gate; same live-handle requirement. 1 open, 0 stopped, -1 NULL.
 * This is the authoritative EventLoop running state (no C++ shadow flag). */
int32_t worklets_rust_timers_running(const WorkletsRustTimers *timers);
#ifdef __cplusplus
}
#endif
#endif
