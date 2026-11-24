// Standalone macOS adapter lifetime regression; the Rust ABI is tested separately.
// From the repository root:
// clang++ -std=c++20 -Wall -Wextra -Werror -pthread -DWORKLETS_RUST_PROTOTYPE=1
//   -I packages/react-native-worklets/Common/cpp
//   -I packages/react-native-worklets/rust-runtime/include
//   -isystem node_modules/react-native/ReactCommon/jsi
//   -isystem node_modules/react-native/ReactCommon
//   -isystem node_modules/react-native/ReactCommon/callinvoker
//   packages/react-native-worklets/Common/cpp/worklets/RunLoop/AsyncQueueImpl.cpp
//   packages/react-native-worklets/Common/cpp/worklets/Tools/UIScheduler.cpp
//   packages/react-native-worklets/rust-runtime/tests/async_queue_adapter.cpp
//   -lobjc -o /tmp/worklets_async_queue_adapter
// Add -fsanitize=address,undefined -fno-omit-frame-pointer for sanitizers.
#include <worklets/RunLoop/AsyncQueueImpl.h>
#include <worklets_rust_queue.h>

#include <array>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <string_view>
#include <utility>
#include <vector>

// Supply the only out-of-line JSI definition the standalone adapter needs.
facebook::jsi::NativeState::~NativeState() = default;

namespace {
void check(bool condition, const char *message) {
  if (!condition) {
    std::fprintf(stderr, "queue adapter lifetime failure: %s\n", message);
    std::abort();
  }
}

int releases = 0;
} // namespace

// An instrumented ABI, not a second implementation of the Rust queue. Its
// worker waits for stop; jobs are destroyed synchronously on the caller.
struct WorkletsRustQueue {
  std::mutex mutex;
  std::condition_variable ready;
  bool stopped = false;
  std::vector<WorkletsRustJob> pending;
  int callerBorrows = 0;
  std::shared_ptr<std::promise<void>> workerExited = std::make_shared<std::promise<void>>();
  std::shared_future<void> workerExit = workerExited->get_future().share();
};

namespace {
struct CallerBorrow {
  WorkletsRustQueue *queue;
  explicit CallerBorrow(const WorkletsRustQueue *value) : queue(const_cast<WorkletsRustQueue *>(value)) {
    ++queue->callerBorrows;
  }
  ~CallerBorrow() {
    --queue->callerBorrows;
  }
};

// Thread-local destruction happens after the detached worker has released its
// captured shared state, so tests never depend on sleeps or scheduler timing.
struct WorkerExitSignal {
  std::shared_ptr<std::promise<void>> exited;
  ~WorkerExitSignal() {
    exited->set_value();
  }
};

size_t cancel(const WorkletsRustQueue *handle, bool stop) {
  CallerBorrow borrow(handle);
  auto &queue = *borrow.queue;
  std::vector<WorkletsRustJob> pending;
  {
    std::lock_guard lock(queue.mutex);
    queue.stopped |= stop;
    pending.swap(queue.pending);
  }
  if (stop) {
    queue.ready.notify_all();
    check(
        queue.workerExit.wait_for(std::chrono::seconds(10)) == std::future_status::ready,
        "worker must release shared state before cancellation continues");
  }
  for (const auto &job : pending) {
    job.drop(job.context);
  }
  return pending.size();
}
} // namespace

extern "C" WorkletsRustQueue *worklets_rust_queue_new() {
  return new WorkletsRustQueue;
}

extern "C" void worklets_rust_queue_release(WorkletsRustQueue *queue) {
  check(queue->callerBorrows == 0, "released a handle while an adapter FFI call still borrowed it");
  check(queue->pending.empty(), "adapter must cancel every pending job");
  ++releases;
  delete queue;
}

extern "C" int32_t worklets_rust_queue_push(const WorkletsRustQueue *handle, WorkletsRustJob job) {
  CallerBorrow borrow(handle);
  {
    std::lock_guard lock(borrow.queue->mutex);
    if (!borrow.queue->stopped) {
      borrow.queue->pending.push_back(job);
      return 1;
    }
  }
  job.drop(job.context);
  return 0;
}

extern "C" int32_t worklets_rust_queue_pop(const WorkletsRustQueue *handle, WorkletsRustJob *) {
  auto &queue = *const_cast<WorkletsRustQueue *>(handle);
  thread_local WorkerExitSignal signal{queue.workerExited};
  std::unique_lock lock(queue.mutex);
  queue.ready.wait(lock, [&] { return queue.stopped; });
  return 0;
}

extern "C" size_t worklets_rust_queue_abort_pending(const WorkletsRustQueue *queue) {
  return cancel(queue, false);
}

extern "C" size_t worklets_rust_queue_stop(const WorkletsRustQueue *queue) {
  return cancel(queue, true);
}

namespace {
struct OnDestroy {
  std::function<void()> callback;
  explicit OnDestroy(std::function<void()> value) : callback(std::move(value)) {}
  ~OnDestroy() {
    callback();
  }
};

void destructorReleasesAdapter(std::string_view operation) {
  auto adapter = std::make_unique<worklets::AsyncQueueImpl>("adapter-lifetime");
  const int previousReleases = releases;
  const bool reject = operation == "push";
  if (reject) {
    adapter->stop(worklets::defaultToken);
  }
  int drops = 0;
  auto onDestroy = std::make_shared<OnDestroy>([&] {
    ++drops;
    adapter.reset(); // Reenters stop; this was the last adapter owner.
  });
  // Force heap storage: libc++ may copy an inline callable when moving a
  // std::function, leaving the caller temporarily owning another capture.
  adapter->push([onDestroy = std::move(onDestroy), padding = std::array<char, 128>{}] {
    static_cast<void>(padding);
    check(false, "cancelled/rejected job must not run");
  });
  if (!reject) {
    if (operation == "stop") {
      adapter->stop(worklets::defaultToken);
    } else {
      adapter->abortPending(worklets::defaultToken);
    }
  }
  check(adapter == nullptr, "job destruction must release the adapter");
  check(drops == 1, "callback must be destroyed exactly once");
  check(releases == previousReleases + 1, "state must release once after the FFI call returns");
}
} // namespace

int main(int argc, char **argv) {
  if (argc == 2) {
    destructorReleasesAdapter(argv[1]);
  } else {
    destructorReleasesAdapter("push");
    destructorReleasesAdapter("abortPending");
    destructorReleasesAdapter("stop");
  }
  std::puts("queue adapter lifetime: passed");
}
