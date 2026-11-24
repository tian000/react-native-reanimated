#include <jsi/jsi.h>
#include <worklets/SharedItems/Serializable/SerializableRegExp.h>

#include <memory>
#include <string>

using namespace facebook;

namespace worklets {

jsi::Value SerializableRegExp::toJSValue(jsi::Runtime &rt) {
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
  return data_.toJSValue(rt);
#else
  return rt.global()
      .getPropertyAsFunction(rt, "RegExp")
      .callAsConstructor(rt, jsi::String::createFromUtf8(rt, pattern_), jsi::String::createFromUtf8(rt, flags_));
#endif
}

jsi::Value makeSerializableRegExp(jsi::Runtime &rt, const std::string &pattern, const std::string &flags) {
  auto serializable = std::make_shared<SerializableRegExp>(pattern, flags);
  return SerializableJSRef::newNativeStateObject(rt, serializable);
}

} // namespace worklets
