// Compile the ACTUAL retaining template with only engine-boundary fixtures:
// clang++ -std=c++20 -pthread -DWORKLETS_RUST_PROTOTYPE=1
//   -I tests/retaining-fixtures -I ../Common/cpp -I include
//   tests/retaining_ffi.cpp <fresh Rust staticlib> -o <output>
// Run prototype=0 too (no Rust archive needed). Real-header syntax checks and
// mobile validation are separate; this harness never instantiates Hermes.
#include <worklets/SharedItems/Serializable/RetainingSerializable.h>

#include <atomic>
#include <barrier>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <new>
#include <thread>
#include <vector>

namespace {
thread_local int allocationCount = -1;
thread_local int failAllocation = -1;
void check(bool condition) {
  if (!condition)
    std::abort();
}
std::function<void(const worklets::RuntimeIdentity &, facebook::jsi::Value &)> cleanupObserver;
} // namespace
void *operator new(std::size_t size) {
  if (allocationCount >= 0)
    ++allocationCount;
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
void *operator new[](std::size_t size) {
  return ::operator new(size);
}
void operator delete[](void *p) noexcept {
  ::operator delete(p);
}
void operator delete[](void *p, std::size_t) noexcept {
  ::operator delete(p);
}

namespace worklets {
class RuntimeManager {};
const RuntimeIdentity *findRuntimeIdentity(facebook::jsi::Runtime &rt) {
  return rt.identity;
}
void retainingFixtureCleanup(const RuntimeIdentity &owner, facebook::jsi::Value &value) {
  if (cleanupObserver)
    cleanupObserver(owner, value);
}
} // namespace worklets
namespace {
using namespace worklets;
using facebook::jsi::Runtime;
using facebook::jsi::Value;
struct Probe : Serializable {
  std::atomic<int> calls{0};
  std::function<Value(Runtime &)> create;
  int fixed{0};
  bool useRuntimeId{true};
  Probe() = default;
  Probe(Runtime &, int number) : fixed(number), useRuntimeId(false) {}
  Value toJSValue(Runtime &rt) override {
    ++calls;
    return create ? create(rt) : Value(useRuntimeId ? rt.id : fixed);
  }
};
using Store = RetainingSerializableStore<Probe>;
void initialize(Runtime &rt, RuntimeIdentity &identity, const std::shared_ptr<RuntimeManager> &owner, int id) {
  identity = RuntimeIdentity::forWorkletRuntime(owner, static_cast<uint64_t>(id + 10));
  rt.identity = &identity;
  rt.id = id;
}
void firstSlotAndHitAllocations() {
  auto owner = std::make_shared<RuntimeManager>();
  Runtime rt;
  RuntimeIdentity identity;
  initialize(rt, identity, owner, 7);
  allocationCount = 0;
  {
    RetainingSerializable<Probe> facade(rt, 42);
    check(facade.toJSValue(rt).asNumber() == 42);
    check(facade.toJSValue(rt).asNumber() == 42);
    check(facade.calls == 1);
  }
  const int total = std::exchange(allocationCount, -1);
  // Only the common outer C++ retaining-store unique_ptr. Rust metadata's
  // independent global-allocator test covers its complete zero-alloc lifecycle.
  check(total == 1);
  std::printf("first-slot+hit+teardown C++ allocations=%d (common store only)\n", total);
}
void runtimeIdentityAndOverflow() {
  auto owner = std::make_shared<RuntimeManager>();
  Store store;
  Probe probe;
  std::array<Runtime, 9> runtimes;
  std::array<RuntimeIdentity, 9> identities;
  for (int i = 0; i < 9; ++i) {
    initialize(runtimes[i], identities[i], owner, i);
    check(store.getOrStore(runtimes[i], probe).asNumber() == i);
  }
  for (int i = 0; i < 9; ++i)
    check(store.getOrStore(runtimes[i], probe).asNumber() == i);
  check(probe.calls == 9);
  // Same numeric runtime id, distinct expired weak owners remain distinct.
  auto differentOwner = std::make_shared<RuntimeManager>();
  Runtime other;
  RuntimeIdentity otherIdentity;
  initialize(other, otherIdentity, differentOwner, 0);
  other.id = 99;
  differentOwner.reset();
  owner.reset();
  check(!otherIdentity.isSameRuntime(identities[0]));
  check(store.getOrStore(other, probe).asNumber() == 99);
  check(store.getOrStore(runtimes[0], probe).asNumber() == 0);
  check(probe.calls == 10);
}
void copyFailureAndOverflowFailure() {
  auto owner = std::make_shared<RuntimeManager>();
  Store store;
  Probe probe;
  std::array<Runtime, 5> runtimes;
  std::array<RuntimeIdentity, 5> identities;
  for (int i = 0; i < 5; ++i)
    initialize(runtimes[i], identities[i], owner, i);
  facebook::jsi::failCopy = true;
  bool threw = false;
  try {
    (void)store.getOrStore(runtimes[0], probe);
  } catch (const std::bad_alloc &) {
    threw = true;
  }
  check(threw);
  for (int i = 0; i < 4; ++i)
    check(store.getOrStore(runtimes[i], probe).asNumber() == i);
  failAllocation = 1;
  threw = false;
  try {
    (void)store.getOrStore(runtimes[4], probe);
  } catch (const std::bad_alloc &) {
    threw = true;
  }
  failAllocation = -1;
  check(threw);
  check(store.getOrStore(runtimes[0], probe).asNumber() == 0);
  check(store.getOrStore(runtimes[4], probe).asNumber() == 4);
}
void resourceOwnershipAndFailedCopyCleanup() {
  auto owner = std::make_shared<RuntimeManager>();
  Runtime rt;
  RuntimeIdentity identity;
  initialize(rt, identity, owner, 3);
  int drops = 0;
  Probe probe;
  probe.create = [&](Runtime &) {
    auto resource = std::make_shared<facebook::jsi::Resource>();
    resource->onDrop = [&] {
      ++drops;
    };
    return Value(3, std::move(resource));
  };
  {
    Store store;
    facebook::jsi::failCopy = true;
    bool threw = false;
    try {
      (void)store.getOrStore(rt, probe);
    } catch (const std::bad_alloc &) {
      threw = true;
    }
    check(threw && drops == 1); // Failed first copy never published ownership.
    check(store.getOrStore(rt, probe).asNumber() == 3);
    check(store.getOrStore(rt, probe).asNumber() == 3);
    check(drops == 1);
  }
  check(drops == 2); // Cached engine ownership released exactly once.
}
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
void partialWriteClaimRollback() {
  auto owner = std::make_shared<RuntimeManager>();
  Store store;
  Probe probe;
  std::array<Runtime, 4> runtimes;
  std::array<RuntimeIdentity, 4> identities;
  for (int i = 0; i < 4; ++i)
    initialize(runtimes[i], identities[i], owner, i);
  int partialCleanups = 0;
  cleanupObserver = [&](const auto &, auto &) {
    ++partialCleanups;
  };
  facebook::jsi::failMove = true;
  bool threw = false;
  try {
    (void)store.getOrStore(runtimes[0], probe);
  } catch (const std::bad_alloc &) {
    threw = true;
  }
  check(threw && partialCleanups == 1);
  cleanupObserver = {};
  allocationCount = 0;
  for (int i = 0; i < 4; ++i)
    check(store.getOrStore(runtimes[i], probe).asNumber() == i);
  check(std::exchange(allocationCount, -1) == 0); // Failed claim was reusable.
}
#endif
void reentrantReconstructionAndCleanupOrder() {
  auto owner = std::make_shared<RuntimeManager>();
  Runtime rt;
  RuntimeIdentity identity;
  initialize(rt, identity, owner, 1);
  Probe probe;
  Store store;
  bool nested = false;
  probe.create = [&](Runtime &runtime) {
    if (!std::exchange(nested, true)) {
      check(store.getOrStore(runtime, probe).asNumber() == 2);
      return Value(1);
    }
    return Value(2);
  };
  check(store.getOrStore(rt, probe).asNumber() == 1);
  check(store.getOrStore(rt, probe).asNumber() == 2); // Same as baseline order.
  check(probe.calls == 2);
  std::vector<int> cleanup;
  cleanup.reserve(6);
  Runtime otherRt;
  RuntimeIdentity otherIdentity;
  initialize(otherRt, otherIdentity, owner, 99);
  Store other;
  Probe otherProbe;
  std::array<Runtime, 6> runtimes;
  std::array<RuntimeIdentity, 6> identities;
  cleanupObserver = [&](const auto &, auto &value) {
    cleanup.push_back(value.asNumber());
    check(other.getOrStore(otherRt, otherProbe).asNumber() == 99);
  };
  {
    Store ordered;
    Probe orderedProbe;
    for (int i = 0; i < 6; ++i) {
      initialize(runtimes[i], identities[i], owner, i);
      check(ordered.getOrStore(runtimes[i], orderedProbe).asNumber() == i);
    }
  }
  cleanupObserver = {};
  check(cleanup == std::vector<int>({0, 1, 2, 3, 4, 5}));
  check(otherProbe.calls == 1);
}
void concurrentDistinctRuntimePublication() {
  auto owner = std::make_shared<RuntimeManager>();
  Store store;
  Probe probe;
  std::array<Runtime, 16> runtimes;
  std::array<RuntimeIdentity, 16> identities;
  for (int i = 0; i < 16; ++i)
    initialize(runtimes[i], identities[i], owner, i);
  std::barrier start(17);
  std::vector<std::thread> threads;
  for (int i = 0; i < 16; ++i) {
    threads.emplace_back([&, i] {
      start.arrive_and_wait();
      std::lock_guard lock(runtimes[i].mutex);
      for (int iteration = 0; iteration < 100; ++iteration)
        check(store.getOrStore(runtimes[i], probe).asNumber() == i);
    });
  }
  start.arrive_and_wait();
  for (auto &thread : threads)
    thread.join();
  check(probe.calls == 16);
}
} // namespace
int main() {
  firstSlotAndHitAllocations();
  runtimeIdentityAndOverflow();
  copyFailureAndOverflowFailure();
  resourceOwnershipAndFailedCopyCleanup();
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
  partialWriteClaimRollback();
#endif
  reentrantReconstructionAndCleanupOrder();
  concurrentDistinctRuntimePublication();
  std::puts("retaining actual-template smoke passed");
}
