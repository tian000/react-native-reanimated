#ifndef WORKLETS_RUST_BATCHING_H
#define WORKLETS_RUST_BATCHING_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

typedef struct WorkletsRustBatchQueue WorkletsRustBatchQueue;
typedef struct WorkletsRustBatch WorkletsRustBatch;
/* Exclusive opaque foreign ownership; Rust never invokes/interprets context.
 * Destruction must be legal on push/release threads, without unwinding. No JSI
 * Send/Sync assertion. A transferred/popped record must be dropped once. */
typedef struct WorkletsRustBatchItem {
  uintptr_t context;
  void (*drop)(uintptr_t);
} WorkletsRustBatchItem;
WorkletsRustBatchQueue *worklets_rust_batch_queue_new(void);
/* Owned handle, no active borrows; final pending drops run outside any lock.
 * Final-release drops must not reenter the released handle. NULL allowed. */
void worklets_rust_batch_queue_release(WorkletsRustBatchQueue *queue);
/* 1 accepted, -1 invalid. Non-NULL drop always transfers ownership including
 * rejection for NULL queue. NULL drop retains ownership. Live handle required
 * throughout call/callbacks, including reentrant foreign cleanup. FIFO is in
 * insertion-lock order. Allocation failures abort, never unwind across ABI. */
int32_t worklets_rust_batch_queue_push(const WorkletsRustBatchQueue *queue, WorkletsRustBatchItem item);
/* Atomic snapshot transfer. Concurrent/subsequent pushes remain next batch.
 * Does not change request gate. NULL queue -> NULL, otherwise owned batch,
 * possibly empty. No foreign callbacks execute under a Rust lock. */
WorkletsRustBatch *worklets_rust_batch_queue_take(const WorkletsRustBatchQueue *queue);
/* Gate separate from snapshot to preserve existing RAF request/reset points.
 * request: 1 first request, 0 already requested, -1 NULL queue. */
int32_t worklets_rust_batch_queue_request(const WorkletsRustBatchQueue *queue);
void worklets_rust_batch_queue_reset_request(const WorkletsRustBatchQueue *queue);
/* 1 owned item written to aligned/disjoint out, 0 empty, -1 NULL arg. Failed
 * calls leave out untouched. Batch exclusively borrowed throughout call. */
int32_t worklets_rust_batch_pop(WorkletsRustBatch *batch, WorkletsRustBatchItem *out);
/* Drops leftovers outside locks; NULL allowed; no reentrant batch access. */
void worklets_rust_batch_release(WorkletsRustBatch *batch);
/* Rust-backed scheduling flag facade. Every operation is sequentially
 * consistent. No C++ shadow state. Live handle required throughout calls;
 * release owned handle once, no active calls. NULL release/store allowed,
 * NULL load/exchange returns -1; otherwise returns previous/current 0 or 1. */
typedef struct WorkletsRustFlag WorkletsRustFlag;
WorkletsRustFlag *worklets_rust_flag_new(int32_t initial);
void worklets_rust_flag_release(WorkletsRustFlag *flag);
int32_t worklets_rust_flag_load(const WorkletsRustFlag *flag);
void worklets_rust_flag_store(const WorkletsRustFlag *flag, int32_t value);
int32_t worklets_rust_flag_exchange(const WorkletsRustFlag *flag, int32_t value);
#ifdef __cplusplus
}
#endif
#endif
