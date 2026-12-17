#pragma once

#include <jsi/jsi.h>
#include <worklets/SharedItems/Serializable/SerializableObject.h>

#include <memory>
#include <optional>

namespace worklets {

class SerializableWorklet : public SerializableObject {
 public:
  SerializableWorklet(facebook::jsi::Runtime &rt, const facebook::jsi::Object &worklet);

  facebook::jsi::Value toJSValue(facebook::jsi::Runtime &rt) override;

 private:
  std::optional<double> workletHash_;
  std::shared_ptr<Serializable> closure_;
};

facebook::jsi::Value makeSerializableWorklet(
    facebook::jsi::Runtime &rt,
    const facebook::jsi::Object &object,
    const bool &shouldRetainRemote);

} // namespace worklets
