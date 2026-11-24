#pragma once

#include <jsi/jsi.h>
#include <worklets/Rust/RustNode.h>
#include <worklets/SharedItems/Serializable/Serializable.h>

#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace worklets {

class SerializableObject : public Serializable
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
    ,
                           public RustNodeProvider
#endif
{
 public:
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
  explicit SerializableObject(RustNode node, RustNodeAdoptTag)
      : Serializable(ValueType::ObjectType), data_(std::move(node)) {}
  const RustNode *rustNodeForEmbedding() const noexcept override {
    return typeid(*this) == typeid(SerializableObject) && data_.detachable() && nativeState_ == nullptr ? &data_
                                                                                                        : nullptr;
  }
#endif
  SerializableObject(facebook::jsi::Runtime &rt, const facebook::jsi::Object &object);

  SerializableObject(
      facebook::jsi::Runtime &rt,
      const facebook::jsi::Object &object,
      const facebook::jsi::Value &nativeStateSource);

  facebook::jsi::Value toJSValue(facebook::jsi::Runtime &rt) override;

 protected:
  bool hasProperty(const std::string &key) const;
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
  RustNode data_;
#else
  std::vector<std::pair<std::string, std::shared_ptr<Serializable>>> data_;
#endif
  std::shared_ptr<facebook::jsi::NativeState> nativeState_;
};

facebook::jsi::Value makeSerializableObject(
    facebook::jsi::Runtime &rt,
    facebook::jsi::Object object,
    bool shouldRetainRemote,
    const facebook::jsi::Value &nativeStateSource);

} // namespace worklets
