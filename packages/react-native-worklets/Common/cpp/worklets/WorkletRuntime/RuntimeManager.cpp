#include <worklets/NativeModules/JSIWorkletsModuleProxy.h>
#include <worklets/WorkletRuntime/RuntimeData.h>
#include <worklets/WorkletRuntime/RuntimeManager.h>

#include <worklets/Compat/ReactNativeDebug.h>

#include <algorithm>
#include <exception>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace worklets {

#ifndef NDEBUG
namespace {
void evaluateModuleUpdate(
    const std::shared_ptr<WorkletRuntime> &workletRuntime,
    const std::string &code,
    const std::string &sourceUrl) {
  workletRuntime->runSync([&code, &sourceUrl](jsi::Runtime &rt) -> void {
    const auto buffer = std::make_shared<jsi::StringBuffer>(code);
    rt.evaluateJavaScript(buffer, sourceUrl);
  });
}
} // namespace
#endif // NDEBUG

std::shared_ptr<WorkletRuntime> RuntimeManager::getRuntime(uint64_t runtimeId) {
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
  std::shared_ptr<WorkletRuntime> runtime;
  {
    auto lock = registry_.read();
    lock.visit(false, runtimeId, reinterpret_cast<uintptr_t>(&runtime), [](uintptr_t out, uint64_t, uintptr_t weak) {
      *reinterpret_cast<std::shared_ptr<WorkletRuntime> *>(out) =
          reinterpret_cast<std::weak_ptr<WorkletRuntime> *>(weak)->lock();
    });
  }
  return runtime;
#else
  std::shared_lock lock(weakRuntimesMutex_);
  if (weakRuntimes_.contains(runtimeId)) {
    return weakRuntimes_.at(runtimeId).lock();
  }
  return nullptr;
#endif
}

std::vector<std::shared_ptr<WorkletRuntime>> RuntimeManager::getAllRuntimes() {
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
  struct Snapshot {
    std::vector<std::shared_ptr<WorkletRuntime>> runtimes;
    std::exception_ptr error;
  } snapshot;
  {
    auto lock = registry_.read();
    lock.visit(true, 0, reinterpret_cast<uintptr_t>(&snapshot), [](uintptr_t out, uint64_t, uintptr_t weak) {
      auto &snapshot = *reinterpret_cast<Snapshot *>(out);
      if (snapshot.error) {
        return;
      }
      // Allocate storage BEFORE promotion: allocation failure must not destroy a
      // last runtime owner under the registry read lock (destructor removes it).
      try {
        snapshot.runtimes.emplace_back();
      } catch (...) {
        snapshot.error = std::current_exception();
        return;
      }
      snapshot.runtimes.back() = reinterpret_cast<std::weak_ptr<WorkletRuntime> *>(weak)->lock();
    });
  }
  if (snapshot.error) {
    std::rethrow_exception(snapshot.error);
  }
  // In particular, release aborted last owners only AFTER unlocking.
  std::erase_if(snapshot.runtimes, [](const auto &runtime) { return !runtime || runtime->isAborted(); });
  return std::move(snapshot.runtimes);
#else
  std::shared_lock lock(weakRuntimesMutex_);

  std::vector<std::shared_ptr<WorkletRuntime>> runtimes;
  runtimes.reserve(weakRuntimes_.size());

  for (const auto &[id, weakRuntime] : weakRuntimes_) {
    if (auto runtime = weakRuntime.lock()) {
      if (runtime->isAborted()) [[unlikely]] {
        continue;
      }
      runtimes.push_back(runtime);
    }
  }

  return runtimes;
#endif
}

std::shared_ptr<WorkletRuntime> RuntimeManager::getUIRuntime() {
  return getRuntime(RuntimeData::uiRuntimeId);
}

bool RuntimeManager::isRuntimeAlive(RuntimeData::RuntimeId runtimeId) {
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
  return registry_.read().contains(runtimeId);
#else
  std::shared_lock lock(weakRuntimesMutex_);
  return weakRuntimes_.contains(runtimeId);
#endif
}

