#pragma once

#include <jsi/jsi.h>
#include <worklets/Rust/RustNode.h>
#include <worklets/SharedItems/Serializable/Serializable.h>

#include <string>

namespace worklets {

class SerializableRegExp : public Serializable
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
    ,
                           public RustNodeProvider
#endif
{
 public:
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
  explicit SerializableRegExp(RustNode node, RustNodeAdoptTag)
      : Serializable(ValueType::RegExpType), data_(std::move(node)) {}
  const RustNode *rustNodeForEmbedding() const noexcept override {
    return typeid(*this) == typeid(SerializableRegExp) && data_.detachable() ? &data_ : nullptr;
  }
#endif
  SerializableRegExp(const std::string &pattern, const std::string &flags)
      : Serializable(ValueType::RegExpType),
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
        data_(RustNode::make(WORKLETS_NODE_REGEXP, 0, {pattern, flags})) {
  }
#else
        pattern_(pattern),
        flags_(flags) {
  }
#endif

  facebook::jsi::Value toJSValue(facebook::jsi::Runtime &rt) override;

 protected:
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
  RustNode data_;
#else
  const std::string pattern_;
  const std::string flags_;
#endif
};

facebook::jsi::Value
makeSerializableRegExp(facebook::jsi::Runtime &rt, const std::string &pattern, const std::string &flags);

} // namespace worklets
