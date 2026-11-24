#include <worklets/Tools/FeatureFlags.h>

#include <string>
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
#include <worklets_rust_lifecycle.h>
#endif
#include <unordered_map>

namespace worklets {

#if !(defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE)
std::unordered_map<std::string, bool> DynamicFeatureFlags::flags_;
#endif

bool DynamicFeatureFlags::getFlag(const std::string &name) {
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
  return worklets_rust_feature_get(reinterpret_cast<const uint8_t *>(name.data()), name.size()) == 1;
#else
  return flags_.contains(name) && flags_[name];
#endif
}

void DynamicFeatureFlags::setFlag(const std::string &name, bool value) {
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
  worklets_rust_feature_set(reinterpret_cast<const uint8_t *>(name.data()), name.size(), value);
#else
  flags_[name] = value;
#endif
}

} // namespace worklets
