#pragma once

#include <jsi/jsi.h>
#include <worklets/Rust/RustNode.h>
#include <worklets/SharedItems/Serializable/Serializable.h>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace worklets {

struct ArrayBufferMetadata {
  std::string typeName;
  size_t byteOffset;
  size_t length;
};

class SerializableArrayBuffer : public Serializable
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
    ,
                                public RustNodeProvider
#endif
{
 public:
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
  explicit SerializableArrayBuffer(RustNode node, RustNodeAdoptTag)
      : Serializable(ValueType::ArrayBufferType), data_(std::move(node)) {}
  const RustNode *rustNodeForEmbedding() const noexcept override {
    return typeid(*this) == typeid(SerializableArrayBuffer) && data_.detachable() ? &data_ : nullptr;
  }
#endif
  SerializableArrayBuffer(
      facebook::jsi::Runtime &rt,
      const facebook::jsi::ArrayBuffer &arrayBuffer,
      std::optional<ArrayBufferMetadata> metadata = std::nullopt)
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
      : Serializable(ValueType::ArrayBufferType),
        data_(RustNode::bytes(
            arrayBuffer.data(rt),
            arrayBuffer.size(rt),
            metadata ? &metadata->typeName : nullptr,
            metadata ? metadata->byteOffset : 0,
            metadata ? metadata->length : 0)){}
#else
      : Serializable(ValueType::ArrayBufferType),
        metadata_(std::move(metadata)),
        data_(arrayBuffer.data(rt), arrayBuffer.data(rt) + arrayBuffer.size(rt)) {
  }
#endif

        facebook::jsi::Value toJSValue(facebook::jsi::Runtime & rt) override;

 protected:
#if !(defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE)
  std::optional<ArrayBufferMetadata> metadata_;
#endif
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
  RustNode data_;
#else
  std::vector<uint8_t> data_;
#endif
};

facebook::jsi::Value makeSerializableArrayBuffer(
    facebook::jsi::Runtime &rt,
    const facebook::jsi::ArrayBuffer &arrayBuffer,
    std::optional<ArrayBufferMetadata> metadata = std::nullopt);

} // namespace worklets
