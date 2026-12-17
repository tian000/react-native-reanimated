#pragma once

#include <algorithm>
#include <cstddef>
#include <limits>
#include <memory>
#include <new>
#include <string>
#include <type_traits>
#include <vector>

namespace worklets {

/**
 * Root-owned geometric bump allocator backed by singly-linked slabs.
 *
 * - Lazy first slab allocation (0 heap allocations if unused).
 * - Geometric slab growth (4 KB initial, doubling up to 1 MB).
 * - Dedicated slabs for oversized requests so remaining space in the current
 *   slab is preserved.
 * - O(slabs) bulk deallocation on destruction; individual deallocations are
 *   no-ops.
 * - Zero virtual calls; no std::pmr dependency (compatible with iOS 15.1+ and
 *   Android NDK).
 */
class BumpArena {
 public:
  static constexpr std::size_t kDefaultInitialSlabSize = 4096;
  static constexpr std::size_t kMaxSlabSize = 1024 * 1024;

  explicit BumpArena(std::size_t initialSlabSize = kDefaultInitialSlabSize) noexcept
      : nextSlabSize_(std::max<std::size_t>(initialSlabSize, 64)) {}

  BumpArena(const BumpArena &) = delete;
  BumpArena &operator=(const BumpArena &) = delete;
  BumpArena(BumpArena &&) = delete;
  BumpArena &operator=(BumpArena &&) = delete;

  ~BumpArena() noexcept {
    Slab *slab = head_;
    while (slab != nullptr) {
      Slab *next = slab->next;
      ::operator delete(slab);
      slab = next;
    }
  }

  [[nodiscard]] void *allocate(std::size_t bytes, std::size_t alignment) {
    const std::size_t reqBytes = bytes == 0 ? 1 : bytes;
    const std::size_t reqAlign = alignment == 0 ? 1 : alignment;

    if (cur_ != nullptr) [[likely]] {
      void *ptr = cur_;
      std::size_t space = static_cast<std::size_t>(end_ - cur_);
      if (std::align(reqAlign, reqBytes, ptr, space) != nullptr) [[likely]] {
        cur_ = static_cast<std::byte *>(ptr) + reqBytes;
        return ptr;
      }
    }

    return allocateSlow(reqBytes, reqAlign);
  }

 private:
  struct Slab {
    Slab *next;
  };

  [[nodiscard]] static Slab *allocateSlab(std::size_t payloadBytes, std::size_t alignment, std::size_t &outTotalBytes) {
    const std::size_t overhead = sizeof(Slab) + (alignment - 1);
    if (payloadBytes > std::numeric_limits<std::size_t>::max() - overhead) {
      throw std::bad_alloc();
    }
    outTotalBytes = overhead + payloadBytes;
    void *raw = ::operator new(outTotalBytes);
    return ::new (raw) Slab{nullptr};
  }

  [[nodiscard]] void *allocateSlow(std::size_t bytes, std::size_t alignment) {
    // If this single request is large and the current slab still has useful
    // headroom, give the request its own dedicated slab without discarding the
    // current slab.
    const bool keepCurrentSlab =
        head_ != nullptr && bytes > (nextSlabSize_ / 2) && static_cast<std::size_t>(end_ - cur_) >= 64;

    if (keepCurrentSlab) {
      std::size_t totalBytes = 0;
      Slab *dedicated = allocateSlab(bytes, alignment, totalBytes);
      dedicated->next = head_->next;
      head_->next = dedicated;

      std::byte *base = reinterpret_cast<std::byte *>(dedicated) + sizeof(Slab);
      void *ptr = base;
      std::size_t space = totalBytes - sizeof(Slab);
      void *aligned = std::align(alignment, bytes, ptr, space);
      if (aligned == nullptr) {
        throw std::bad_alloc();
      }
      return aligned;
    }

    const std::size_t slabPayload = std::max(nextSlabSize_, bytes);
    std::size_t totalBytes = 0;
    Slab *slab = allocateSlab(slabPayload, alignment, totalBytes);
    slab->next = head_;
    head_ = slab;

    if (nextSlabSize_ < kMaxSlabSize) {
      nextSlabSize_ = std::min(nextSlabSize_ * 2, kMaxSlabSize);
    }

    std::byte *base = reinterpret_cast<std::byte *>(slab) + sizeof(Slab);
    std::byte *slabEnd = reinterpret_cast<std::byte *>(slab) + totalBytes;
    void *ptr = base;
    std::size_t space = static_cast<std::size_t>(slabEnd - base);
    void *aligned = std::align(alignment, bytes, ptr, space);
    if (aligned == nullptr) {
      throw std::bad_alloc();
    }
    cur_ = static_cast<std::byte *>(aligned) + bytes;
    end_ = slabEnd;
    return aligned;
  }

  Slab *head_{nullptr};
  std::byte *cur_{nullptr};
  std::byte *end_{nullptr};
  std::size_t nextSlabSize_{kDefaultInitialSlabSize};
};

/**
 * Standard-conforming C++20 stateless-handle allocator backed by a BumpArena.
 *
 * Compatible with std::vector<T, ArenaAllocator<T>> and
 * std::basic_string<char, std::char_traits<char>, ArenaAllocator<char>>
 * on both Apple libc++ (iOS 15.1+) and Android NDK libc++.
 */
template <typename T>
class ArenaAllocator {
 public:
  using value_type = T;
  using size_type = std::size_t;
  using difference_type = std::ptrdiff_t;

  using propagate_on_container_copy_assignment = std::false_type;
  using propagate_on_container_move_assignment = std::true_type;
  using propagate_on_container_swap = std::true_type;
  using is_always_equal = std::false_type;

  template <typename U>
  struct rebind {
    using other = ArenaAllocator<U>;
  };

  explicit ArenaAllocator(BumpArena &arena) noexcept : arena_(&arena) {}
  explicit ArenaAllocator(BumpArena *arena) noexcept : arena_(arena) {}

  ArenaAllocator(const ArenaAllocator &) noexcept = default;
  ArenaAllocator &operator=(const ArenaAllocator &) noexcept = default;

  template <typename U>
  ArenaAllocator(const ArenaAllocator<U> &other) noexcept : arena_(other.arena()) {}

  [[nodiscard]] T *allocate(std::size_t n) {
    if (n == 0) {
      return nullptr;
    }
    if (n > std::numeric_limits<std::size_t>::max() / sizeof(T)) {
      throw std::bad_array_new_length();
    }
    return static_cast<T *>(arena_->allocate(n * sizeof(T), alignof(T)));
  }

  void deallocate(T *, std::size_t) noexcept {
    // Reclaimed in bulk when the root BumpArena is destroyed.
  }

  [[nodiscard]] BumpArena *arena() const noexcept {
    return arena_;
  }

  template <typename U>
  [[nodiscard]] bool operator==(const ArenaAllocator<U> &other) const noexcept {
    return arena_ == other.arena();
  }

  template <typename U>
  [[nodiscard]] bool operator!=(const ArenaAllocator<U> &other) const noexcept {
    return arena_ != other.arena();
  }

 private:
  BumpArena *arena_;
};

template <typename T>
using ArenaVector = std::vector<T, ArenaAllocator<T>>;

using ArenaString = std::basic_string<char, std::char_traits<char>, ArenaAllocator<char>>;

} // namespace worklets
