#pragma once

#include <concepts>
#include <memory>
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
#include <worklets_rust_lifecycle.h>
#endif
#include <mutex>
#include <shared_mutex>
#include <utility>

namespace worklets {

class RNRuntimeStatus {
 public:
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
  RNRuntimeStatus() : status_(worklets_rust_liveness_new()) {}
  ~RNRuntimeStatus() {
    worklets_rust_liveness_release(status_);
  }
  RNRuntimeStatus(const RNRuntimeStatus &) = delete;
  RNRuntimeStatus &operator=(const RNRuntimeStatus &) = delete;
  void setDead() {
    worklets_rust_liveness_set_dead(status_);
  }
  template <std::invocable<bool> TFn>
  void runWhileLocked(TFn &&fn) {
    auto guard = std::unique_ptr<WorkletsRustLivenessRead, decltype(&worklets_rust_liveness_read_release)>(
        worklets_rust_liveness_read(status_), worklets_rust_liveness_read_release);
    std::forward<TFn>(fn)(worklets_rust_liveness_is_dead(guard.get()));
  }

 private:
  WorkletsRustLiveness *status_;
#else
  void setDead() {
    std::lock_guard<std::shared_mutex> lock(mutex_);
    isDead_ = true;
  }

  template <std::invocable<bool> TFn>
  void runWhileLocked(TFn &&fn) {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    const bool isDead = isDead_;
    std::forward<TFn>(fn)(isDead);
  }

 private:
  bool isDead_ = false;
  std::shared_mutex mutex_;
#endif
};

} // namespace worklets
