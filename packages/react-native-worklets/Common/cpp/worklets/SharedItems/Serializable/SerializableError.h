#pragma once

#include <jsi/jsi.h>
#include <worklets/Rust/RustNode.h>
#include <worklets/SharedItems/Serializable/Serializable.h>

#include <optional>
#include <string>

namespace worklets {

class SerializableError : public Serializable
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
    ,
                          public RustNodeProvider
#endif
{
 public:
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
  explicit SerializableError(RustNode node, RustNodeAdoptTag)
      : Serializable(ValueType::ErrorType), data_(std::move(node)) {}
  const RustNode *rustNodeForEmbedding() const noexcept override {
    return typeid(*this) == typeid(SerializableError) && data_.detachable() ? &data_ : nullptr;
  }
#endif
  SerializableError(const std::string &name, const std::string &message, const std::optional<std::string> &stack)
      : Serializable(ValueType::ErrorType),
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
        data_(RustNode::make(
            WORKLETS_NODE_ERROR,
            0,
            {name, message, stack.value_or("")},
            {},
            0,
            0,
            stack.has_value() ? 7 : 3)) {
  }
#else
        name_(name),
        message_(message),
        stack_(stack) {
  }
#endif

  facebook::jsi::Value toJSValue(facebook::jsi::Runtime &rt) override;

 protected:
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
  RustNode data_;
#else
  const std::string name_;
  const std::string message_;
  const std::optional<std::string> stack_;
#endif
};

facebook::jsi::Value makeSerializableError(
    facebook::jsi::Runtime &rt,
    const std::string &name,
    const std::string &message,
    const std::optional<std::string> &stack);

} // namespace worklets
