// Standalone host ABI smoke test. From rust-runtime, after cargo build:
// clang++ -std=c++20 -Wall -Wextra -Werror -Wpedantic -pthread -I include
//   tests/queue_ffi.cpp target/debug/libworklets_rust_runtime.a
//   -o target/queue_ffi_smoke
#include <worklets_rust_queue.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <future>
#include <memory>
#include <stdexcept>
#include <thread>
#include <utility>
#include <vector>

namespace {

void check(bool condition, const char *message) {
  if (!condition) {
    std::fprintf(stderr, "queue ABI smoke failure: %s\n", message);
    std::abort();
  }
}

using Queue = std::unique_ptr<WorkletsRustQueue, decltype(&worklets_rust_queue_release)>;

Queue makeQueue() {
  return Queue(worklets_rust_queue_new(), worklets_rust_queue_release);
}

Queue cloneQueue(const Queue &queue) {
  return Queue(worklets_rust_queue_clone(queue.get()), worklets_rust_queue_release);
}

struct OpaqueJob {
  std::function<void()> invoke;
  std::function<void()> destroy;

  OpaqueJob(std::function<void()> run, std::function<void()> drop) : invoke(std::move(run)), destroy(std::move(drop)) {}
  OpaqueJob(const OpaqueJob &) = delete;
  OpaqueJob &operator=(const OpaqueJob &) = delete;

  ~OpaqueJob() noexcept {
    destroy();
  }
};

extern "C" void invokeOpaqueJob(uintptr_t context) {
  reinterpret_cast<OpaqueJob *>(context)->invoke();
}

extern "C" void dropOpaqueJob(uintptr_t context) noexcept {
  delete reinterpret_cast<OpaqueJob *>(context);
}

WorkletsRustJob makeJob(std::function<void()> invoke, std::function<void()> destroy = [] {}) {
  auto owner = std::make_unique<OpaqueJob>(std::move(invoke), std::move(destroy));
  return {reinterpret_cast<uintptr_t>(owner.release()), invokeOpaqueJob, dropOpaqueJob};
}

// Mirrors a C++ scope owning the popped record, including exceptional invoke.
struct ClaimedJob {
  WorkletsRustJob job;

  explicit ClaimedJob(WorkletsRustJob owned) : job(owned) {}
  ClaimedJob(const ClaimedJob &) = delete;
  ClaimedJob &operator=(const ClaimedJob &) = delete;

  ~ClaimedJob() {
    job.drop(job.context);
  }

