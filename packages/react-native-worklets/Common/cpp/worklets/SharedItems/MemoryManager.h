#pragma once

#include <jsi/jsi.h>
#include <worklets/Compat/ReactNativeDebug.h>
#include <worklets/Rust/RustStorage.h>
#include <worklets/Rust/RustValue.h>
#include <worklets/SharedItems/Serializable/CustomSerializable.h>
#include <worklets/SharedItems/Serializable/Serializable.h>
#include <worklets/WorkletRuntime/WorkletRuntime.h>

#include <memory>
#include <mutex>
#include <vector>

namespace worklets {
class MemoryManager {
 public:
  void loadAllCustomSerializables(const std::shared_ptr<WorkletRuntime> &workletRuntime);

  void loadCustomSerializable(const std::shared_ptr<WorkletRuntime> &workletRuntime, const SerializationData &data);

  void registerCustomSerializable(const SerializationData &data);

 private:
  static jsi::Array getCustomSerializationRegistry(jsi::Runtime &rt);

  void loadCustomSerializable(jsi::Runtime &runtime, const jsi::Array &registry, const SerializationData &data);

  std::mutex customSerializationDataMutex_;
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
  RustStorage<RustValue> customSerializationData_;
#else
  std::vector<SerializationData> customSerializationData_;
#endif
};
} // namespace worklets
