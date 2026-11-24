#pragma once

#include <jsi/jsi.h>
#include <worklets/Rust/RustNode.h>
#include <worklets/SharedItems/Serializable/Serializable.h>

#include <memory>
#include <utility>
#include <vector>

namespace worklets {

class SerializableMap : public Serializable
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
    ,
                        public RustNodeProvider
#endif
{
 public:
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
  explicit SerializableMap(RustNode node, RustNodeAdoptTag)
      : Serializable(ValueType::MapType), data_(std::move(node)) {}
  const RustNode *rustNodeForEmbedding() const noexcept override {
    return typeid(*this) == typeid(SerializableMap) && data_.detachable() ? &data_ : nullptr;
  }
#endif
  SerializableMap(facebook::jsi::Runtime &rt, const facebook::jsi::Array &keys, const facebook::jsi::Array &values);

  facebook::jsi::Value toJSValue(facebook::jsi::Runtime &rt) override;

 protected:
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
  RustNode data_;
#else
  std::vector<std::pair<std::shared_ptr<Serializable>, std::shared_ptr<Serializable>>> data_;
#endif
};

facebook::jsi::Value
makeSerializableMap(facebook::jsi::Runtime &rt, const facebook::jsi::Array &keys, const facebook::jsi::Array &values);

} // namespace worklets
