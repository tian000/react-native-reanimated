#include <jsi/jsi.h>
#include <worklets/SharedItems/Serializable/RetainingSerializable.h>
#include <worklets/SharedItems/Serializable/SerializableObject.h>

#include <memory>
#include <string>
#include <utility>

using namespace facebook;

namespace worklets {

#if !(defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE)
namespace {

void defineOwnDataProperty(jsi::Runtime &rt, const jsi::Object &target, const std::string &key, jsi::Value value) {
  jsi::Object descriptor(rt);
  descriptor.setProperty(rt, "configurable", true);
  descriptor.setProperty(rt, "enumerable", true);
  descriptor.setProperty(rt, "writable", true);
  descriptor.setProperty(rt, "value", std::move(value));

  const auto objectCtor = rt.global().getPropertyAsObject(rt, "Object");
  const auto defineProperty = objectCtor.getPropertyAsFunction(rt, "defineProperty");
  defineProperty.call(rt, jsi::Value(rt, target), jsi::String::createFromUtf8(rt, key), std::move(descriptor));
}

} // namespace
#endif

SerializableObject::SerializableObject(jsi::Runtime &rt, const jsi::Object &object)
    : Serializable(ValueType::ObjectType) {
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
  std::vector<std::pair<std::string, std::shared_ptr<Serializable>>> data;
#else
  auto &data = data_;
#endif
  auto propertyNames = object.getPropertyNames(rt);
  auto size = propertyNames.size(rt);
  data.reserve(size);
  for (size_t i = 0; i < size; i++) {
    auto key = propertyNames.getValueAtIndex(rt, i).asString(rt);
    auto value = extractSerializableOrThrow(rt, object.getProperty(rt, key));
    data.emplace_back(key.utf8(rt), value);
  }
  if (object.hasNativeState(rt)) {
    nativeState_ = object.getNativeState(rt);
  }
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
  data_ = RustNode::object(data);
#endif
}

SerializableObject::SerializableObject(jsi::Runtime &rt, const jsi::Object &object, const jsi::Value &nativeStateSource)
    : SerializableObject(rt, object) {
  if (nativeStateSource.isObject() && nativeStateSource.asObject(rt).hasNativeState(rt)) {
    nativeState_ = nativeStateSource.asObject(rt).getNativeState(rt);
  }
}

bool SerializableObject::hasProperty(const std::string &key) const {
  for (size_t i = 0; i < data_.size(); ++i) {
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
    if (*data_.text(i) == key) {
      return true;
    }
#else
    if (data_[i].first == key) {
      return true;
    }
#endif
  }
  return false;
}

jsi::Value SerializableObject::toJSValue(jsi::Runtime &rt) {
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
  auto obj = data_.toJSValue(rt).asObject(rt);
  if (nativeState_ != nullptr) {
    obj.setNativeState(rt, nativeState_);
  }
  return obj;
#else
  auto obj = jsi::Object(rt);
  for (size_t index = 0; index < data_.size(); ++index) {
    const auto &i = data_[index];
    if (i.first == "__proto__") [[unlikely]] {
      defineOwnDataProperty(rt, obj, i.first, i.second->toJSValue(rt));
    } else {
      obj.setProperty(rt, jsi::String::createFromUtf8(rt, i.first), i.second->toJSValue(rt));
    }
  }
  if (nativeState_ != nullptr) {
    obj.setNativeState(rt, nativeState_);
  }
  return obj;
#endif
}

jsi::Value makeSerializableObject(
    jsi::Runtime &rt,
    jsi::Object object,
    bool shouldRetainRemote,
    const jsi::Value &nativeStateSource) {
  std::shared_ptr<Serializable> serializable;
  if (shouldRetainRemote) {
    serializable = std::make_shared<RetainingSerializable<SerializableObject>>(rt, object, nativeStateSource);
  } else {
    serializable = std::make_shared<SerializableObject>(rt, object, nativeStateSource);
  }
  return SerializableJSRef::newNativeStateObject(rt, serializable);
}

} // namespace worklets
