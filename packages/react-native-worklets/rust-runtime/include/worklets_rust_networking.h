#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
/* Engine-independent state; no foreign callbacks or JSI values. Every input
 * handle must be live; concurrent operations allowed, exclusive release only. */
typedef struct WorkletsRustNetworking WorkletsRustNetworking;
typedef struct WorkletsRustNetworkRecord WorkletsRustNetworkRecord;
typedef struct WorkletsRustNetworkIds WorkletsRustNetworkIds;
WorkletsRustNetworking *worklets_rust_networking_new(void);
void worklets_rust_networking_release(WorkletsRustNetworking *);
/* Independent IDs per request/socket namespace. Caller owns returned record;
 * it survives removal and networking release. The map owns a separate Arc. */
WorkletsRustNetworkRecord *
worklets_rust_networking_insert(const WorkletsRustNetworking *, bool socket, uint64_t runtime_id, uint64_t *id);
void worklets_rust_networking_remove(const WorkletsRustNetworking *, bool socket, uint64_t id);
bool worklets_rust_networking_owns(const WorkletsRustNetworking *, bool socket, uint64_t id, uint64_t runtime_id);
/* Independent ID snapshot; does not remove or settle records. Platform calls
 * may synchronously reenter networking after this function returns. */
WorkletsRustNetworkIds *
worklets_rust_networking_ids(const WorkletsRustNetworking *, bool socket, bool all, uint64_t runtime_id);
size_t worklets_rust_network_ids_len(const WorkletsRustNetworkIds *);
uint64_t worklets_rust_network_ids_get(const WorkletsRustNetworkIds *, size_t index);
void worklets_rust_network_ids_release(WorkletsRustNetworkIds *);
void worklets_rust_network_record_release(WorkletsRustNetworkRecord *);
/* settle returns true only to the first caller. Abort/removal is not settlement. */
bool worklets_rust_network_record_settle(const WorkletsRustNetworkRecord *);
bool worklets_rust_network_record_is_settled(const WorkletsRustNetworkRecord *);
#ifdef __cplusplus
}
#endif
