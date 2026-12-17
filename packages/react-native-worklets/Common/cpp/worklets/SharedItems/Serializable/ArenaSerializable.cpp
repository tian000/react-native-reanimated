#include <jsi/jsi.h>
#include <worklets/SharedItems/Serializable/ArenaSerializable.h>
#include <worklets/SharedItems/Serializable/SerializableArray.h>

#include <cstring>
#include <stdexcept>
#include <utility>

using namespace facebook;

namespace worklets {

namespace {

void defineOwnDataProperty(
    jsi::Runtime &rt,
    const jsi::Object &target,
    const ArenaString &key,
    jsi::Value value) {
  jsi::Object descriptor(rt);
  descriptor.setProperty(rt, "configurable", true);
  descriptor.setProperty(rt, "enumerable", true);
  descriptor.setProperty(rt, "writable", true);
  descriptor.setProperty(rt, "value", std::move(value));

  const auto objectCtor = rt.global().getPropertyAsObject(rt, "Object");
  const auto defineProperty = objectCtor.getPropertyAsFunction(rt, "defineProperty");
  defineProperty.call(
      rt,
      jsi::Value(rt, target),
      jsi::String::createFromUtf8(rt, reinterpret_cast<const uint8_t *>(key.data()), key.size()),
      std::move(descriptor));
}

} // namespace

jsi::Value ArenaSerializable::toJSValue(jsi::Runtime &rt) {
  return materializeNode(rt, root_);
}

std::vector<jsi::Value> ArenaSerializable::toJSIValueArray(jsi::Runtime &rt) const {
  if (root_.kind != ArenaNodeKind::Array) {
    throw std::runtime_error("[Worklets] Expected ArenaSerializable root to be an array.");
  }
  const auto &elements = arrays_[root_.payload.index].elements;
  std::vector<jsi::Value> args;
  args.reserve(elements.size());
  for (const auto &elem : elements) {
    args.push_back(materializeNode(rt, elem));
  }
  return args;
}

jsi::Value ArenaSerializable::materializeNode(jsi::Runtime &rt, const ArenaNode &node) const {
  switch (node.kind) {
    case ArenaNodeKind::Undefined:
      return jsi::Value::undefined();
    case ArenaNodeKind::Null:
      return jsi::Value::null();
    case ArenaNodeKind::Boolean:
      return jsi::Value(node.payload.boolean);
    case ArenaNodeKind::Number:
      return jsi::Value(node.payload.number);
    case ArenaNodeKind::String: {
      const auto &str = strings_[node.payload.index];
      return jsi::String::createFromUtf8(rt, reinterpret_cast<const uint8_t *>(str.data()), str.size());
    }
    case ArenaNodeKind::Array: {
      const auto &elements = arrays_[node.payload.index].elements;
      const size_t size = elements.size();
      auto arr = jsi::Array(rt, size);
      for (size_t i = 0; i < size; ++i) {
        arr.setValueAtIndex(rt, i, materializeNode(rt, elements[i]));
      }
      return arr;
    }
    case ArenaNodeKind::Object:
      return materializeObject(rt, objects_[node.payload.index]);
    case ArenaNodeKind::ArrayBuffer:
      return materializeBuffer(rt, buffers_[node.payload.index]);
    case ArenaNodeKind::External:
      return externals_[node.payload.index]->toJSValue(rt);
  }
  return jsi::Value::undefined();
}

jsi::Value ArenaSerializable::materializeObject(jsi::Runtime &rt, const ArenaObjectData &objData) const {
  auto obj = jsi::Object(rt);
  for (const auto &entry : objData.entries) {
    if (entry.key == "__proto__") [[unlikely]] {
      defineOwnDataProperty(rt, obj, entry.key, materializeNode(rt, entry.value));
    } else {
      obj.setProperty(
          rt,
          jsi::String::createFromUtf8(rt, reinterpret_cast<const uint8_t *>(entry.key.data()), entry.key.size()),
          materializeNode(rt, entry.value));
    }
  }
  if (objData.nativeStateIndex >= 0) {
    obj.setNativeState(rt, nativeStates_[static_cast<size_t>(objData.nativeStateIndex)]);
  }
  return obj;
}

jsi::Value ArenaSerializable::materializeBuffer(jsi::Runtime &rt, const ArenaBufferData &buf) const {
  const auto size = static_cast<int>(buf.bytes.size());
  auto arrayBuffer =
      rt.global().getPropertyAsFunction(rt, "ArrayBuffer").callAsConstructor(rt, size).getObject(rt).getArrayBuffer(rt);
  if (!buf.bytes.empty()) {
    std::memcpy(arrayBuffer.data(rt), buf.bytes.data(), buf.bytes.size());
  }
  if (!buf.hasViewMetadata) {
    return arrayBuffer;
  }

  auto constructor = rt.global().getPropertyAsFunction(rt, buf.viewTypeName.c_str());
  return constructor.callAsConstructor(
      rt, arrayBuffer, static_cast<double>(buf.byteOffset), static_cast<double>(buf.length));
}

std::shared_ptr<Serializable> extractSerializableArrayOrThrow(
    jsi::Runtime &rt,
    const jsi::Value &value,
    const std::string &errorMessage) {
  auto serializable = extractSerializableOrThrow(rt, value, errorMessage);
  if (serializable->valueType() != Serializable::ValueType::ArrayType) {
    throw std::runtime_error(errorMessage);
  }
  return serializable;
}

std::vector<jsi::Value> toJSIValueArray(
    jsi::Runtime &rt,
    const std::shared_ptr<Serializable> &serializable) {
  if (auto *arena = dynamic_cast<ArenaSerializable *>(serializable.get())) {
    return arena->toJSIValueArray(rt);
  }
  if (auto *arr = dynamic_cast<SerializableArray *>(serializable.get())) {
    return arr->getJSIValueArr(rt);
  }
  throw std::runtime_error("[Worklets] Expecting a serializable array.");
}

} // namespace worklets
