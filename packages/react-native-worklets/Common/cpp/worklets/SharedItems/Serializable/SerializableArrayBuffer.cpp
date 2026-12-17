#include <jsi/jsi.h>
#include <worklets/SharedItems/Serializable/SerializableArrayBuffer.h>

#include <memory>
#include <optional>
#include <utility>

using namespace facebook;

namespace worklets {

jsi::Value SerializableArrayBuffer::toJSValue(jsi::Runtime &rt) {
  std::shared_ptr<jsi::MutableBuffer> targetBuffer;
  if (buffer_->tryClaim()) {
    targetBuffer = buffer_;
  } else {
    targetBuffer = std::make_shared<OwnedMutableBuffer>(buffer_->bytes());
  }

  jsi::ArrayBuffer arrayBuffer(rt, std::move(targetBuffer));
  if (!metadata_.has_value()) {
    return arrayBuffer;
  }

  auto constructor = rt.global().getPropertyAsFunction(rt, metadata_->typeName.c_str());
  return constructor.callAsConstructor(
      rt, std::move(arrayBuffer), static_cast<double>(metadata_->byteOffset), static_cast<double>(metadata_->length));
}

jsi::Value makeSerializableArrayBuffer(
    jsi::Runtime &rt,
    const jsi::ArrayBuffer &arrayBuffer,
    std::optional<ArrayBufferMetadata> metadata) {
  auto serializable = std::make_shared<SerializableArrayBuffer>(rt, arrayBuffer, std::move(metadata));
  return SerializableJSRef::newNativeStateObject(rt, serializable);
}

} // namespace worklets
