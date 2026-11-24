#pragma once
#include <cstdint>
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
#include <worklets_rust_tasks.h>
#endif

namespace worklets {
/** Runtime-local task state. Every call requires exclusive owning runtime access. */
class RuntimeTaskState {
 public:
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
  RuntimeTaskState() : state_(worklets_rust_tasks_new()) {}
  ~RuntimeTaskState() {
    worklets_rust_tasks_release(state_);
  }
  RuntimeTaskState(const RuntimeTaskState &) = delete;
  RuntimeTaskState &operator=(const RuntimeTaskState &) = delete;
  bool beginTask(bool checkpoint) {
    return worklets_rust_tasks_begin(state_, checkpoint);
  }
  void beginEventTask() {
    worklets_rust_tasks_begin_event(state_);
  }
  bool checkpointRequested() const {
    return worklets_rust_tasks_checkpoint(state_);
  }
  void finishRootTask() {
    worklets_rust_tasks_finish(state_);
  }
  uint64_t rootTaskId() const {
    return worklets_rust_tasks_id(state_);
  }

 private:
  WorkletsRustTasks *state_;
#else
  bool beginTask(bool checkpoint) {
    const bool root = !running_;
    running_ = true;
    if (root)
      ++id_;
    checkpoint_ = checkpoint_ || checkpoint;
    return root;
  }
  void beginEventTask() {
    running_ = true;
    ++id_;
  }
  bool checkpointRequested() const {
    return checkpoint_;
  }
  void finishRootTask() {
    checkpoint_ = false;
    running_ = false;
  }
  uint64_t rootTaskId() const {
    return id_;
  }

 private:
  bool running_{false};
  bool checkpoint_{false};
  uint64_t id_{0};
#endif
};
} // namespace worklets
