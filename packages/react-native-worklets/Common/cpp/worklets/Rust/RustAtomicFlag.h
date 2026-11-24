#pragma once

#include <memory>
#include <utility>

#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
struct WorkletsRustFlag;
namespace worklets {
// Preserve the protected flag interface consumed by platform schedulers while
// keeping all gate storage and atomic operations in Rust (no shadow state).
class RustAtomicFlag {
 public:
  explicit RustAtomicFlag(bool value = false);
  ~RustAtomicFlag();
  RustAtomicFlag(const RustAtomicFlag &) = delete;
  RustAtomicFlag &operator=(const RustAtomicFlag &) = delete;
  // Pins opaque Rust storage across callbacks that can release the adapter.
  RustAtomicFlag pin() const {
    return RustAtomicFlag(flag_);
  }
  bool load() const noexcept;
  void store(bool value) noexcept;
  bool exchange(bool value) noexcept;
  operator bool() const noexcept {
    return load();
  }
  bool operator=(bool value) noexcept {
    store(value);
    return value;
  }

 private:
  explicit RustAtomicFlag(std::shared_ptr<WorkletsRustFlag> flag) : flag_(std::move(flag)) {}
  std::shared_ptr<WorkletsRustFlag> flag_;
};
} // namespace worklets
#endif
