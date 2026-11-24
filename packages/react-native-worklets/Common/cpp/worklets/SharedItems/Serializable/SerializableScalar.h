#pragma once

#include <jsi/jsi.h>
#include <worklets/Rust/RustNode.h>
#include <worklets/SharedItems/Serializable/Serializable.h>

#include <cstddef>

namespace worklets {

class SerializableScalar : public Serializable
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
    ,
                           public RustNodeProvider
#endif
{
 public:
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
  explicit SerializableScalar(RustNode node, RustNodeAdoptTag)
      : Serializable(static_cast<ValueType>(node.view().kind)), data_(std::move(node)) {}
  const RustNode *rustNodeForEmbedding() const noexcept override {
    return typeid(*this) == typeid(SerializableScalar) && data_.detachable() ? &data_ : nullptr;
  }
#endif
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
  explicit SerializableScalar(double number)
      : Serializable(ValueType::NumberType),
        data_(RustNode::make(WORKLETS_NODE_NUMBER, RustNode::numberBits(number))) {}
  explicit SerializableScalar(bool boolean)
      : Serializable(ValueType::BooleanType), data_(RustNode::make(WORKLETS_NODE_BOOLEAN, boolean ? 1 : 0)) {}
  SerializableScalar() : Serializable(ValueType::UndefinedType) {}
  explicit SerializableScalar(std::nullptr_t)
      : Serializable(ValueType::NullType), data_(RustNode::make(WORKLETS_NODE_NULL)) {}
#else
  explicit SerializableScalar(double number) : Serializable(ValueType::NumberType) {
    data_.number = number;
  }
  explicit SerializableScalar(bool boolean) : Serializable(ValueType::BooleanType) {
    data_.boolean = boolean;
  }
  SerializableScalar() : Serializable(ValueType::UndefinedType) {}
  explicit SerializableScalar(std::nullptr_t) : Serializable(ValueType::NullType) {}

#endif
  facebook::jsi::Value toJSValue(facebook::jsi::Runtime &) override;

 protected:
  union Data {
    bool boolean;
    double number;
  };

 private:
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
  RustNode data_;
#else
  Data data_;
#endif
};

facebook::jsi::Value makeSerializableNumber(facebook::jsi::Runtime &rt, double number);

facebook::jsi::Value makeSerializableBoolean(facebook::jsi::Runtime &rt, bool boolean);

facebook::jsi::Value makeSerializableUndefined(facebook::jsi::Runtime &rt);

facebook::jsi::Value makeSerializableNull(facebook::jsi::Runtime &rt);

} // namespace worklets
