// Instrumented ABI lifetime regression using the ACTUAL EventLoop adapter.
// This deliberately does not link Rust: Rust behavior is in timers.rs tests.
// From repo root, compile EventLoop.cpp and this file with:
// clang++ -std=c++20 -Wall -Wextra -Werror -pthread -DWORKLETS_RUST_PROTOTYPE=1
//   -I packages/react-native-worklets/Common/cpp
//   -I packages/react-native-worklets/rust-runtime/include
//   -isystem node_modules/react-native/ReactCommon/jsi
//   -isystem node_modules/react-native/ReactCommon
//   -isystem node_modules/react-native/ReactCommon/callinvoker
//   <EventLoop.cpp> <this file> -o /tmp/worklets_timers_adapter
#include <worklets/RunLoop/EventLoop.h>
#include <worklets_rust_timers.h>

#include <array>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <memory>
#include <mutex>
#include <string_view>
#include <utility>
#include <vector>

facebook::jsi::NativeState::~NativeState() = default;
#if !defined(WORKLETS_TIMERS_REAL_ABI)
namespace {
void check(bool value, const char *message) {
  if (!value) {
    std::fprintf(stderr, "timer adapter: %s\n", message);
    std::abort();
  }
}
int releases = 0;
} // namespace
struct WorkletsRustTimers {
  bool stopped = false;
  int borrows = 0;
  std::vector<WorkletsRustTimer> pending;
};
namespace {
struct Borrow {
  WorkletsRustTimers *q;
  explicit Borrow(const WorkletsRustTimers *value) : q(const_cast<WorkletsRustTimers *>(value)) {
    ++q->borrows;
  }
  ~Borrow() {
    --q->borrows;
  }
};
} // namespace
extern "C" WorkletsRustTimers *worklets_rust_timers_new() {
  return new WorkletsRustTimers;
}
extern "C" void worklets_rust_timers_release(WorkletsRustTimers *q) {
  check(q->borrows == 0, "handle released while FFI caller still borrows it");
  check(q->pending.empty(), "pending timers not stopped");
  ++releases;
  delete q;
}
extern "C" int32_t worklets_rust_timers_push(const WorkletsRustTimers *q, WorkletsRustTimer timer, int64_t) {
  Borrow borrow(q);
  if (borrow.q->stopped) {
    timer.drop(timer.context);
    return 0;
  }
  borrow.q->pending.push_back(timer);
  return 1;
}
extern "C" size_t worklets_rust_timers_stop(const WorkletsRustTimers *q) {
  Borrow borrow(q);
  borrow.q->stopped = true;
  std::vector<WorkletsRustTimer> pending;
  pending.swap(borrow.q->pending);
  for (auto timer : pending) {
    timer.drop(timer.context);
  }
  return pending.size();
}
extern "C" int32_t worklets_rust_timers_running(const WorkletsRustTimers *q) {
  return !q->stopped;
}
extern "C" void worklets_rust_tasks_begin_event(WorkletsRustTasks *) {
  std::abort();
}
extern "C" void worklets_rust_tasks_finish(WorkletsRustTasks *) {
  std::abort();
}
// These tests never start a timer thread or invoke a JSI runtime.
extern "C" WorkletsRustTimerBatch *worklets_rust_timers_wait(const WorkletsRustTimers *) {
  std::abort();
}
extern "C" int32_t worklets_rust_timer_batch_pop(WorkletsRustTimerBatch *, WorkletsRustTimer *) {
  std::abort();
}
extern "C" void worklets_rust_timer_batch_release(WorkletsRustTimerBatch *) {
  std::abort();
}

