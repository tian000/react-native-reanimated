#include <jsi/jsi.h>
#include <worklets/AnimationFrameQueue/AnimationFrameBatchinator.h>
#include <worklets/WorkletRuntime/RuntimeBindings.h>

#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
#include <worklets_rust_batching.h>
#endif

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <utility>
#include <vector>

namespace worklets {

#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
struct RustAnimationFrameState {
  WorkletsRustBatchQueue *queue = worklets_rust_batch_queue_new();
  ~RustAnimationFrameState() {
    worklets_rust_batch_queue_release(queue);
  }
};
namespace {
void dropFrameCallback(uintptr_t context) noexcept {
  delete reinterpret_cast<const jsi::Function *>(context);
}
struct FrameBatchDeleter {
  void operator()(WorkletsRustBatch *batch) const {
    worklets_rust_batch_release(batch);
  }
};
} // namespace
#endif

void AnimationFrameBatchinator::addToBatch(jsi::Function &&callback) {
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
  const auto state = batchState_;
  auto ownedCallback = std::make_unique<const jsi::Function>(std::move(callback));
  worklets_rust_batch_queue_push(
      state->queue, {reinterpret_cast<uintptr_t>(ownedCallback.release()), dropFrameCallback});
#else
  {
    std::lock_guard<std::mutex> lock(callbacksMutex_);
    callbacks_.push_back(std::make_shared<const jsi::Function>(std::move(callback)));
  }
#endif
  flush();
}

AnimationFrameBatchinator::JsiRequestAnimationFrame AnimationFrameBatchinator::getJsiRequestAnimationFrame() {
  return [weakThis = weak_from_this()](facebook::jsi::Runtime &rt, const facebook::jsi::Value &callback) {
    const auto strongThis = weakThis.lock();
    if (!strongThis) {
      return;
    }

    strongThis->addToBatch(callback.asObject(rt).asFunction(rt));
  };
}

void AnimationFrameBatchinator::flush() {
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
  const auto state = batchState_;
  if (worklets_rust_batch_queue_request(state->queue) != 1) {
#else
  if (flushRequested_.exchange(true)) {
#endif
    return;
  }

  requestAnimationFrame_([weakThis = weak_from_this()](double timestampMs) {
    const auto strongThis = weakThis.lock();
    if (!strongThis) {
      return;
    }

    std::vector<std::shared_ptr<const jsi::Function>> callbacks;
    try {
      callbacks = strongThis->pullCallbacks();
    } catch (...) {
      // Pulling the Rust snapshot may allocate after consuming some callbacks.
      // Its RAII owners clean up every callback; permit future frame requests.
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
      worklets_rust_batch_queue_reset_request(strongThis->batchState_->queue);
#else
      strongThis->flushRequested_ = false;
#endif
      throw;
    }
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
    worklets_rust_batch_queue_reset_request(strongThis->batchState_->queue);
#else
    strongThis->flushRequested_ = false;
#endif

    auto &uiWorkletRuntime = strongThis->uiWorkletRuntime_;
    uiWorkletRuntime->runSync([&](jsi::Runtime &) {
      for (const auto &callback : callbacks) {
        uiWorkletRuntime->runSyncAndDiscard(*callback, timestampMs);
      }
    });
  });
}

std::vector<std::shared_ptr<const jsi::Function>> AnimationFrameBatchinator::pullCallbacks() {
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
  const auto state = batchState_;
  std::unique_ptr<WorkletsRustBatch, FrameBatchDeleter> batch(worklets_rust_batch_queue_take(state->queue));
  std::vector<std::shared_ptr<const jsi::Function>> callbacks;
  WorkletsRustBatchItem item{};
  while (worklets_rust_batch_pop(batch.get(), &item) == 1) {
    // Establish RAII ownership before allocating a shared control block/vector.
    std::unique_ptr<const jsi::Function> callback(reinterpret_cast<const jsi::Function *>(item.context));
    callbacks.emplace_back(std::move(callback));
  }
  return callbacks;
#else
  std::lock_guard<std::mutex> lock(callbacksMutex_);
  return std::move(callbacks_);
#endif
}

AnimationFrameBatchinator::AnimationFrameBatchinator(
    const std::shared_ptr<WorkletRuntime> &uiWorkletRuntime,
    RuntimeBindings::RequestAnimationFrame requestAnimationFrame)
    :
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
      batchState_(std::make_shared<RustAnimationFrameState>()),
#endif
      uiWorkletRuntime_(uiWorkletRuntime),
      requestAnimationFrame_(std::move(requestAnimationFrame)) {
}

} // namespace worklets
