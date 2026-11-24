#include <worklets/SharedItems/SynchronizableDynamic.h>

#include <atomic>
#include <memory>
#include <stdexcept>

namespace worklets {
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
namespace {
using SerializableOwner = std::shared_ptr<Serializable>;
void cloneSerializableOwner(uintptr_t context, uintptr_t output) noexcept {
  *reinterpret_cast<SerializableOwner *>(output) = *reinterpret_cast<SerializableOwner *>(context);
}
void dropSerializableOwner(uintptr_t context) noexcept {
  delete reinterpret_cast<SerializableOwner *>(context);
}
SerializableOwner loadSerializableOwner(WorkletsRustDynamic *slot) {
  SerializableOwner value;
  worklets_rust_dynamic_load(slot, reinterpret_cast<uintptr_t>(&value));
  return value;
}
} // namespace
SynchronizableDynamic::SynchronizableDynamic(const SerializableOwner &value)
    : Synchronizable(false),
      value_(worklets_rust_dynamic_new(
          reinterpret_cast<uintptr_t>(new SerializableOwner(value)),
          cloneSerializableOwner,
          dropSerializableOwner)) {}
SynchronizableDynamic::~SynchronizableDynamic() {
  worklets_rust_dynamic_release(value_);
}
#endif

SynchronizableValue SynchronizableDynamic::getDirty() {
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
  return loadSerializableOwner(value_);
#else
  return std::atomic_load(&value_);
#endif
}

SynchronizableValue SynchronizableDynamic::getBlocking() {
  getBlockingBefore();
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
  auto value = loadSerializableOwner(value_);
#else
  auto value = std::atomic_load(&value_);
#endif
  getBlockingAfter();
  return value;
}

void SynchronizableDynamic::setDirty(const SynchronizableFixedValue &) {
  throw std::runtime_error(
      "[Worklets] Cannot invoke setDirty on a dynamic-type Synchronizable. "
      "Use setBlocking with a Serializable value instead.");
}

void SynchronizableDynamic::setBlocking(const std::shared_ptr<Serializable> &value) {
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
  // Dropping a replaced graph can reenter and release its owner.
  const auto lifetime = shared_from_this();
  auto cookie = std::make_unique<SerializableOwner>(value);
  setBlockingBefore();
  worklets_rust_dynamic_store(value_, reinterpret_cast<uintptr_t>(cookie.release()));
#else
  setBlockingBefore();
  std::atomic_store(&value_, value);
#endif
  setBlockingAfter();
}

void SynchronizableDynamic::setBlocking(const SynchronizableFixedValue &) {
  throw std::runtime_error("[Worklets] Dynamic-type Synchronizable operates on Serializables, not plain values.");
}

} // namespace worklets
