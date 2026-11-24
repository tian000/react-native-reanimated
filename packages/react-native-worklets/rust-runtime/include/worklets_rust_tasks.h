#ifndef WORKLETS_RUST_TASKS_H
#define WORKLETS_RUST_TASKS_H
#include <stdbool.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
/* Runtime-local state, not independently synchronized. Every operation requires
 * a live handle and the owning runtime's exclusive access. No engine pointers. */
typedef struct WorkletsRustTasks WorkletsRustTasks;
WorkletsRustTasks *worklets_rust_tasks_new(void);
void worklets_rust_tasks_release(WorkletsRustTasks *);
bool worklets_rust_tasks_begin(WorkletsRustTasks *, bool request_checkpoint);
void worklets_rust_tasks_begin_event(WorkletsRustTasks *);
bool worklets_rust_tasks_checkpoint(const WorkletsRustTasks *);
void worklets_rust_tasks_finish(WorkletsRustTasks *);
uint64_t worklets_rust_tasks_id(const WorkletsRustTasks *);
#ifdef __cplusplus
}
#endif
#endif
