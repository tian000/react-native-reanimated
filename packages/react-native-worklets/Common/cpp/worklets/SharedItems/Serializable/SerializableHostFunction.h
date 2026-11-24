#pragma once

#include <jsi/jsi.h>
#include <worklets/Rust/RustValue.h>
#include <worklets/SharedItems/Serializable/Serializable.h>

#include <string>

namespace worklets {

class SerializableHostFunction : public Serializable {
 public:
  SerializableHostFunction(
      const facebook::jsi::HostFunctionType &function,
      const std::string &name,
      unsigned int paramCount)
      : Serializable(ValueType::HostFunctionType),
        hostFunction_(function),
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
        metadata_(static_cast<uint32_t>(ValueType::HostFunctionType), paramCount, {name}) {
  }
#else
        name_(name),
        paramCount_(paramCount) {
  }
#endif

  facebook::jsi::Value toJSValue(facebook::jsi::Runtime &rt) override;

 protected:
  const facebook::jsi::HostFunctionType hostFunction_;
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
  // Function remains a C++ bridge; this is metadata, not native dispatch.
  RustValue metadata_;
#else
  const std::string name_;
  const unsigned int paramCount_;
#endif
};

facebook::jsi::Value makeSerializableHostFunction(
    facebook::jsi::Runtime &rt,
    const facebook::jsi::HostFunctionType &function,
    const std::string &name,
    unsigned int paramCount);

} // namespace worklets
