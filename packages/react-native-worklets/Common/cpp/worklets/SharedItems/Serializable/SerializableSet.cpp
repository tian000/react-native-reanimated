#include <jsi/jsi.h>
#include <worklets/SharedItems/Serializable/SerializableSet.h>

#include <memory>
#include <utility>

using namespace facebook;

namespace worklets {

SerializableSet::SerializableSet(jsi::Runtime &rt, const jsi::Array &values) : Serializable(ValueType::SetType) {
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
  std::vector<std::shared_ptr<Serializable>> data;
#else
  auto &data = data_;
#endif
  auto size = values.size(rt);
  data.reserve(size);
  for (size_t i = 0; i < size; i++) {
    data.push_back(extractSerializableOrThrow(rt, values.getValueAtIndex(rt, i)));
  }
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
  data_ = RustNode::make(WORKLETS_NODE_SET, 0, {}, data);
#endif
}

jsi::Value SerializableSet::toJSValue(jsi::Runtime &rt) {
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
  return data_.toJSValue(rt);
#else
  const auto values = jsi::Array(rt, data_.size());
  for (size_t i = 0, size = data_.size(); i < size; i++) {
    values.setValueAtIndex(rt, i, data_[i]->toJSValue(rt));
  }

  const auto &global = rt.global();
  auto set = global.getPropertyAsFunction(rt, "Set").callAsConstructor(rt, std::move(values));

  return set;
#endif
}

jsi::Value makeSerializableSet(jsi::Runtime &rt, const jsi::Array &values) {
  auto serializable = std::make_shared<SerializableSet>(rt, values);
  return SerializableJSRef::newNativeStateObject(rt, serializable);
}

} // namespace worklets
