// Real Rust-linked UIScheduler regression. Compile UIScheduler.cpp and this
// file with -DWORKLETS_RUST_PROTOTYPE=1 and libworklets_rust_runtime.a.
// Also compiles/runs flag-off with no Rust archive, checking baseline parity.
#include <worklets/Tools/UIScheduler.h>
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
#include <worklets_rust_batching.h>
#endif

#include <array>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <memory>
#include <stdexcept>
#include <thread>
#include <vector>

namespace {
void check(bool condition) {
  if (!condition) {
    std::abort();
  }
}
class Scheduler final : public worklets::UIScheduler {
 public:
  bool draining() const {
    return drainingUI_;
  }
  void markScheduled() {
    scheduledOnUI_ = true;
  }
  bool scheduled() const {
    return scheduledOnUI_;
  }
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
  void checkFlagFacade() {
    scheduledOnUI_.store(false);
    check(!scheduledOnUI_.load());
    check(!scheduledOnUI_.exchange(true));
    check(scheduledOnUI_.exchange(false));
  }
#endif
 private:
  bool queryIsOnUIThread() const override {
    return true;
  }
};
struct OnDestroy {
  std::function<void()> callback;
  explicit OnDestroy(std::function<void()> value) : callback(std::move(value)) {}
  ~OnDestroy() {
    callback();
  }
};
void reentrantDrain() {
  Scheduler s;
  std::vector<int> order;
  s.scheduleOnUI([&] {
    order.push_back(1);
    s.scheduleOnUI([&] { order.push_back(4); });
    s.triggerUI();
    order.push_back(2);
  });
  s.scheduleOnUI([&] { order.push_back(3); });
  s.markScheduled();
  s.triggerUI();
  check((order == std::vector<int>{1, 2, 3, 4}));
  check(!s.draining() && !s.scheduled());
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
  s.checkFlagFacade();
#endif
}
void exceptionResetsDrainButRetainsPendingJobs() {
  Scheduler s;
  int calls = 0;
  s.scheduleOnUI([] { throw std::runtime_error("expected"); });
  s.scheduleOnUI([&] { ++calls; });
  bool threw = false;
  try {
    s.triggerUI();
  } catch (const std::runtime_error &) {
    threw = true;
  }
  check(threw && !s.draining() && calls == 0);
  s.triggerUI();
  check(calls == 1 && !s.draining());
}
void destructorReentrantEnqueueStaysInSameDrain() {
  Scheduler s;
  int calls = 0;
  auto witness = std::make_shared<OnDestroy>([&] { s.scheduleOnUI([&] { ++calls; }); });
  s.scheduleOnUI([witness = std::move(witness), padding = std::array<char, 128>{}] { static_cast<void>(padding); });
  s.triggerUI();
  check(calls == 1);
}
void pendingDestructionAndProducerOrdering() {
  int drops = 0;
  {
    Scheduler s;
    auto witness = std::make_shared<OnDestroy>([&] { ++drops; });
    s.scheduleOnUI([witness = std::move(witness)] {});
  }
  check(drops == 1);
  Scheduler s;
  std::array<int, 4> counts{};
  std::vector<std::thread> producers;
  for (int p = 0; p < 4; ++p) {
    producers.emplace_back([&, p] {
      for (int i = 0; i < 100; ++i) {
        s.scheduleOnUI([&, p, i] { check(counts[p]++ == i); });
      }
    });
  }
  for (auto &producer : producers) {
    producer.join();
  }
  s.triggerUI();
  for (int count : counts) {
    check(count == 100);
  }
}
} // namespace
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
void callbackReleasesScheduler(bool throws) {
  auto scheduler = std::make_unique<Scheduler>();
  auto *raw = scheduler.get();
  int calls = 0;
  raw->scheduleOnUI([&] {
    ++calls;
    scheduler.reset();
    if (throws) {
      throw std::runtime_error("expected");
    }
  });
  raw->scheduleOnUI([&] { ++calls; });
  try {
    raw->triggerUI();
  } catch (const std::runtime_error &) {
    check(throws);
  }
  check(!scheduler && calls == (throws ? 1 : 2));
}
#endif
int main() {
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
  callbackReleasesScheduler(false);
  callbackReleasesScheduler(true);
#endif
  reentrantDrain();
  exceptionResetsDrainButRetainsPendingJobs();
  destructorReentrantEnqueueStaysInSameDrain();
  pendingDestructionAndProducerOrdering();
  std::puts("UI scheduler reentrancy/exception/FIFO/cancellation: passed");
}
