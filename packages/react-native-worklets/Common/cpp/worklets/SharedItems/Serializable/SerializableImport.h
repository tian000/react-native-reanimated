#pragma once

#include <jsi/jsi.h>
#include <worklets/Rust/RustValue.h>
#include <worklets/SharedItems/Serializable/Serializable.h>

#include <string>

namespace worklets {

class SerializableImport : public Serializable {
 public:
  SerializableImport(facebook::jsi::Runtime &rt, const double source, const facebook::jsi::String &imported)
      : Serializable(ValueType::ImportType),
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
        metadata_(static_cast<uint32_t>(ValueType::ImportType), RustValue::numberBits(source), {imported.utf8(rt)}) {
  }
#else
        source_(source),
        imported_(imported.utf8(rt)) {
  }
#endif

  facebook::jsi::Value toJSValue(facebook::jsi::Runtime &rt) override;

 protected:
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
  // Adapter metadata, not a native graph-dispatch node.
  RustValue metadata_;
#else
  const double source_;
  const std::string imported_;
#endif
};

facebook::jsi::Value
makeSerializableImport(facebook::jsi::Runtime &rt, double source, const facebook::jsi::String &imported);

} // namespace worklets
