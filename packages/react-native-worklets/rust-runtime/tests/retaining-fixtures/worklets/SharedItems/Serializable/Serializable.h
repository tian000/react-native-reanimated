#pragma once
#include <jsi/jsi.h>
#include <worklets/WorkletRuntime/RuntimeIdentity.h>

namespace worklets {
class Serializable {
 public:
  virtual ~Serializable() = default;
  virtual facebook::jsi::Value toJSValue(facebook::jsi::Runtime &) = 0;
};
void retainingFixtureCleanup(const RuntimeIdentity &, facebook::jsi::Value &);
inline void cleanupRuntimeAware(const RuntimeIdentity &owner, facebook::jsi::Value &value) {
  if (!value.isUndefined()) {
    retainingFixtureCleanup(owner, value);
    value = facebook::jsi::Value::undefined();
  }
}
} // namespace worklets
