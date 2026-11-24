#ifndef WORKLETS_RUST_RETAINING_H
#define WORKLETS_RUST_RETAINING_H

#include <stddef.h>
#include <stdint.h>

#define WORKLETS_RUST_RETAINING_STATE_BYTES 16
#define WORKLETS_RUST_RETAINING_SLOTS 4

/* Caller-owned storage: initialize once before publication, never move/copy
 * while initialized, destroy once after every caller has finished. Only Rust
 * accesses these bytes. max_align_t is explicit in both C11 and C++. */
#ifdef __cplusplus
struct alignas(max_align_t) WorkletsRustRetainingState {
  unsigned char bytes[WORKLETS_RUST_RETAINING_STATE_BYTES];
};
extern "C" {
#else
typedef struct WorkletsRustRetainingState {
  _Alignas(max_align_t) unsigned char bytes[WORKLETS_RUST_RETAINING_STATE_BYTES];
} WorkletsRustRetainingState;
#endif

/* 1 initialized, -1 null/misaligned/undersized; invalid calls write nothing. */
int32_t worklets_rust_retaining_init(void *storage, size_t size);
void worklets_rust_retaining_destroy(void *storage);

/* All following calls require live initialized storage. Slots are immutable
 * after publication. Acquire the ready mask before reading foreign slot data.
 * Rust stores no engine values and never invokes a foreign callback. */
uint8_t worklets_rust_retaining_ready(const void *storage);
/* 0..3 exclusively reserved slot; -1 full, -2 null storage. */
int32_t worklets_rust_retaining_claim(void *storage);
/* Owner of an unpublished reservation only. Finish native writes before
 * publish; destroy/reset partial native data before cancel. 1 success,
 * -1 invalid index/state. Operations on one reservation must not overlap. */
int32_t worklets_rust_retaining_publish(void *storage, uint32_t index);
int32_t worklets_rust_retaining_cancel(void *storage, uint32_t index);

/* Opaque stable C++ chunk cookie; Rust never dereferences/owns it. Caller pins
 * all chunks through every operation and destroys them only after all readers
 * finish. Nonzero candidate must be fully initialized before installation.
 * install returns 0 for the winner, otherwise the existing winning cookie. */
uintptr_t worklets_rust_retaining_next(const void *storage);
uintptr_t worklets_rust_retaining_install_next(void *storage, uintptr_t candidate);

#ifdef __cplusplus
}
#endif
#endif