namespace {
struct OnDestroy {
  std::function<void()> callback;
  explicit OnDestroy(std::function<void()> value) : callback(std::move(value)) {}
  ~OnDestroy() {
    callback();
  }
};
void cancellationReleasesAdapter(bool reject) {
  auto adapter = std::make_shared<worklets::EventLoop>("timer-lifetime", 0, nullptr, nullptr, nullptr, nullptr);
  const int before = releases;
  if (reject) {
    adapter->abortPending();
  }
  int drops = 0;
  auto witness = std::make_shared<OnDestroy>([&] {
    ++drops;
    adapter.reset();
  });
  // Heap-backed std::function: moving must release the caller's last capture.
  adapter->pushTimeout(
      [witness = std::move(witness), padding = std::array<char, 128>{}](facebook::jsi::Runtime &) {
        static_cast<void>(padding);
        check(false, "cancelled callback invoked");
      },
      1000);
  if (!reject) {
    adapter->abortPending();
  }
  check(!adapter, "callback destruction must release adapter");
  check(drops == 1, "callback destruction count");
  check(releases == before + 1, "state release count");
}
void destructorDropsOutsideRustLock() {
  auto adapter = std::make_shared<worklets::EventLoop>("timer-destructor", 0, nullptr, nullptr, nullptr, nullptr);
  int drops = 0;
  auto witness = std::make_shared<OnDestroy>([&] { ++drops; });
  adapter->pushTimeout([witness = std::move(witness)](facebook::jsi::Runtime &) {}, 1000);
  adapter.reset();
  check(drops == 1, "destructor must drop pending callback once");
}
} // namespace
int main() {
  cancellationReleasesAdapter(false);
  cancellationReleasesAdapter(true);
  destructorDropsOutsideRustLock();
  std::puts("EventLoop timer adapter lifetime: 3 passed");
}

#else
// Real Rust linkage and detached EventLoop thread, without a JS engine. The
// task queue retains handoffs; destruction witnesses prove dispatch order.
namespace {
struct CapturedQueue final : worklets::AsyncQueue {
  std::mutex mutex;
  std::condition_variable ready;
  std::vector<std::function<void()>> jobs;
  void push(std::function<void()> &&job) override {
    {
      std::lock_guard lock(mutex);
      jobs.push_back(std::move(job));
    }
    ready.notify_one();
  }
};
struct Witness {
  std::vector<int> &order;
  int id;
  Witness(std::vector<int> &value, int index) : order(value), id(index) {}
  ~Witness() {
    order.push_back(id);
  }
};
} // namespace
int main() {
  auto queue = std::make_shared<CapturedQueue>();
  auto adapter = std::make_shared<worklets::EventLoop>("real-timers", 0, nullptr, queue, nullptr, nullptr);
  std::vector<int> order;
  for (int id = 0; id < 32; ++id) {
    auto witness = std::make_shared<Witness>(order, id);
    adapter->pushTimeout([witness = std::move(witness)](facebook::jsi::Runtime &) { std::abort(); }, -1);
  }
  adapter->run();
  std::vector<std::function<void()>> jobs;
  {
    std::unique_lock lock(queue->mutex);
    if (!queue->ready.wait_for(lock, std::chrono::seconds(5), [&] { return queue->jobs.size() == 32; })) {
      std::abort();
    }
    jobs.swap(queue->jobs);
  }
  adapter.reset(); // stops/wakes the detached waiter; handoffs retain state.
  for (auto &job : jobs) {
    job = nullptr;
  }
  for (int id = 0; id < 32; ++id) {
    if (order.at(id) != id) {
      std::abort();
    }
  }
  // A popped batch owns records independently of both stop and handle release.
  auto *timers = worklets_rust_timers_new();
  int drops = 0;
  const WorkletsRustTimer timer{reinterpret_cast<uintptr_t>(&drops), [](uintptr_t p) {
                                  ++*reinterpret_cast<int *>(p);
                                }};
  if (worklets_rust_timers_push_at(timers, timer, 0) != 1) {
    std::abort();
  }
  auto *batch = worklets_rust_timers_wait(timers);
  worklets_rust_timers_stop(timers);
  worklets_rust_timers_release(timers);
  WorkletsRustTimer popped{};
  if (worklets_rust_timer_batch_pop(batch, &popped) != 1) {
    std::abort();
  }
  try {
    // Simulate a throwing C++ callback entirely outside Rust frames.
    struct Guard {
      WorkletsRustTimer timer;
      ~Guard() {
        timer.drop(timer.context);
      }
    } guard{popped};
    throw 42;
  } catch (int) {}
  worklets_rust_timer_batch_release(batch);
  if (drops != 1) {
    std::abort();
  }
  std::puts("EventLoop real Rust timer ABI: passed");
}
#endif
