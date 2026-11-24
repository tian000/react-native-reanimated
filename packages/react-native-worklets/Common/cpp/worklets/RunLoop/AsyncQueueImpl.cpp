#include <worklets/RunLoop/AsyncQueueImpl.h>

#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
#include <worklets_rust_queue.h>
#endif

#ifdef ANDROID
#include <fbjni/fbjni.h>
#endif // ANDROID

#include <memory>
#include <queue>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>

#if __APPLE__
extern "C" {
void *objc_autoreleasePoolPush(void);
void objc_autoreleasePoolPop(void *pool);
}
#endif // __APPLE__

namespace worklets {

using namespace facebook;

#if __APPLE__
namespace {

class ScopedAutoreleasePool {
 public:
  ScopedAutoreleasePool() : pool_(objc_autoreleasePoolPush()) {}
  ~ScopedAutoreleasePool() {
    objc_autoreleasePoolPop(pool_);
  }
  ScopedAutoreleasePool(const ScopedAutoreleasePool &) = delete;
  ScopedAutoreleasePool &operator=(const ScopedAutoreleasePool &) = delete;

 private:
  void *const pool_;
};

} // namespace
#endif // __APPLE__

#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
AsyncQueueState::AsyncQueueState() : queue(worklets_rust_queue_new()) {
  if (queue == nullptr) {
    throw std::runtime_error("[Worklets] Failed to create Rust worker queue.");
  }
}

AsyncQueueState::~AsyncQueueState() {
  worklets_rust_queue_release(queue);
}

namespace {
void invokeRustJob(uintptr_t context) {
  (*reinterpret_cast<std::function<void()> *>(context))();
}

// Rust calls this only outside its queue lock. Matches the existing queue's
// caller-thread destruction on cancellation/rejection; JSI cleanup stays C++.
void dropRustJob(uintptr_t context) noexcept {
  delete reinterpret_cast<std::function<void()> *>(context);
}

struct RustJobOwner {
  WorkletsRustJob job{};
  ~RustJobOwner() {
    if (job.drop != nullptr) {
      job.drop(job.context);
    }
  }
};
} // namespace
#endif

void AsyncQueueImpl::runLoop(const std::shared_ptr<AsyncQueueState> &state) {
#if __APPLE__
  const ScopedAutoreleasePool threadAutoreleasePool;
#endif // __APPLE__
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
  for (;;) {
    // Pop transfers callback ownership; execution never unwinds through Rust.
    WorkletsRustJob next{};
    const auto status = worklets_rust_queue_pop(state->queue, &next);
    if (status != 1) {
      return;
    }
#if __APPLE__
    const ScopedAutoreleasePool autoreleasePool;
#endif
    const RustJobOwner job{next};
    job.job.invoke(job.job.context);
  }
#else
  while (state->running) {
    std::unique_lock<std::mutex> lock(state->mutex);
    state->cv.wait(lock, [state] { return !state->queue.empty() || !state->running; });
    if (!state->running) {
      return;
    }
    if (state->queue.empty()) {
      continue;
    }
    auto job = std::move(state->queue.front());
    state->queue.pop();
    lock.unlock();
#if __APPLE__
    const ScopedAutoreleasePool autoreleasePool;
#endif // __APPLE__
    job();
  }
#endif
}

AsyncQueueImpl::AsyncQueueImpl(const std::string &name) : state_(std::make_shared<AsyncQueueState>()) {
  auto thread = std::thread([name, state = state_] {
#ifdef ANDROID
    pthread_setname_np(pthread_self(), name.c_str());
    jni::ThreadScope::WithClassLoader([state]() { AsyncQueueImpl::runLoop(state); });
#else
    pthread_setname_np(name.c_str());
    AsyncQueueImpl::runLoop(state);
#endif // ANDROID
  });
  thread.detach();
}

AsyncQueueImpl::~AsyncQueueImpl() {
  stop(defaultToken);
}

void AsyncQueueImpl::push(std::function<void()> &&job) {
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
  // A synchronous job destructor may release this adapter during the FFI call.
  const auto state = state_;
  auto ownedJob = std::make_unique<std::function<void()>>(std::move(job));
  const WorkletsRustJob rustJob{reinterpret_cast<uintptr_t>(ownedJob.release()), invokeRustJob, dropRustJob};
  // The queue consumes valid jobs even when stopped, matching C++ rejection.
  worklets_rust_queue_push(state->queue, rustJob);
#else
  {
    std::unique_lock<std::mutex> lock(state_->mutex);
    if (!state_->running) [[unlikely]] {
      return;
    }
    state_->queue.emplace(job);
  }
  state_->cv.notify_one();
#endif
}

void AsyncQueueImpl::abortPending(AbortToken /* abortToken */) {
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
  const auto state = state_;
  worklets_rust_queue_abort_pending(state->queue);
#else
  std::queue<std::function<void()>> pendingJobs;
  {
    std::unique_lock<std::mutex> lock(state_->mutex);
    std::swap(pendingJobs, state_->queue);
  }
#endif
}

void AsyncQueueImpl::stop(AbortToken abortToken) {
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
  static_cast<void>(abortToken); // Default worker queues are not shared by owners.
  const auto state = state_;
  worklets_rust_queue_stop(state->queue);
#else
  {
    std::unique_lock<std::mutex> lock(state_->mutex);
    state_->running = false;
  }
  state_->cv.notify_all();
  abortPending(abortToken);
#endif
}

AsyncQueueUI::AsyncQueueUI(const std::shared_ptr<UIScheduler> &uiScheduler) : uiScheduler_(uiScheduler) {}

void AsyncQueueUI::push(std::function<void()> &&job) {
  uiScheduler_->scheduleOnUI(std::move(job));
}

} // namespace worklets
