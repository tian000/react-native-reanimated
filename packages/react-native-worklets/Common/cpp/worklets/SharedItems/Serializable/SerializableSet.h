#pragma once

#include <jsi/jsi.h>
#include <worklets/Rust/RustNode.h>
#include <worklets/SharedItems/Serializable/Serializable.h>

#include <memory>
#include <vector>

namespace worklets {

class SerializableSet : public Serializable
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
    ,
                        public RustNodeProvider
#endif
{
 public:
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
  explicit SerializableSet(RustNode node, RustNodeAdoptTag)
      : Serializable(ValueType::SetType), data_(std::move(node)) {}
  const RustNode *rustNodeForEmbedding() const noexcept override {
    return typeid(*this) == typeid(SerializableSet) && data_.detachable() ? &data_ : nullptr;
  }
#endif
  SerializableSet(facebook::jsi::Runtime &rt, const facebook::jsi::Array &values);

  facebook::jsi::Value toJSValue(facebook::jsi::Runtime &rt) override;

 protected:
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
  RustNode data_;
#else
  std::vector<std::shared_ptr<Serializable>> data_;
#endif
};

facebook::jsi::Value makeSerializableSet(facebook::jsi::Runtime &rt, const facebook::jsi::Array &values);

} // namespace worklets
