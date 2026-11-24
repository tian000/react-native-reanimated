#pragma once

#include <jsi/jsi.h>
#include <worklets/Rust/RustNode.h>
#include <worklets/SharedItems/Serializable/Serializable.h>

#include <cstdint>
#include <optional>
#include <string>

namespace worklets {

class SerializableBigInt : public Serializable
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
    ,
                           public RustNodeProvider
#endif
{
 public:
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
  explicit SerializableBigInt(RustNode node, RustNodeAdoptTag)
      : Serializable(ValueType::BigIntType), data_(std::move(node)) {}
  const RustNode *rustNodeForEmbedding() const noexcept override {
    return typeid(*this) == typeid(SerializableBigInt) && data_.detachable() ? &data_ : nullptr;
  }
#endif
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
  explicit SerializableBigInt(facebook::jsi::Runtime &rt, const facebook::jsi::BigInt &bigInt)
      : Serializable(ValueType::BigIntType), data_(snapshot(rt, bigInt)) {}
#else
  explicit SerializableBigInt(facebook::jsi::Runtime &rt, const facebook::jsi::BigInt &bigInt)
      : Serializable(ValueType::BigIntType) {
    if (bigInt.isInt64(rt)) {
      fastValue_ = bigInt.getInt64(rt);
    } else {
      slowValue_ = bigInt.toString(rt).utf8(rt);
    }
  }

#endif
  facebook::jsi::Value toJSValue(facebook::jsi::Runtime &rt) override;

 protected:
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
  static RustNode snapshot(facebook::jsi::Runtime &rt, const facebook::jsi::BigInt &bigInt) {
    if (bigInt.isInt64(rt)) {
      return RustNode::make(WORKLETS_NODE_BIGINT, static_cast<uint64_t>(bigInt.getInt64(rt)), {}, {}, 1);
    }
    return RustNode::make(WORKLETS_NODE_BIGINT, 0, {bigInt.toString(rt).utf8(rt)});
  }
  RustNode data_;
#else
  /**
   * This member is used only when the BigInt fits into int64_t range.
   */
  std::optional<int64_t> fastValue_{};
  std::string slowValue_{};
#endif
};

facebook::jsi::Value makeSerializableBigInt(facebook::jsi::Runtime &rt, const facebook::jsi::BigInt &bigint);

} // namespace worklets
