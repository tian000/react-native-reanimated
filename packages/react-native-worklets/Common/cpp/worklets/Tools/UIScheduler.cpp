#include <worklets/Tools/UIScheduler.h>

#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
#include <worklets_rust_batching.h>
#include <worklets_rust_queue.h>
#endif

#include <optional>
#include <utility>

namespace worklets {

#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
RustAtomicFlag::RustAtomicFlag(bool value) : flag_(worklets_rust_flag_new(value), worklets_rust_flag_release) {}
RustAtomicFlag::~RustAtomicFlag() = default;
bool RustAtomicFlag::load() const noexcept {
  return worklets_rust_flag_load(flag_.get()) == 1;
}
void RustAtomicFlag::store(bool value) noexcept {
  worklets_rust_flag_store(flag_.get(), value);
}
bool RustAtomicFlag::exchange(bool value) noexcept {
  return worklets_rust_flag_exchange(flag_.get(), value) == 1;
}

struct RustUIQueueState {
  WorkletsRustQueue *queue = worklets_rust_queue_new();
  ~RustUIQueueState() {
    worklets_rust_queue_release(queue);
  }
};
namespace {
void invokeUIJob(uintptr_t context) {
  (*reinterpret_cast<std::function<void()> *>(context))();
}
void dropUIJob(uintptr_t context) noexcept {
  delete reinterpret_cast<std::function<void()> *>(context);
}
struct UIJobOwner {
  WorkletsRustJob job;
  ~UIJobOwner() {
    job.drop(job.context);
  }
};
} // namespace
UIScheduler::UIScheduler() : uiJobs_(std::make_shared<RustUIQueueState>()) {}
#endif

static thread_local std::optional<bool> tls_isOnUIThread;

void UIScheduler::scheduleOnUI(std::function<void()> job) {
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
  const auto state = uiJobs_;
  auto callback = std::make_unique<std::function<void()>>(std::move(job));
  worklets_rust_queue_push(state->queue, {reinterpret_cast<uintptr_t>(callback.release()), invokeUIJob, dropUIJob});
#else
  uiJobs_.push(std::move(job));
#endif
}

void UIScheduler::triggerUI() {
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
  auto draining = drainingUI_.pin();
  if (draining.exchange(true)) {
    return;
  }
#else
  if (drainingUI_) {
    return;
  }
  drainingUI_ = true;
#endif
  try {
    scheduledOnUI_ = false;
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
    const auto state = uiJobs_;
    WorkletsRustJob raw{};
    while (worklets_rust_queue_try_pop(state->queue, &raw) == 1) {
      const UIJobOwner job{raw};
      job.job.invoke(job.job.context);
    }
#else
    while (!uiJobs_.empty()) {
      const auto job = uiJobs_.pop();
      job();
    }
#endif
  } catch (...) {
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
    draining = false;
#else
    drainingUI_ = false;
#endif
    throw;
  }
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
  draining = false;
#else
  drainingUI_ = false;
#endif
}

bool UIScheduler::isOnUIThread() const {
  if (!tls_isOnUIThread.has_value()) {
    tls_isOnUIThread = queryIsOnUIThread();
  }
  return *tls_isOnUIThread;
}

} // namespace worklets
