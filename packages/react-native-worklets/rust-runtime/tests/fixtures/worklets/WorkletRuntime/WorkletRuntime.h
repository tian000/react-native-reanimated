#pragma once
#include <jsi/jsi.h>
namespace worklets {
namespace jsi = facebook::jsi;
class WorkletRuntime {
 public:
  template <typename F>
  void runSync(F &&f) {
    f(runtime_);
  }
  void runSyncAndDiscard(const jsi::Function &f, double time) {
    f.invoke(time);
  }

 private:
  jsi::Runtime runtime_;
};
} // namespace worklets
