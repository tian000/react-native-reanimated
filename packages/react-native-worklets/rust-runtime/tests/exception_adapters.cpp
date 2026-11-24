// Compile ACTUAL EventLoop.cpp + AnimationFrameBatchinator.cpp with -I tests/fixtures
// before Common/cpp. Link the real Rust staticlib for prototype=1. The fixtures
// replace engine/platform invocation only, never adapter algorithms or state.
#include <worklets/AnimationFrameQueue/AnimationFrameBatchinator.h>
#include <worklets/RunLoop/EventLoop.h>

#include <array>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <new>
#include <stdexcept>
#include <string_view>
#include <thread>
#include <vector>

namespace {
thread_local int failAllocation = -1;
void check(bool value) {
  if (!value)
    std::abort();
}
} // namespace
void *operator new(std::size_t size) {
  if (failAllocation > 0 && --failAllocation == 0)
    throw std::bad_alloc();
  if (void *p = std::malloc(size ? size : 1))
    return p;
  throw std::bad_alloc();
}
void operator delete(void *p) noexcept {
  std::free(p);
}
void operator delete(void *p, std::size_t) noexcept {
  std::free(p);
}
void *operator new[](std::size_t n) {
  return ::operator new(n);
}
void operator delete[](void *p) noexcept {
  ::operator delete(p);
}
void operator delete[](void *p, std::size_t) noexcept {
  ::operator delete(p);
}

namespace {
struct CaptureQueue : worklets::AsyncQueue {
  std::function<void()> job;
  void push(std::function<void()> &&f) override {
    job = std::move(f);
  }
};
void checkRuntimeLocked(const std::shared_ptr<std::recursive_mutex> &mutex) {
  bool acquired = false;
  std::thread contender([&] {
    acquired = mutex->try_lock();
    if (acquired)
      mutex->unlock();
  });
  contender.join();
  check(!acquired);
}
void taskCleanup(int failure) {
  auto runtime = std::make_shared<facebook::jsi::Runtime>();
  auto mutex = std::make_shared<std::recursive_mutex>();
  auto state = std::make_shared<worklets::RuntimeTaskState>();
  auto queue = std::make_shared<CaptureQueue>();
  auto loop = std::make_shared<worklets::EventLoop>("exception-test", 0, runtime, queue, mutex, state);
  bool checkpointRan = false;
  runtime->checkpoint = [&] {
    checkpointRan = true;
    checkRuntimeLocked(mutex);
    if (failure == 2)
      throw std::runtime_error("checkpoint");
  };
  loop->pushTask([&](facebook::jsi::Runtime &) {
    checkRuntimeLocked(mutex);
    check(!state->beginTask(true));
    check(state->checkpointRequested());
    if (failure == 1)
      throw std::runtime_error("job");
  });
  bool threw = false;
  try {
    queue->job();
  } catch (const std::runtime_error &) {
    threw = true;
  }
  check(threw == (failure != 0));
  check(checkpointRan == (failure != 1));
  std::lock_guard lock(*mutex);
  check(!state->checkpointRequested());
  check(state->rootTaskId() == 1);
  check(state->beginTask(true));
  check(state->rootTaskId() == 2);
  state->finishRootTask();
}
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
void frameExtractionFailure() {
  auto runtime = std::make_shared<worklets::WorkletRuntime>();
  std::vector<std::function<void(double)>> platform;
  int requestCount = 0;
  auto batchinator = std::make_shared<worklets::AnimationFrameBatchinator>(runtime, [&](auto callback) {
    ++requestCount;
    platform.push_back(std::move(callback));
  });
  std::array<int, 4> drops{};
  std::array<int, 4> calls{};
  for (int id = 0; id < 3; ++id) {
    batchinator->addToBatch(facebook::jsi::Function([&, id](double) { ++calls[id]; }, [&, id] { ++drops[id]; }));
  }
  check(requestCount == 1);
  auto firstFrame = std::move(platform.at(0));
  bool threw = false;
  // First callback requires vector + control-block allocations; fail the next
  // vector/control-block allocation, after at least one successful extraction.
  failAllocation = 3;
  try {
    firstFrame(1);
  } catch (const std::bad_alloc &) {
    failAllocation = -1;
    threw = true;
  }
  failAllocation = -1;
  check(threw);
  for (int id = 0; id < 3; ++id)
    check(drops[id] == 1 && calls[id] == 0);
  batchinator->addToBatch(facebook::jsi::Function([&](double) { ++calls[3]; }, [&] { ++drops[3]; }));
  check(requestCount == 2);
  platform.at(1)(2);
  check(calls[3] == 1 && drops[3] == 1);
  batchinator.reset();
  for (int count : drops)
    check(count == 1);
}
#endif
} // namespace
int main(int argc, char **argv) {
  if (argc == 1 || std::string_view(argv[1]) == "tasks") {
    taskCleanup(0);
    taskCleanup(1);
    taskCleanup(2);
  }
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
  if (argc == 1 || std::string_view(argv[1]) == "frames")
    frameExtractionFailure();
#endif
  std::puts("actual EventLoop task exceptions + RAF allocation failure: passed");
}
