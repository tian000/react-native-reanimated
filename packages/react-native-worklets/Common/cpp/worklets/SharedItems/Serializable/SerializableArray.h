#pragma once

#include <jsi/jsi.h>
#include <worklets/Rust/RustNode.h>
#include <worklets/SharedItems/Serializable/Serializable.h>

#include <memory>
#include <vector>

namespace worklets {

class SerializableArray : public Serializable
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
    ,
                          public RustNodeProvider
#endif
{
 public:
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
  explicit SerializableArray(RustNode node, RustNodeAdoptTag)
      : Serializable(ValueType::ArrayType), data_(std::move(node)) {}
  const RustNode *rustNodeForEmbedding() const noexcept override {
    return typeid(*this) == typeid(SerializableArray) && data_.detachable() ? &data_ : nullptr;
  }
#endif
  SerializableArray(facebook::jsi::Runtime &rt, const facebook::jsi::Array &array);

  facebook::jsi::Value toJSValue(facebook::jsi::Runtime &rt) override;

  std::vector<facebook::jsi::Value> getJSIValueArr(facebook::jsi::Runtime &rt) {
    std::vector<facebook::jsi::Value> args;
    args.reserve(data_.size());
    for (size_t i = 0; i < data_.size(); ++i) {
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
      args.push_back(data_.childToJSValue(rt, i));
#else
      args.push_back(data_[i]->toJSValue(rt));
#endif
    }
    return args;
  }

#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
  [[nodiscard]] const RustNode &getList() const {
#else
  [[nodiscard]] const std::vector<std::shared_ptr<Serializable>> &getList() const {
#endif
    return data_;
  }

 protected:
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
  RustNode data_;
#else
  std::vector<std::shared_ptr<Serializable>> data_;
#endif
};

facebook::jsi::Value makeSerializableArray(
    facebook::jsi::Runtime &rt,
    const facebook::jsi::Array &array,
    const facebook::jsi::Value &shouldRetainRemote);

} // namespace worklets
