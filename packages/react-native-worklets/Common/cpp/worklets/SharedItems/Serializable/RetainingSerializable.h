#pragma once

#include <jsi/jsi.h>
#include <worklets/Compat/StableApi.h>
#include <worklets/SharedItems/Serializable/Serializable.h>
#include <worklets/Tools/JSScheduler.h>
#include <worklets/Tools/WorkletsSystraceSection.h>
#include <worklets/WorkletRuntime/RuntimeData.h>
#include <worklets/WorkletRuntime/RuntimeIdentity.h>

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <type_traits>
#include <utility>

#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
#include <worklets_rust_retaining.h>
#endif

namespace worklets {

#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
template <typename TSerializable>
  requires std::is_base_of_v<Serializable, TSerializable>
class RetainingSerializableStore {
 private:
  static constexpr std::size_t kSlotsPerChunk = WORKLETS_RUST_RETAINING_SLOTS;
  struct Metadata {
    WorkletsRustRetainingState state;
    Metadata() {
      if (worklets_rust_retaining_init(&state, sizeof(state)) != 1) {
        throw std::logic_error("[Worklets] Invalid retaining-cache state storage.");
      }
    }
    ~Metadata() {
      worklets_rust_retaining_destroy(&state);
    }
    Metadata(const Metadata &) = delete;
    Metadata &operator=(const Metadata &) = delete;
  };
  struct Slot {
    RuntimeIdentity owner{};
    facebook::jsi::Value value{facebook::jsi::Value::undefined()};
  };

  // Rust is authoritative for reservations, publication, and the next link.
  // Native slots contain engine values only. They are immutable after Rust's
  // release publication and remain alive until exclusive store destruction.
  Metadata metadata_;
  std::array<Slot, kSlotsPerChunk> slots_{};
  std::unique_ptr<RetainingSerializableStore> nextChunkOwner_{};

  RetainingSerializableStore *nextChunk() const noexcept {
    return reinterpret_cast<RetainingSerializableStore *>(worklets_rust_retaining_next(&metadata_.state));
  }
  const facebook::jsi::Value *find(const RuntimeIdentity &identity) const {
    for (auto *chunk = this; chunk; chunk = chunk->nextChunk()) {
      const auto ready = worklets_rust_retaining_ready(&chunk->metadata_.state);
      for (std::size_t i = 0; i < kSlotsPerChunk; ++i) {
        if ((ready & (1u << i)) != 0 && chunk->slots_[i].owner.isSameRuntime(identity)) {
          return &chunk->slots_[i].value;
        }
      }
    }
    return nullptr;
  }
  void store(const RuntimeIdentity &identity, facebook::jsi::Value value) {
    for (auto *chunk = this;;) {
      const auto index = worklets_rust_retaining_claim(&chunk->metadata_.state);
      if (index >= 0) {
        auto &slot = chunk->slots_[static_cast<std::size_t>(index)];
        struct Reservation {
          WorkletsRustRetainingState &state;
          Slot &slot;
          uint32_t index;
          bool published{false};
          ~Reservation() {
            if (!published) {
              // No Rust lock is held during engine destruction or reentry.
              // Reset all native data before making the reservation reusable.
              cleanupRuntimeAware(slot.owner, slot.value);
              slot.owner = RuntimeIdentity{};
              worklets_rust_retaining_cancel(&state, index);
            }
          }
        } reservation{chunk->metadata_.state, slot, static_cast<uint32_t>(index)};
        slot.owner = identity;
        slot.value = std::move(value);
        if (worklets_rust_retaining_publish(&chunk->metadata_.state, reservation.index) != 1) {
          throw std::logic_error("[Worklets] Invalid retaining-cache publication.");
        }
        reservation.published = true;
        return;
      }
      if (index != -1) {
        throw std::logic_error("[Worklets] Invalid retaining-cache reservation.");
      }
      auto *next = chunk->nextChunk();
      if (!next) {
        // Allocate outside Rust. Publication mirrors the baseline's ownership
        // handoff: the winning candidate remains locally owned until the
        // unique_ptr moves; destruction cannot overlap any active store call.
        auto fresh = std::make_unique<RetainingSerializableStore>();
        const auto existing =
            worklets_rust_retaining_install_next(&chunk->metadata_.state, reinterpret_cast<uintptr_t>(fresh.get()));
        if (existing == 0) {
          next = fresh.get();
          chunk->nextChunkOwner_ = std::move(fresh);
        } else {
          next = reinterpret_cast<RetainingSerializableStore *>(existing);
        }
      }
      chunk = next;
    }
  }

