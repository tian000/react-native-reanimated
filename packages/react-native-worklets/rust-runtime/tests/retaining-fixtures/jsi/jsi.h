#pragma once
// Engine-boundary fixture only; the retaining template and Rust metadata are
// production code. This cannot establish Hermes thread-safety or engine cost.
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <new>
#include <utility>

namespace worklets {
class RuntimeIdentity;
}
namespace facebook::jsi {
struct UUID {
  uint32_t a;
  uint16_t b;
  uint16_t c;
  uint16_t d;
  uint64_t e;
};
struct ICast {
  virtual ~ICast() = default;
};
struct Runtime {
  const worklets::RuntimeIdentity *identity{nullptr};
  std::recursive_mutex mutex;
  int id{0};
};
inline thread_local bool failCopy = false;
inline thread_local bool failMove = false;
struct Resource {
  std::function<void()> onDrop;
  ~Resource() {
    if (onDrop)
      onDrop();
  }
};
class Value {
 public:
  Value() = default;
  explicit Value(int number) : number_(number), undefined_(false) {}
  Value(int number, std::shared_ptr<Resource> resource)
      : resource_(std::move(resource)), number_(number), undefined_(false) {}
  Value(Runtime &, const Value &other) {
    if (std::exchange(failCopy, false))
      throw std::bad_alloc();
    resource_ = other.resource_;
    number_ = other.number_;
    undefined_ = other.undefined_;
  }
  Value(Value &&other) noexcept
      : resource_(std::move(other.resource_)), number_(other.number_), undefined_(other.undefined_) {
    other.undefined_ = true;
  }
  Value &operator=(Value &&other) {
    resource_ = std::move(other.resource_);
    number_ = other.number_;
    undefined_ = other.undefined_;
    other.undefined_ = true;
    // Real JSI move assignment is noexcept. This stronger fixture injects a
    // partial native write to exercise the reservation guard's rollback.
    if (std::exchange(failMove, false))
      throw std::bad_alloc();
    return *this;
  }
  static Value undefined() {
    return {};
  }
  bool isUndefined() const noexcept {
    return undefined_;
  }
  int asNumber() const noexcept {
    return number_;
  }

 private:
  std::shared_ptr<Resource> resource_;
  int number_{0};
  bool undefined_{true};
};
} // namespace facebook::jsi
