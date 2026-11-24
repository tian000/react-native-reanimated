#ifndef WORKLETS_RUST_BYTES_H
#define WORKLETS_RUST_BYTES_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct WorkletsRustBytes WorkletsRustBytes;

/* Copies the bytes. NULL is allowed only when len is zero. */
WorkletsRustBytes *worklets_rust_bytes_new(const uint8_t *data, size_t len);
/* Copies only ownership, not payload bytes. Input must remain live for call. */
WorkletsRustBytes *worklets_rust_bytes_clone(const WorkletsRustBytes *bytes);
/* Releases exactly one owned handle. NULL is allowed. */
void worklets_rust_bytes_release(WorkletsRustBytes *bytes);
/* Borrow immutable data only while this handle remains live. */
const uint8_t *worklets_rust_bytes_data(const WorkletsRustBytes *bytes);
size_t worklets_rust_bytes_len(const WorkletsRustBytes *bytes);

#ifdef __cplusplus
}
#endif
#endif
