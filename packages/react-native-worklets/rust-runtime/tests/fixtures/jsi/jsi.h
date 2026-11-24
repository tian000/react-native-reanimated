#pragma once
// Test-only engine seam. Production adapter sources/headers and Rust are real.
#include <functional>
#include <memory>
#include <utility>
namespace facebook::jsi {
class Runtime {
 public:
  std::function<void()> checkpoint;
  virtual ~Runtime() = default;
  virtual bool drainMicrotasks(int = -1) {
    if (checkpoint)
      checkpoint();
    return true;
  }
};
class NativeState {
 public:
  virtual ~NativeState() = default;
};
struct FunctionState {
  std::function<void(double)> invoke;
  std::function<void()> drop;
  FunctionState(std::function<void(double)> f, std::function<void()> d) : invoke(std::move(f)), drop(std::move(d)) {}
  ~FunctionState() {
    if (drop)
      drop();
  }
};
class Function {
 public:
  Function() = default;
  Function(std::function<void(double)> f, std::function<void()> d)
      : state_(std::make_shared<FunctionState>(std::move(f), std::move(d))) {}
  void invoke(double time) const {
    if (state_)
      state_->invoke(time);
  }

 private:
  std::shared_ptr<FunctionState> state_;
};
class Object {
 public:
  Function asFunction(Runtime &) const {
    return {};
  }
};
class Value {
 public:
  Object asObject(Runtime &) const {
    return {};
  }
};
} // namespace facebook::jsi
