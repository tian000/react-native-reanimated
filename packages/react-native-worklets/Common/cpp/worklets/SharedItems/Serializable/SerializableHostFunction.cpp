#include <jsi/jsi.h>
#include <worklets/SharedItems/Serializable/SerializableHostFunction.h>

#include <memory>
#include <string>

using namespace facebook;

namespace worklets {

jsi::Value SerializableHostFunction::toJSValue(jsi::Runtime &rt) {
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
  const auto name = *metadata_.text(0);
  const auto paramCount = static_cast<unsigned int>(metadata_.bits());
#else
  const auto &name = name_;
  const auto paramCount = paramCount_;
#endif
  return jsi::Function::createFromHostFunction(rt, jsi::PropNameID::forUtf8(rt, name), paramCount, hostFunction_);
}

jsi::Value makeSerializableHostFunction(
    jsi::Runtime &rt,
    const jsi::HostFunctionType &function,
    const std::string &name,
    unsigned int paramCount) {
  auto serializable = std::make_shared<SerializableHostFunction>(function, name, paramCount);
  return SerializableJSRef::newNativeStateObject(rt, serializable);
}

} // namespace worklets
