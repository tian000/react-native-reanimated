#ifndef WORKLETS_RUST_LIFECYCLE_H
#define WORKLETS_RUST_LIFECYCLE_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef struct WorkletsRustLiveness WorkletsRustLiveness;
typedef struct WorkletsRustLivenessRead WorkletsRustLivenessRead;
/* Handle must outlive all guards/operations. Guards stay on their acquiring
 * thread. Do not recursively acquire or mark dead while holding a read guard. */
WorkletsRustLiveness *worklets_rust_liveness_new(void);
void worklets_rust_liveness_release(WorkletsRustLiveness *);
void worklets_rust_liveness_set_dead(const WorkletsRustLiveness *);
WorkletsRustLivenessRead *worklets_rust_liveness_read(const WorkletsRustLiveness *);
bool worklets_rust_liveness_is_dead(const WorkletsRustLivenessRead *);
void worklets_rust_liveness_read_release(WorkletsRustLivenessRead *);
/* Feature names are byte slices (including embedded NUL); borrowed for call.
 * get: 0 false,1 true,-1 invalid; set: 0 success,-1 invalid. */
int32_t worklets_rust_feature_get(const uint8_t *, size_t);
int32_t worklets_rust_feature_set(const uint8_t *, size_t, bool);
int32_t worklets_rust_versions_match(const uint8_t *, size_t, const uint8_t *, size_t);
/* Startup transitions are synchronized; handle lifetime must cover every call. */
typedef struct WorkletsRustInitializer WorkletsRustInitializer;
WorkletsRustInitializer *worklets_rust_initializer_new(void);
void worklets_rust_initializer_release(WorkletsRustInitializer *);
int32_t worklets_rust_initializer_begin(const WorkletsRustInitializer *);
int32_t worklets_rust_initializer_finalize(const WorkletsRustInitializer *);
bool worklets_rust_initializer_invalidate(const WorkletsRustInitializer *);
int32_t worklets_rust_startup_validate_aot(bool enabled, bool attached, bool started);
int32_t worklets_rust_startup_validate_attach(bool attached, bool started, bool has_config);
#ifdef __cplusplus
}
#endif
#endif
