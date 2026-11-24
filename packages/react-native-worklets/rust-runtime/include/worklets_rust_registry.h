#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
/* Live handles required. No Rust-visible JSI or strong runtime ownership.
 * Foreign callbacks must never unwind across this boundary. */
typedef struct WorkletsRustRegistry WorkletsRustRegistry;
typedef struct WorkletsRustRegistryRead WorkletsRustRegistryRead;
typedef struct WorkletsRustWeakRuntime {
  uintptr_t context;
  void (*drop)(uintptr_t);
} WorkletsRustWeakRuntime;
WorkletsRustRegistry *worklets_rust_registry_new(uint64_t first_id);
/* Exclusive release; no outstanding guards/calls. */
void worklets_rust_registry_release(WorkletsRustRegistry *);
uint64_t worklets_rust_registry_next_id(const WorkletsRustRegistry *);
void worklets_rust_registry_created(const WorkletsRustRegistry *, uint64_t);
/* Always consumes weak; retires old weak outside lock. False if not live. */
bool worklets_rust_registry_ready(const WorkletsRustRegistry *, uint64_t, WorkletsRustWeakRuntime);
void worklets_rust_registry_destroyed(const WorkletsRustRegistry *, uint64_t);
/* Guard pins removal/ready mutation, not runtime ownership. Same-thread release;
 * registry must outlive guard. Do not recursively lock or write while held. */
WorkletsRustRegistryRead *worklets_rust_registry_read(const WorkletsRustRegistry *);
void worklets_rust_registry_read_release(WorkletsRustRegistryRead *);
bool worklets_rust_registry_contains(const WorkletsRustRegistryRead *, uint64_t);
/* Sorted visits of ready cookies, including expired weak references. Callback
 * only promotes weak ownership into caller storage; release strong owners AFTER
 * unlocking, even for filtered/aborted runtimes. Callback must not throw/reenter. */
void worklets_rust_registry_visit(
    const WorkletsRustRegistryRead *,
    bool all,
    uint64_t id,
    uintptr_t context,
    void (*visit)(uintptr_t, uint64_t, uintptr_t));
/* Ordered debug module-update byte buffers. Append before evaluation; errors do
 * not remove updates. Caller retains runtime-ready serialization across append,
 * evaluation and replay. No JSI is stored here. */
typedef struct WorkletsRustRegistryUpdates WorkletsRustRegistryUpdates;
void worklets_rust_registry_append_update(
    const WorkletsRustRegistry *,
    const uint8_t *code,
    size_t code_len,
    const uint8_t *source,
    size_t source_len);
/* Separate read lock: runtime removal remains possible during evaluation.
 * Same-thread view release; registry must outlive view. Append waits for views. */
WorkletsRustRegistryUpdates *worklets_rust_registry_updates(const WorkletsRustRegistry *);
void worklets_rust_registry_updates_release(WorkletsRustRegistryUpdates *);
size_t worklets_rust_registry_updates_len(const WorkletsRustRegistryUpdates *);
/* index < len. Returned bytes valid until view release; output len required. */
const uint8_t *
worklets_rust_registry_update_bytes(const WorkletsRustRegistryUpdates *, size_t index, bool source, size_t *len);
#ifdef __cplusplus
}
#endif