 public:
  RetainingSerializableStore() = default;
  RetainingSerializableStore(const RetainingSerializableStore &) = delete;
  RetainingSerializableStore &operator=(const RetainingSerializableStore &) = delete;
  ~RetainingSerializableStore() {
    const auto ready = worklets_rust_retaining_ready(&metadata_.state);
    // Match baseline cleanup order: this chunk's ready slots, then the owned
    // next chunk. Metadata outlives both native slot and next-chunk cleanup.
    for (std::size_t i = 0; i < kSlotsPerChunk; ++i) {
      if ((ready & (1u << i)) != 0) {
        cleanupRuntimeAware(slots_[i].owner, slots_[i].value);
      }
    }
  }
  facebook::jsi::Value getOrStore(facebook::jsi::Runtime &rt, TSerializable &serializable) {
    const auto *identity = findRuntimeIdentity(rt);
    if (identity == nullptr) [[unlikely]] {
      return serializable.TSerializable::toJSValue(rt);
    }
    if (const auto *cached = find(*identity)) {
      return facebook::jsi::Value(rt, *cached);
    }
    auto jsValue = serializable.TSerializable::toJSValue(rt);
    // Prepare the potentially throwing engine copy before claiming a slot.
    store(*identity, facebook::jsi::Value(rt, jsValue));
    return jsValue;
  }
};
#else
template <typename TSerializable>
  requires std::is_base_of_v<Serializable, TSerializable>
class RetainingSerializableStore {
 private:
  static constexpr std::size_t kSlotsPerChunk = 4;

  enum class SlotState : std::uint8_t {
    Empty,
    Claimed,
    Ready,
  };

  struct Slot {
    std::atomic<SlotState> state{SlotState::Empty};
    RuntimeIdentity owner{};
    facebook::jsi::Value value{facebook::jsi::Value::undefined()};
  };

  std::array<Slot, kSlotsPerChunk> slots_{};

  std::atomic<RetainingSerializableStore *> nextChunk_{nullptr};
  std::unique_ptr<RetainingSerializableStore> nextChunkOwner_{};

  const facebook::jsi::Value *find(const RuntimeIdentity &identity) {
    for (auto &slot : slots_) {
      if (slot.state.load(std::memory_order_acquire) == SlotState::Ready && slot.owner.isSameRuntime(identity)) {
        return &slot.value;
      }
    }
    if (auto *next = nextChunk_.load(std::memory_order_acquire)) {
      return next->find(identity);
    }
    return nullptr;
  }

  void store(const RuntimeIdentity &identity, facebook::jsi::Value value) {
    for (auto &slot : slots_) {
      if (slot.state.load(std::memory_order_relaxed) != SlotState::Empty) {
        continue;
      }
      auto expected = SlotState::Empty;
      if (slot.state.compare_exchange_strong(expected, SlotState::Claimed, std::memory_order_acq_rel)) {
        slot.owner = identity;
        slot.value = std::move(value);
        slot.state.store(SlotState::Ready, std::memory_order_release);
        return;
      }
    }

    auto *next = nextChunk_.load(std::memory_order_acquire);
    if (next == nullptr) {
      auto fresh = std::make_unique<RetainingSerializableStore>();
      auto *freshChunk = fresh.get();
      if (nextChunk_.compare_exchange_strong(next, freshChunk, std::memory_order_acq_rel)) {
        nextChunkOwner_ = std::move(fresh);
        next = freshChunk;
      }
    }
    next->store(identity, std::move(value));
  }

 public:
  RetainingSerializableStore() = default;

  ~RetainingSerializableStore() {
    for (auto &slot : slots_) {
      if (slot.state.load(std::memory_order_acquire) == SlotState::Ready) {
        cleanupRuntimeAware(slot.owner, slot.value);
      }
    }
  }

  facebook::jsi::Value getOrStore(facebook::jsi::Runtime &rt, TSerializable &serializable) {
    const auto *identity = findRuntimeIdentity(rt);
    if (identity == nullptr) [[unlikely]] {
      return serializable.TSerializable::toJSValue(rt);
    }

    if (const auto *cachedValue = find(*identity)) {
      return facebook::jsi::Value(rt, *cachedValue);
    }

    auto jsValue = serializable.TSerializable::toJSValue(rt);
    store(*identity, facebook::jsi::Value(rt, jsValue));

    return jsValue;
  }
};

#endif

template <typename TSerializable>
  requires std::is_base_of_v<Serializable, TSerializable>
class RetainingSerializable : virtual public TSerializable {
 private:
  std::unique_ptr<RetainingSerializableStore<TSerializable>> store_{
      std::make_unique<RetainingSerializableStore<TSerializable>>()};

 public:
  template <typename... Args>
  explicit RetainingSerializable(facebook::jsi::Runtime &rt, Args &&...args)
      : TSerializable(rt, std::forward<Args>(args)...) {}

  ~RetainingSerializable() override = default;

  facebook::jsi::Value toJSValue(facebook::jsi::Runtime &rt) override {
    return store_->getOrStore(rt, *this);
  }
};

} // namespace worklets
