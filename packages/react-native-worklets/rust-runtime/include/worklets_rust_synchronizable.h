#ifndef WORKLETS_RUST_SYNCHRONIZABLE_H
#define WORKLETS_RUST_SYNCHRONIZABLE_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef struct WorkletsRustAccess WorkletsRustAccess;
typedef struct WorkletsRustFixed WorkletsRustFixed;
typedef struct WorkletsRustDynamic WorkletsRustDynamic;
/* All borrowed handles must remain live until operations and matched access
 * scopes finish. Release requires no waiters. No callback may unwind over FFI. */
WorkletsRustAccess *worklets_rust_access_new(void);
void worklets_rust_access_release(WorkletsRustAccess *);
/* 0 reader, 1 dirty writer, 2 blocking writer, 3 imperative lock.
 * Enter/leave return 0 success, -1 invalid. Imperative lock is owner-idempotent;
 * non-owner unlock is a no-op, preserving Worklets semantics. */
int32_t worklets_rust_access_enter(const WorkletsRustAccess *, uint32_t mode);
int32_t worklets_rust_access_leave(const WorkletsRustAccess *, uint32_t mode);
/* kind 0 double IEEE bits, 1 boolean 0/1; atomics are relaxed as in C++. */
WorkletsRustFixed *worklets_rust_fixed_new(uint32_t kind, uint64_t bits);
void worklets_rust_fixed_release(WorkletsRustFixed *);
int32_t worklets_rust_fixed_load(const WorkletsRustFixed *, uint32_t *kind, uint64_t *bits);
/* 1 stored, 0 mismatched type, -1 invalid. */
int32_t worklets_rust_fixed_store(const WorkletsRustFixed *, uint32_t kind, uint64_t bits);
/* Cookies own shared Serializable storage, not raw movable JSI values.
 * They must permit concurrent retain/release. Both callbacks run outside Rust
 * mutexes. Valid new consumes context; invalid callback pair retains it.
 * load retains into caller-provided storage without allocating a wrapper. store consumes on success only. */
WorkletsRustDynamic *worklets_rust_dynamic_new(
    uintptr_t context,
    void (*clone_cookie)(uintptr_t, uintptr_t),
    void (*drop_cookie)(uintptr_t));
void worklets_rust_dynamic_release(WorkletsRustDynamic *);
int32_t worklets_rust_dynamic_load(const WorkletsRustDynamic *, uintptr_t output_storage);
int32_t worklets_rust_dynamic_store(const WorkletsRustDynamic *, uintptr_t context);
#ifdef __cplusplus
}
#endif
#endif
