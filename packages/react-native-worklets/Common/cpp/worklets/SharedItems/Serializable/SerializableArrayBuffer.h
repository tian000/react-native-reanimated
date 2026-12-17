#pragma once

#include <jsi/jsi.h>
#include <worklets/SharedItems/Serializable/Serializable.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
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

class OwnedMutableBuffer final : public facebook::jsi::MutableBuffer {
 public:
  explicit OwnedMutableBuffer(std::vector<uint8_t> bytes) : bytes_(std::move(bytes)) {}

  OwnedMutableBuffer(const uint8_t *src, size_t len) {
    if (len > 0 && src != nullptr) {
      bytes_.assign(src, src + len);
    }
  }

  size_t size() const override {
    return bytes_.size();
  }

  uint8_t *data() override {
    return bytes_.data();
  }

  const std::vector<uint8_t> &bytes() const noexcept {
    return bytes_;
  }

  bool tryClaim() noexcept {
    bool expected = false;
    return claimed_.compare_exchange_strong(expected, true, std::memory_order_acq_rel);
  }

 private:
  std::vector<uint8_t> bytes_;
  std::atomic<bool> claimed_{false};
};

class SerializableArrayBuffer : public Serializable {
 public:
  SerializableArrayBuffer(
      facebook::jsi::Runtime &rt,
      const facebook::jsi::ArrayBuffer &arrayBuffer,
      std::optional<ArrayBufferMetadata> metadata = std::nullopt)
      : Serializable(ValueType::ArrayBufferType),
        metadata_(std::move(metadata)),
        buffer_(captureArrayBuffer(rt, arrayBuffer)) {}

  SerializableArrayBuffer(
      std::shared_ptr<OwnedMutableBuffer> buffer,
      std::optional<ArrayBufferMetadata> metadata = std::nullopt)
      : Serializable(ValueType::ArrayBufferType), metadata_(std::move(metadata)), buffer_(std::move(buffer)) {}

  facebook::jsi::Value toJSValue(facebook::jsi::Runtime &rt) override;

 protected:
  static std::shared_ptr<OwnedMutableBuffer> captureArrayBuffer(
      facebook::jsi::Runtime &rt,
      const facebook::jsi::ArrayBuffer &arrayBuffer) {
    const size_t len = arrayBuffer.size(rt);
    if (len == 0) {
      return std::make_shared<OwnedMutableBuffer>(std::vector<uint8_t>{});
    }
    return std::make_shared<OwnedMutableBuffer>(arrayBuffer.data(rt), len);
  }

  std::optional<ArrayBufferMetadata> metadata_;
  std::shared_ptr<OwnedMutableBuffer> buffer_;
};

facebook::jsi::Value makeSerializableArrayBuffer(
    facebook::jsi::Runtime &rt,
    const facebook::jsi::ArrayBuffer &arrayBuffer,
    std::optional<ArrayBufferMetadata> metadata = std::nullopt);

} // namespace worklets
