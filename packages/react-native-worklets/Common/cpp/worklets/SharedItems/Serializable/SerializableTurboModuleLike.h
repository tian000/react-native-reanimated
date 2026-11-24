#pragma once

#include <jsi/jsi.h>
#include <worklets/Rust/RustValue.h>
#include <worklets/SharedItems/Serializable/SerializableHostObject.h>
#include <worklets/SharedItems/Serializable/SerializableObject.h>

#include <memory>

namespace worklets {

class SerializableTurboModuleLike : public Serializable {
 public:
  SerializableTurboModuleLike(
      facebook::jsi::Runtime &rt,
      const facebook::jsi::Object &object,
      const std::shared_ptr<facebook::jsi::HostObject> &proto)
      : Serializable(ValueType::TurboModuleLikeType),
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
        metadata_(makeMetadata(rt, object, proto)) {
  }
#else
        proto_(std::make_unique<SerializableHostObject>(rt, proto)),
        properties_(std::make_unique<SerializableObject>(rt, object)) {
  }
#endif

  facebook::jsi::Value toJSValue(facebook::jsi::Runtime &rt) override;

 private:
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
  static RustValue makeMetadata(
      facebook::jsi::Runtime &rt,
      const facebook::jsi::Object &object,
      const std::shared_ptr<facebook::jsi::HostObject> &proto) {
    // Preserve original construction order and reverse member-destruction
    // order: Rust releases edges forward, so properties precede prototype.
    auto prototype = std::make_shared<SerializableHostObject>(rt, proto);
    auto properties = std::make_shared<SerializableObject>(rt, object);
    return RustValue(static_cast<uint32_t>(ValueType::TurboModuleLikeType), 0, {}, {properties, prototype});
  }
  // Opaque foreign edges (properties, prototype), never native graph dispatch.
  RustValue metadata_;
#else
  const std::unique_ptr<SerializableHostObject> proto_;
  const std::unique_ptr<SerializableObject> properties_;
#endif
};

facebook::jsi::Value makeSerializableTurboModuleLike(
    facebook::jsi::Runtime &rt,
    const facebook::jsi::Object &object,
    const std::shared_ptr<facebook::jsi::HostObject> &proto);

} // namespace worklets
