#pragma once

#include <jsi/jsi.h>
#include <worklets/Rust/RustNode.h>
#include <worklets/SharedItems/Serializable/Serializable.h>

#include <string>

namespace worklets {

class SerializableString : public Serializable
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
    ,
                           public RustNodeProvider
#endif
{
 public:
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
  explicit SerializableString(RustNode node, RustNodeAdoptTag)
      : Serializable(ValueType::StringType), data_(std::move(node)) {}
  const RustNode *rustNodeForEmbedding() const noexcept override {
    return typeid(*this) == typeid(SerializableString) && data_.detachable() ? &data_ : nullptr;
  }
#endif
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
  explicit SerializableString(const std::string &string)
      : Serializable(ValueType::StringType), data_(RustNode::make(WORKLETS_NODE_STRING, 0, {string})) {}
#else
  explicit SerializableString(const std::string &string) : Serializable(ValueType::StringType), data_(string) {}
#endif

  facebook::jsi::Value toJSValue(facebook::jsi::Runtime &rt) override;

 protected:
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
  RustNode data_;
#else
  const std::string data_;
#endif
};

facebook::jsi::Value makeSerializableString(facebook::jsi::Runtime &rt, const facebook::jsi::String &string);

} // namespace worklets
