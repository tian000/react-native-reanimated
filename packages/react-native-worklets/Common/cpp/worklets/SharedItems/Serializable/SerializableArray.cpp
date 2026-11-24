#include <jsi/jsi.h>
#include <worklets/SharedItems/Serializable/RetainingSerializable.h>
#include <worklets/SharedItems/Serializable/SerializableArray.h>

#include <memory>

using namespace facebook;

namespace worklets {

SerializableArray::SerializableArray(jsi::Runtime &rt, const jsi::Array &array) : Serializable(ValueType::ArrayType) {
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
  std::vector<std::shared_ptr<Serializable>> data;
#else
  auto &data = data_;
#endif
  auto size = array.size(rt);
  data.reserve(size);
  for (size_t i = 0; i < size; i++) {
    data.push_back(extractSerializableOrThrow(rt, array.getValueAtIndex(rt, i)));
  }
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
  data_ = RustNode::make(WORKLETS_NODE_ARRAY, 0, {}, data);
#endif
}

jsi::Value SerializableArray::toJSValue(jsi::Runtime &rt) {
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
  return data_.toJSValue(rt);
#else
  auto size = data_.size();
  auto ary = jsi::Array(rt, size);
  for (size_t i = 0; i < size; i++) {
    ary.setValueAtIndex(rt, i, data_[i]->toJSValue(rt));
  }
  return ary;
#endif
}

jsi::Value makeSerializableArray(jsi::Runtime &rt, const jsi::Array &array, const jsi::Value &shouldRetainRemote) {
  std::shared_ptr<Serializable> serializable;
  if (shouldRetainRemote.isBool() && shouldRetainRemote.getBool()) {
    serializable = std::make_shared<RetainingSerializable<SerializableArray>>(rt, array);
  } else {
    serializable = std::make_shared<SerializableArray>(rt, array);
  }
  return SerializableJSRef::newNativeStateObject(rt, serializable);
}

} // namespace worklets