std::shared_ptr<WorkletRuntime> RuntimeManager::createWorkletRuntime(
    const std::shared_ptr<const JSIWorkletsModuleProxy> &sourceProxy,
    const std::string &name,
    const std::shared_ptr<SerializableWorklet> &initializer,
    const std::shared_ptr<AsyncQueue> &queue,
    bool enableEventLoop,
    bool enableLocking,
    bool enableNetworking,
    bool abortable) {
  const auto runtimeId = getNextRuntimeId();

  const auto workletRuntime = std::make_shared<WorkletRuntime>(
      runtimeId,
      weak_from_this(),
      RuntimeData::RuntimeKind::Worker,
      name,
      queue,
      enableEventLoop,
      enableLocking,
      enableNetworking,
      abortable);
  const auto targetProxy = JSIWorkletsModuleProxy::createForNewRuntime(sourceProxy, runtimeId);

  workletRuntime->init(targetProxy);

#ifndef NDEBUG
  withRuntimeReadyPaused([&] { loadModuleUpdates(workletRuntime); });
#endif // NDEBUG

  if (initializer) {
    try {
      workletRuntime->runSyncAndDiscard(initializer);
    } catch (const jsi::JSError &error) {
      throw std::runtime_error(error.getMessage());
    }
  }

  onRuntimeReady(runtimeId, workletRuntime);

  return workletRuntime;
}

#ifndef NDEBUG
void RuntimeManager::propagateModuleUpdate(const std::string &code, const std::string &sourceUrl) {
  std::unique_lock runtimeReadyLock(runtimeReadyMutex_);

#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
  registry_.appendUpdate(code, sourceUrl);
#else
  moduleUpdates_.push_back(ModuleUpdate{.sourceUrl = sourceUrl, .code = code});
#endif

  for (const auto &runtime : getAllRuntimes()) {
    if (runtime->isLockingEnabled()) {
      evaluateModuleUpdate(runtime, code, sourceUrl);
    }
  }
}

void RuntimeManager::loadModuleUpdates(const std::shared_ptr<WorkletRuntime> &workletRuntime) {
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
  registry_.replayUpdates([&](const std::string &code, const std::string &sourceUrl) {
    evaluateModuleUpdate(workletRuntime, code, sourceUrl);
  });
#else
  for (const auto &update : moduleUpdates_) {
    evaluateModuleUpdate(workletRuntime, update.code, update.sourceUrl);
  }
#endif
}
#endif // NDEBUG

std::shared_ptr<WorkletRuntime> RuntimeManager::createUninitializedUIRuntime(
    const std::shared_ptr<AsyncQueue> &uiAsyncQueue) {
  const auto uiRuntime = std::make_shared<WorkletRuntime>(
      RuntimeData::uiRuntimeId,
      weak_from_this(),
      RuntimeData::RuntimeKind::UI,
      RuntimeData::uiRuntimeName,
      uiAsyncQueue,
      /*enableEventLoop*/ false);

  onRuntimeReady(RuntimeData::uiRuntimeId, uiRuntime);

  return uiRuntime;
}

uint64_t RuntimeManager::getNextRuntimeId() {
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
  return registry_.nextId();
#else
  return nextRuntimeId_.fetch_add(1, std::memory_order_relaxed);
#endif
}

void RuntimeManager::onRuntimeCreated(RuntimeData::RuntimeId runtimeId) {
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
  registry_.created(runtimeId);
#else
  std::unique_lock lock(weakRuntimesMutex_);
  weakRuntimes_.try_emplace(runtimeId);
#endif
}

void RuntimeManager::onRuntimeDestroyed(RuntimeData::RuntimeId runtimeId) {
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
  registry_.destroyed(runtimeId);
#else
  std::unique_lock lock(weakRuntimesMutex_);
  weakRuntimes_.erase(runtimeId);
#endif
}

void RuntimeManager::onRuntimeReady(const uint64_t runtimeId, const std::shared_ptr<WorkletRuntime> &workletRuntime) {
  std::unique_lock runtimeReadyLock(runtimeReadyMutex_);
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
  const bool found = registry_.ready(runtimeId, workletRuntime);
  react_native_assert(found && "[Worklets] onRuntimeReady called before onRuntimeCreated.");
  (void)found;
#else
  std::unique_lock lock(weakRuntimesMutex_);
  const auto it = weakRuntimes_.find(runtimeId);
  react_native_assert(it != weakRuntimes_.end() && "[Worklets] onRuntimeReady called before onRuntimeCreated.");
  if (it != weakRuntimes_.end()) {
    it->second = workletRuntime;
  }
#endif
}

} // namespace worklets
