#ifndef WORKLETS_RUST_QUEUE_H
#define WORKLETS_RUST_QUEUE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct WorkletsRustQueue WorkletsRustQueue;
typedef void (*WorkletsRustJobCallback)(uintptr_t context);

/* An owning record, NOT copyable ownership. Rust never interprets context or
 * invokes invoke. C++ may encode a pointer using reinterpret_cast<uintptr_t>.
 * Both callbacks must be non-NULL. A successful pop transfers this record to
 * C++: invoke at most once and drop exactly once, including if invoke throws.
 * Only C++ may invoke, with its worker thread, autorelease pool, JNI scope, and
 * runtime locks in place. Rust neither owns nor marks any JSI value Send/Sync.
 *
 * drop must not throw/unwind. It must legally destroy the opaque job on any
 * push/reject, abort/stop, or final-release thread; this matches AsyncQueueImpl
 * cancellation rather than asserting that engine objects are thread-safe.
 * Jobs requiring destruction on one thread must marshal that in drop or must
 * not be submitted. Invoked jobs are destroyed by C++ on its chosen thread. */
typedef struct WorkletsRustJob {
  uintptr_t context;
  WorkletsRustJobCallback invoke;
  WorkletsRustJobCallback drop;
} WorkletsRustJob;

/* A FIFO with no capacity limit, matching AsyncQueueImpl. Allocation failure
 * aborts the process. No Rust or foreign unwind may cross a Rust ABI frame. */
WorkletsRustQueue *worklets_rust_queue_new(void);

/* Creates a distinct owned handle to the same state. NULL -> NULL. */
WorkletsRustQueue *worklets_rust_queue_clone(const WorkletsRustQueue *queue);

/* Releases one owned handle exactly once; NULL is allowed. Does not stop.
 * Last release drops remaining jobs on the releasing thread without a lock.
 * Every non-NULL handle must remain live for the WHOLE duration of its calls,
 * including blocked pop and reentrant callbacks. Do not release a handle while
 * another call borrows it. Clone before handing ownership to another thread,
 * or keep one handle in C++ state shared by all callers. Stop before waiting
 * for a blocked worker to exit, then release the worker's/state's handle.
 * A final-release callback must not reenter through the released handle. */
void worklets_rust_queue_release(WorkletsRustQueue *queue);

/* Returns 1 accepted, 0 stopped, -1 invalid arguments.
 * With both callbacks non-NULL, ownership ALWAYS transfers, even on a stopped
 * or NULL queue: rejected jobs are dropped synchronously on this caller.
 * If either callback is NULL, returns -1 WITHOUT consuming the job.
 * Accepted jobs stay FIFO in enqueue-lock order. No callback runs under lock. */
int32_t worklets_rust_queue_push(const WorkletsRustQueue *queue, WorkletsRustJob job);

/* Returns 1 with ownership in *out, 0 stopped, -1 NULL argument.
 * out must be aligned writable storage, disjoint from all active outputs and
 * queue storage. On failure *out is untouched; do not overwrite an owned job.
 * A stopped queue never hands out more jobs. A previously popped job may run
 * after stop and is not cancelled. Use one C++ consumer for invocation FIFO. */
int32_t worklets_rust_queue_pop(const WorkletsRustQueue *queue, WorkletsRustJob *out);

/* Nonblocking: 1 owned job, 0 empty/open, 2 stopped, -1 NULL argument.
 * Same output and lifetime requirements as blocking pop. */
int32_t worklets_rust_queue_try_pop(const WorkletsRustQueue *queue, WorkletsRustJob *out);

/* Detaches pending jobs atomically and drops them on this caller, outside the
 * lock. Returns number detached. Already-popped jobs are unaffected. The queue
 * remains open; reentrant/concurrent pushes after detachment are retained.
 * No abort-token filtering, matching the single-owner AsyncQueueImpl. */
size_t worklets_rust_queue_abort_pending(const WorkletsRustQueue *queue);

/* Atomically stops accepting/popping and detaches pending jobs, then wakes all
 * waiters and drops detached jobs on this caller, outside the lock. Idempotent.
 * Returns number detached. Does not join a worker, wait for popped jobs, or
 * wait for another call's destructors. NULL stop/abort returns zero.
 * Drop callbacks may reenter push/abort/stop using a still-live handle. */
size_t worklets_rust_queue_stop(const WorkletsRustQueue *queue);

#ifdef __cplusplus
}
#endif

#endif
