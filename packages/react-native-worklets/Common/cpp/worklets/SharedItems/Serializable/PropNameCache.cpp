#include <worklets/SharedItems/Serializable/PropNameCache.h>

#include <memory>
#include <string>
#include <string_view>
#include <utility>

using namespace facebook;

namespace worklets {

namespace {

constexpr jsi::UUID propNameCacheUUID{0x4a8e2c71, 0x9b3f, 0x4d12, 0x8e65, 0x3c91a7f42b08};
constexpr size_t kInitialBucketReserve = 128;

} // namespace

PropNameCache::PropNameCache() {
  cache_.reserve(kInitialBucketReserve);
}

std::shared_ptr<PropNameCache> PropNameCache::forRuntime(jsi::Runtime &rt) {
  if (auto data = rt.getRuntimeData(propNameCacheUUID)) [[likely]] {
    return std::static_pointer_cast<PropNameCache>(std::move(data));
  }
  auto cache = std::make_shared<PropNameCache>();
  rt.setRuntimeData(propNameCacheUUID, cache);
  return cache;
}

void PropNameCache::clearForRuntime(jsi::Runtime &rt) {
  if (auto data = rt.getRuntimeData(propNameCacheUUID)) {
    static_cast<PropNameCache *>(data.get())->clear();
    rt.setRuntimeData(propNameCacheUUID, nullptr);
  }
}

jsi::PropNameID PropNameCache::get(jsi::Runtime &rt, std::string_view key) {
  if (const auto it = cache_.find(key); it != cache_.end()) [[likely]] {
    return jsi::PropNameID(rt, it->second);
  }

  if (cache_.size() >= kMaxEntries) [[unlikely]] {
    cache_.clear();
  }

  std::string keyStr(key);
  auto propName = jsi::PropNameID::forUtf8(rt, keyStr);
  auto result = cache_.emplace(std::move(keyStr), std::move(propName));
  return jsi::PropNameID(rt, result.first->second);
}

} // namespace worklets
