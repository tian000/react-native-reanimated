#include <worklets/SharedItems/SynchronizableFixed.h>

#include <bit>
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <type_traits>
#include <variant>

namespace worklets {
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
SynchronizableFixed::SynchronizableFixed(double value)
    : Synchronizable(true), value_(worklets_rust_fixed_new(0, std::bit_cast<uint64_t>(value))), isNumber_(true) {}
SynchronizableFixed::SynchronizableFixed(bool value)
    : Synchronizable(true), value_(worklets_rust_fixed_new(1, value ? 1 : 0)), isNumber_(false) {}
SynchronizableFixed::~SynchronizableFixed() {
  worklets_rust_fixed_release(value_);
}
#endif

std::shared_ptr<SynchronizableFixed> SynchronizableFixed::make(const SynchronizableFixedValue &initialValue) {
  return std::visit(
      [](const auto &alternative) { return std::make_shared<SynchronizableFixed>(alternative); }, initialValue);
}

SynchronizableValue SynchronizableFixed::getDirty() {
  return load();
}

SynchronizableValue SynchronizableFixed::getBlocking() {
  getBlockingBefore();
  auto value = load();
  getBlockingAfter();
  return value;
}

void SynchronizableFixed::setDirty(const SynchronizableFixedValue &value) {
  setDirtyBefore();
  const auto stored = store(value);
  setDirtyAfter();
  if (!stored) {
    throwTypeMismatch();
  }
}

void SynchronizableFixed::setBlocking(const std::shared_ptr<Serializable> &) {
  throw std::runtime_error("[Worklets] Fixed-type Synchronizable operates on plain values, not Serializables.");
}

void SynchronizableFixed::setBlocking(const SynchronizableFixedValue &value) {
  setBlockingBefore();
  const auto stored = store(value);
  setBlockingAfter();
  if (!stored) {
    throwTypeMismatch();
  }
}

#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
bool SynchronizableFixed::store(const SynchronizableFixedValue &value) {
  return std::visit(
      [this](const auto &alternative) {
        using T = std::decay_t<decltype(alternative)>;
        if constexpr (std::is_same_v<T, double>) {
          return worklets_rust_fixed_store(value_, 0, std::bit_cast<uint64_t>(alternative)) == 1;
        } else {
          return worklets_rust_fixed_store(value_, 1, alternative ? 1 : 0) == 1;
        }
      },
      value);
}
SynchronizableValue SynchronizableFixed::load() const {
  uint32_t kind;
  uint64_t bits;
  worklets_rust_fixed_load(value_, &kind, &bits);
  if (kind == 0)
    return std::bit_cast<double>(bits);
  return bits != 0;
}
#else
bool SynchronizableFixed::store(const SynchronizableFixedValue &value) {
  return std::visit(
      [](auto &atomic, const auto &alternative) {
        using TAtomic = std::decay_t<decltype(atomic)>;
        using TAlternative = std::decay_t<decltype(alternative)>;
        if constexpr (std::is_same_v<TAtomic, std::atomic<TAlternative>>) {
          atomic.store(alternative, std::memory_order_relaxed);
          return true;
        } else {
          return false;
        }
      },
      value_,
      value);
}

SynchronizableValue SynchronizableFixed::load() const {
  return std::visit(
      [](const auto &atomic) { return SynchronizableValue(atomic.load(std::memory_order_relaxed)); }, value_);
}

#endif

void SynchronizableFixed::throwTypeMismatch() const {
  throw std::runtime_error(
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
      isNumber_
#else
      std::holds_alternative<std::atomic<double>>(value_)
#endif
          ? "[Worklets] Expected a number for a fixed-type Synchronizable."
          : "[Worklets] Expected a boolean for a fixed-type Synchronizable.");
}

} // namespace worklets
