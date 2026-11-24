#pragma once

#include <worklets/SharedItems/Synchronizable.h>

#include <atomic>
#include <memory>
#include <type_traits>
#include <variant>

namespace worklets {

class SynchronizableFixed final : public Synchronizable {
 public:
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
  explicit SynchronizableFixed(double value);
  explicit SynchronizableFixed(bool value);
  ~SynchronizableFixed() override;
#else
  explicit SynchronizableFixed(double value)
      : Synchronizable(true), value_(std::in_place_type<std::atomic<double>>, value) {}

  explicit SynchronizableFixed(bool value)
      : Synchronizable(true), value_(std::in_place_type<std::atomic<bool>>, value) {}

#endif

  template <
      typename TInteger,
      typename = std::enable_if_t<std::is_integral_v<TInteger> && !std::is_same_v<TInteger, bool>>>
  explicit SynchronizableFixed(TInteger value) = delete;

  static std::shared_ptr<SynchronizableFixed> make(const SynchronizableFixedValue &initialValue);

  SynchronizableValue getDirty() override;

  SynchronizableValue getBlocking() override;

  void setDirty(const SynchronizableFixedValue &value) override;

  void setBlocking(const std::shared_ptr<Serializable> &value) override;

  void setBlocking(const SynchronizableFixedValue &value) override;

 private:
  bool store(const SynchronizableFixedValue &value);
  SynchronizableValue load() const;
  [[noreturn]] void throwTypeMismatch() const;

#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
  WorkletsRustFixed *value_;
  const bool isNumber_;
#else
  std::variant<std::atomic<double>, std::atomic<bool>> value_;
#endif
};

static_assert(std::atomic<double>::is_always_lock_free);
static_assert(std::atomic<bool>::is_always_lock_free);

} // namespace worklets
