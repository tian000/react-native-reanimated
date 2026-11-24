#pragma once
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
/* Append-only mixed engine-boundary ownership store. Caller controls engine
 * affinity. Cookies are not Rust engine handles or a Send/Sync certification.
 * Live store required during calls; release requires exclusive access.
 * Callbacks must not unwind. Drops run outside storage locks. */
typedef struct WorkletsRustStorage WorkletsRustStorage;
typedef struct WorkletsRustStorageSnapshot WorkletsRustStorageSnapshot;
WorkletsRustStorage *worklets_rust_storage_new(void);
void worklets_rust_storage_release(WorkletsRustStorage *storage);
/* 1 accepted/consumed; -1 invalid/retained. */
int32_t worklets_rust_storage_push(const WorkletsRustStorage *storage, uintptr_t cookie, void (*drop)(uintptr_t));
/* Returns 1 and borrowed cookie, 0 absent, -1 invalid (out unchanged).
 * No entry removal: cookie remains live until store release. Equality callback
 * runs under metadata lock: must not reenter, touch engine or throw. */
int32_t worklets_rust_storage_find(
    const WorkletsRustStorage *storage,
    uintptr_t query,
    int32_t (*equal)(uintptr_t, uintptr_t),
    uintptr_t *out);
/* Pins all entries at call time in insertion order, independently of store.
 * Last snapshot release may invoke foreign cleanup on its caller's thread. */
WorkletsRustStorageSnapshot *worklets_rust_storage_snapshot(const WorkletsRustStorage *storage);
size_t worklets_rust_storage_snapshot_len(const WorkletsRustStorageSnapshot *snapshot);
int32_t worklets_rust_storage_snapshot_get(const WorkletsRustStorageSnapshot *snapshot, size_t index, uintptr_t *out);
void worklets_rust_storage_snapshot_release(WorkletsRustStorageSnapshot *snapshot);
#ifdef __cplusplus
}
#endif
