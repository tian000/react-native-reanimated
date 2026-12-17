#include <worklets/WorkletRuntime/BundleCodeCache.h>
#include <worklets/WorkletRuntime/RuntimeData.h>

#include <cstdint>
#include <new>
#include <string>
#include <utility>

using namespace facebook;

namespace worklets {

#ifndef NDEBUG
namespace {

void logBundleResolveError(jsi::Runtime &rt, double workletHash, const std::string &message) {
  auto consoleProp = rt.global().getProperty(rt, "console");
  if (!consoleProp.isObject()) {
    return;
  }
  auto errorProp = consoleProp.asObject(rt).getProperty(rt, "error");
  if (!errorProp.isObject()) {
    return;
  }
  auto errorObj = errorProp.asObject(rt);
  if (!errorObj.isFunction(rt)) {
    return;
  }
  errorObj.asFunction(rt).call(
      rt,
      "[Worklets] Unable to resolve worklet with hash " +
          std::to_string(static_cast<int64_t>(workletHash)) +
          ". Try reloading the app. Original error: " + message);
}

} // namespace
#endif // NDEBUG

RuntimeBundleCodeCache::~RuntimeBundleCodeCache() {
  clearRuntimeAware();
}

void RuntimeBundleCodeCache::clearWhileAlive() {
  codeCache_.clear();
  metroRequire_ = jsi::Value::undefined();
}

void RuntimeBundleCodeCache::clearEntriesWhileAlive() {
  codeCache_.clear();
}

void RuntimeBundleCodeCache::clearRuntimeAware() {
  if (codeCache_.empty() && metroRequire_.isUndefined()) {
    return;
  }
  runWhileOwnerLocked(owner_, [this](bool isAlive) {
    for (auto &[hash, val] : codeCache_) {
      if (!val.isUndefined()) {
        if (isAlive) {
          val.~Value();
        }
        new (&val) jsi::Value(jsi::Value::undefined());
      }
    }
    codeCache_.clear();
    if (!metroRequire_.isUndefined()) {
      if (isAlive) {
        metroRequire_.~Value();
      }
      new (&metroRequire_) jsi::Value(jsi::Value::undefined());
    }
  });
}

jsi::Value RuntimeBundleCodeCache::unpackWorklet(
    jsi::Runtime &rt,
    double workletHash,
    const std::shared_ptr<Serializable> &closure) {
  auto it = codeCache_.find(workletHash);
  if (it == codeCache_.end()) {
    if (metroRequire_.isUndefined()) [[unlikely]] {
      auto r = rt.global().getProperty(rt, "__r");
      if (!r.isObject() || !r.asObject(rt).isFunction(rt)) [[unlikely]] {
        throw jsi::JSError(rt, "[Worklets] Metro require `__r` is not available in Bundle Mode.");
      }
      metroRequire_ = std::move(r);
    }

#ifndef NDEBUG
    jsi::Value exportedWorklet;
    try {
      auto moduleExports = metroRequire_.getObject(rt).getFunction(rt).call(rt, workletHash);
      exportedWorklet = moduleExports.asObject(rt).getProperty(rt, "default");
    } catch (const jsi::JSError &e) {
      logBundleResolveError(rt, workletHash, e.getMessage());
      return jsi::Value::undefined();
    }
    auto [insertedIt, _] = codeCache_.emplace(workletHash, std::move(exportedWorklet));
    it = insertedIt;
#else
    auto moduleExports = metroRequire_.getObject(rt).getFunction(rt).call(rt, workletHash);
    auto exportedWorklet = moduleExports.asObject(rt).getProperty(rt, "default");
    auto [insertedIt, _] = codeCache_.emplace(workletHash, std::move(exportedWorklet));
    it = insertedIt;
#endif // NDEBUG
  }

  if (!closure) {
    // Closure-free Bundle Mode worklet: return cached exported function directly.
    return jsi::Value(rt, it->second);
  }

  // Copy the factory handle before materializing `closure`, because recursive
  // unpacking of nested worklets inside `closure` may insert into `codeCache_`
  // and rehash the map (invalidating `it`).
  jsi::Value factoryVal(rt, it->second);
  jsi::Value closureVal = closure->toJSValue(rt);

#ifndef NDEBUG
  try {
    return factoryVal.asObject(rt).asFunction(rt).call(rt, closureVal);
  } catch (const jsi::JSError &e) {
    logBundleResolveError(rt, workletHash, e.getMessage());
    return jsi::Value::undefined();
  }
#else
  return factoryVal.getObject(rt).getFunction(rt).call(rt, closureVal);
#endif // NDEBUG
}

std::shared_ptr<RuntimeBundleCodeCache> installBundleCodeCache(jsi::Runtime &rt, RuntimeIdentity owner) {
  auto cache = std::make_shared<RuntimeBundleCodeCache>(std::move(owner));
  rt.setRuntimeData(RuntimeData::bundleCodeCacheUUID, cache);
  return cache;
}

std::shared_ptr<RuntimeBundleCodeCache> findBundleCodeCache(jsi::Runtime &rt) {
  auto data = rt.getRuntimeData(RuntimeData::bundleCodeCacheUUID);
  if (!data) {
    return nullptr;
  }
  return std::static_pointer_cast<RuntimeBundleCodeCache>(std::move(data));
}

#ifndef NDEBUG
void clearBundleCodeCacheEntries(jsi::Runtime &rt) {
  if (auto cache = findBundleCodeCache(rt)) {
    cache->clearEntriesWhileAlive();
  }
}
#endif // NDEBUG

} // namespace worklets