  void invoke() const {
    job.invoke(job.context);
  }
};

WorkletsRustJob pop(const Queue &queue) {
  WorkletsRustJob owned{};
  check(worklets_rust_queue_pop(queue.get(), &owned) == 1, "expected an owned job");
  return owned;
}

void fifoAndReentrantInvoke() {
  auto queue = makeQueue();
  std::vector<int> order;
  int drops = 0;
  for (int id = 0; id < 32; ++id) {
    check(
        worklets_rust_queue_push(queue.get(), makeJob([&, id] { order.push_back(id); }, [&] { ++drops; })) == 1,
        "push accepts open queue");
  }
  for (int id = 0; id < 32; ++id) {
    ClaimedJob claimed(pop(queue));
    claimed.invoke();
    check(order.back() == id, "FIFO survives the C ABI");
  }
  check(drops == 32, "each claimed C++ object was destroyed once");
  check(
      worklets_rust_queue_push(queue.get(), makeJob([&] {
                                 check(
                                     worklets_rust_queue_push(queue.get(), makeJob([&] { ++drops; })) == 1,
                                     "invoked callback reenters push");
                               })) == 1,
      "submit reentrant callback");
  {
    ClaimedJob claimed(pop(queue));
    claimed.invoke();
  }
  {
    ClaimedJob claimed(pop(queue));
    claimed.invoke();
  }
  check(drops == 33, "nested callback ran");
}

void exceptionStaysInCppAndStillDrops() {
  auto queue = makeQueue();
  int drops = 0;
  check(
      worklets_rust_queue_push(
          queue.get(), makeJob([] { throw std::runtime_error("expected C++ exception"); }, [&] { ++drops; })) == 1,
      "submit throwing C++ callback");
  bool caught = false;
  try {
    ClaimedJob claimed(pop(queue));
    claimed.invoke();
  } catch (const std::runtime_error &) {
    caught = true;
  }
  check(caught && drops == 1, "RAII drops once when invoke throws entirely in C++");
}

void cancellationReentersAndRejects() {
  auto queue = makeQueue();
  int drops = 0;
  check(
      worklets_rust_queue_push(
          queue.get(),
          makeJob(
              [] { check(false, "cancelled job invoked"); },
              [&] {
                ++drops;
                check(
                    worklets_rust_queue_push(queue.get(), makeJob([] {}, [&] { ++drops; })) == 1,
                    "abort destructor can enqueue");
              })) == 1,
      "submit job for cancellation");
  check(worklets_rust_queue_abort_pending(queue.get()) == 1, "abort detaches original only");
  check(drops == 1, "abort destroys synchronously");
  check(worklets_rust_queue_stop(queue.get()) == 1, "stop destroys reentrant pending job");
  check(drops == 2, "stop drop count");
  check(
      worklets_rust_queue_push(
          queue.get(),
          makeJob(
              [] {},
              [&] {
                ++drops;
                check(worklets_rust_queue_stop(queue.get()) == 0, "reject destructor reenters stop");
              })) == 0,
      "stopped queue rejects and consumes");
  check(drops == 3, "rejection destroys synchronously once");
  WorkletsRustJob sentinel{123, nullptr, nullptr};
  check(worklets_rust_queue_pop(queue.get(), &sentinel) == 0, "stopped pop");
  check(worklets_rust_queue_try_pop(queue.get(), &sentinel) == 2, "stopped try_pop");
  check(sentinel.context == 123, "failure leaves output untouched");
}

void workerKeepsStateAlive() {
  auto original = makeQueue();
  auto producer = cloneQueue(original);
  auto workerHandle = cloneQueue(original);
  std::promise<void> started;
  std::promise<void> ran;
  auto startedFuture = started.get_future();
  auto ranFuture = ran.get_future();
  const auto mainThread = std::this_thread::get_id();
  std::atomic<int> invoked{0};
  std::atomic<int> dropped{0};
  std::thread worker([queue = std::move(workerHandle), &started] {
    started.set_value();
    {
      ClaimedJob claimed(pop(queue));
      claimed.invoke();
    }
    WorkletsRustJob next{};
    check(worklets_rust_queue_pop(queue.get(), &next) == 0, "stop wakes blocked worker");
  });
  startedFuture.wait();
  original.reset();
  check(
      worklets_rust_queue_push(
          producer.get(),
          makeJob(
              [&] {
                check(std::this_thread::get_id() != mainThread, "C++ worker executes");
                ++invoked;
              },
              [&] {
                check(std::this_thread::get_id() != mainThread, "C++ worker destroys claimed job");
                ++dropped;
                ran.set_value();
              })) == 1,
      "clone remains usable after original release");
  check(ranFuture.wait_for(std::chrono::seconds(10)) == std::future_status::ready, "push wakes blocked pop");
  worklets_rust_queue_stop(producer.get());
  producer.reset();
  worker.join();
  check(invoked == 1 && dropped == 1, "worker ownership exactly once");
}

void lastReleaseDestroysPending() {
  int drops = 0;
  auto original = makeQueue();
  auto last = cloneQueue(original);
  check(worklets_rust_queue_push(original.get(), makeJob([] {}, [&] { ++drops; })) == 1, "push pending job");
  original.reset();
  check(drops == 0, "nonfinal release retains pending job");
  last.reset();
  check(drops == 1, "final release destroys pending job");
}

} // namespace

int main() {
  fifoAndReentrantInvoke();
  exceptionStaysInCppAndStillDrops();
  cancellationReentersAndRejects();
  workerKeepsStateAlive();
  lastReleaseDestroysPending();
  std::puts("queue C++ ABI smoke: passed");
}
