#pragma once

#include <jsi/jsi.h>

#include <cstddef>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>

namespace worklets {

struct TransparentStringHash {
  using is_transparent = void;

  [[nodiscard]] size_t operator()(std::string_view sv) const noexcept {
    return std::hash<std::string_view>{}(sv);
  }

  [[nodiscard]] size_t operator()(const std::string &s) const noexcept {
    return std::hash<std::string_view>{}(s);
  }

  [[nodiscard]] size_t operator()(const char *s) const noexcept {
    return std::hash<std::string_view>{}(s);
  }
};

/**
 * Per-runtime interning cache for jsi::PropNameID.
 *
 * Attached to each jsi::Runtime via Runtime::setRuntimeData so that decorated
 * runtimes (LockableRuntime -> WorkletHermesRuntime -> HermesRuntime) resolve
 * to the same underlying cache, and destruction is tied to runtime teardown.
 */
class PropNameCache {
 public:
  static constexpr size_t kMaxEntries = 4096;

  PropNameCache();

  PropNameCache(const PropNameCache &) = delete;
  PropNameCache &operator=(const PropNameCache &) = delete;
  PropNameCache(PropNameCache &&) = delete;
  PropNameCache &operator=(PropNameCache &&) = delete;

  [[nodiscard]] static std::shared_ptr<PropNameCache> forRuntime(facebook::jsi::Runtime &rt);

  static void clearForRuntime(facebook::jsi::Runtime &rt);

  /**
   * Returns a jsi::PropNameID by value (copied via jsi::PropNameID(rt, cached))
   * so rehash or overflow clear during recursive hydration cannot invalidate
   * the caller's handle.
   */
  [[nodiscard]] facebook::jsi::PropNameID get(facebook::jsi::Runtime &rt, std::string_view key);

  void clear() noexcept {
    cache_.clear();
  }

  [[nodiscard]] size_t size() const noexcept {
    return cache_.size();
  }

 private:
  std::unordered_map<std::string, facebook::jsi::PropNameID, TransparentStringHash, std::equal_to<>> cache_;
};

} // namespace worklets
