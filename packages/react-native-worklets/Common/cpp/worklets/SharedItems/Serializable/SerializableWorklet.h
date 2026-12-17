#pragma once

#include <jsi/jsi.h>
#include <worklets/SharedItems/Serializable/SerializableObject.h>

#include <memory>
#include <optional>

namespace worklets {

class SerializableWorklet : public SerializableObject {
 public:
  SerializableWorklet(facebook::jsi::Runtime &rt, const facebook::jsi::Object &worklet);

  SerializableWorklet(
      std::vector<std::pair<std::string, std::shared_ptr<Serializable>>> &&data,
      std::shared_ptr<facebook::jsi::NativeState> nativeState = nullptr)
      : SerializableObject(std::move(data), std::move(nativeState)) {
    valueType_ = ValueType::WorkletType;
    extractWorkletFields();
  }

  SerializableWorklet(
      facebook::jsi::Runtime &,
      std::vector<std::pair<std::string, std::shared_ptr<Serializable>>> &&data,
      std::shared_ptr<facebook::jsi::NativeState> nativeState = nullptr)
      : SerializableObject(std::move(data), std::move(nativeState)) {
    valueType_ = ValueType::WorkletType;
    extractWorkletFields();
  }

  facebook::jsi::Value toJSValue(facebook::jsi::Runtime &rt) override;

 private:
  void extractWorkletFields();

  std::optional<double> workletHash_;
  std::shared_ptr<Serializable> closure_;
};

facebook::jsi::Value makeSerializableWorklet(
    facebook::jsi::Runtime &rt,
    const facebook::jsi::Object &object,
    const bool &shouldRetainRemote);

} // namespace worklets
