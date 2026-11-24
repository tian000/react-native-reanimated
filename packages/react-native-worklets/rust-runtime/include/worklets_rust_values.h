#pragma once
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
/* Immutable engine-independent record. Calls require a live handle. Accessors
 * borrow until release; no mutation or engine operations occur in Rust.
 * Ownership is thread-affine to the foreign contract: cookies are NOT engine
 * handles certified Send/Sync. Release invokes foreign drops on its caller.
 * new copies text and consumes children only on success. Invalid input returns
 * NULL retaining ALL children; NULL data is valid only with zero length.
 * Callbacks must not throw/unwind. Indexed access leaves output unchanged on
 * failure. This ABI intentionally imposes no UTF-8 normalization/validation. */
typedef struct WorkletsRustValue WorkletsRustValue;
typedef struct {
  const uint8_t *data;
  size_t len;
} WorkletsRustText;
typedef struct {
  uintptr_t context;
  void (*drop)(uintptr_t);
} WorkletsRustChild;
/* kind is an adapter-defined tag; bits preserves exact f64/i64 representation.
 * Text slots 0..63 preserve absent-vs-empty via has_text (bit i).
 * Slots >=64 are always present. All slots preserve ordering.
 * Child order preserves array/set order and interleaved map keys/values. */
WorkletsRustValue *worklets_rust_value_new(
    uint32_t kind,
    uint64_t bits,
    const WorkletsRustText *texts,
    size_t text_count,
    uint64_t has_text,
    const WorkletsRustChild *children,
    size_t child_count);
void worklets_rust_value_release(WorkletsRustValue *value);
uint64_t worklets_rust_value_bits(const WorkletsRustValue *value);
uint32_t worklets_rust_value_kind(const WorkletsRustValue *value);
size_t worklets_rust_value_len(const WorkletsRustValue *value);
int32_t worklets_rust_value_text(const WorkletsRustValue *value, size_t index, WorkletsRustText *out);
int32_t worklets_rust_value_child(const WorkletsRustValue *value, size_t index, uintptr_t *out);
#ifdef __cplusplus
}
#endif
