#pragma once

#include <worklets/Tools/ThreadSafeQueue.h>

#include <worklets/Compat/ReactNativeCallInvoker.h>

#include <atomic>
#include <memory>

#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
#include <worklets/Rust/RustAtomicFlag.h>
#endif

namespace worklets {

#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
struct RustUIQueueState;
using RustSchedulerFlag = RustAtomicFlag; // Compatibility for in-flight internal consumers.
#endif

class UIScheduler {
 public:
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
  UIScheduler();
#endif
  virtual void scheduleOnUI(std::function<void()> job);
  virtual void triggerUI();
  bool isOnUIThread() const;
  virtual ~UIScheduler() = default;

 protected:
  virtual bool queryIsOnUIThread() const = 0;

#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
  RustAtomicFlag drainingUI_{false};
  RustAtomicFlag scheduledOnUI_{false};
#else
  bool drainingUI_{false};
  std::atomic<bool> scheduledOnUI_{false};
#endif
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
  // Shared state pins Rust storage across reentrant callback destruction.
  std::shared_ptr<RustUIQueueState> uiJobs_;
#else
  ThreadSafeQueue<std::function<void()>> uiJobs_;
#endif
};

} // namespace worklets
