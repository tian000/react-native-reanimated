#pragma once

#include <jsi/jsi.h>
#include <worklets/Rust/RustValue.h>
#include <worklets/SharedItems/Serializable/SerializableWorklet.h>

#include <memory>

namespace worklets {

facebook::jsi::Function getCustomSerializableUnpacker(facebook::jsi::Runtime &rt);

class CustomSerializable : public Serializable {
 public:
  CustomSerializable(std::shared_ptr<Serializable> data, const int typeId)
      : Serializable(ValueType::CustomType),
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
        metadata_(static_cast<uint32_t>(ValueType::CustomType), RustValue::numberBits(typeId), {}, {data}) {
  }
#else
        data_(std::move(data)),
        typeId_(typeId) {
  }
#endif

  facebook::jsi::Value toJSValue(facebook::jsi::Runtime &rt) override;

 private:
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
  // Signed int typeId is exactly representable in the numeric bits slot.
  // Child remains an opaque C++ Serializable owner, not native graph dispatch.
  RustValue metadata_;
#else
  const std::shared_ptr<Serializable> data_;
  const int typeId_;
#endif
};

struct SerializationData {
  std::shared_ptr<SerializableWorklet> determine;
  std::shared_ptr<SerializableWorklet> pack;
  std::shared_ptr<SerializableWorklet> unpack;
  int typeId;
};

facebook::jsi::Value makeCustomSerializable(facebook::jsi::Runtime &rt, const facebook::jsi::Value &data, int typeId);

} // namespace worklets
