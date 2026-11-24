#pragma once
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
#include <worklets_rust_storage.h>
#include <memory>
#include <stdexcept>
namespace worklets {
// T is a foreign box, with any engine-aware cleanup supplied by its destructor.
// Rust owns registration order/publication and pins; it never dereferences T.
template <class T>
class RustStorage {
 public:
  class Snapshot {
   public:
    explicit Snapshot(WorkletsRustStorageSnapshot *snapshot) : snapshot_(snapshot) {
      if (!snapshot_) {
        throw std::runtime_error("[Worklets] Invalid Rust storage snapshot.");
      }
    }
    size_t size() const {
      return worklets_rust_storage_snapshot_len(snapshot_.get());
    }
    const T &operator[](size_t i) const {
      uintptr_t cookie = 0;
      if (worklets_rust_storage_snapshot_get(snapshot_.get(), i, &cookie) != 1) {
        throw std::out_of_range("[Worklets] Rust storage index.");
      }
      return *reinterpret_cast<const T *>(cookie);
    }

   private:
    struct Deleter {
      void operator()(WorkletsRustStorageSnapshot *s) const noexcept {
        worklets_rust_storage_snapshot_release(s);
      }
    };
    std::unique_ptr<WorkletsRustStorageSnapshot, Deleter> snapshot_;
  };
  RustStorage() : storage_(worklets_rust_storage_new()) {}
  void push(std::unique_ptr<T> entry) {
    if (worklets_rust_storage_push(storage_.get(), reinterpret_cast<uintptr_t>(entry.get()), drop) != 1) {
      throw std::runtime_error("[Worklets] Invalid Rust storage entry.");
    }
    (void)entry.release();
  }
  const T *find(uintptr_t query, int32_t (*equal)(uintptr_t, uintptr_t)) const {
    uintptr_t cookie = 0;
    if (worklets_rust_storage_find(storage_.get(), query, equal, &cookie) != 1) {
      return nullptr;
    }
    return reinterpret_cast<const T *>(cookie);
  }
  Snapshot snapshot() const {
    return Snapshot(worklets_rust_storage_snapshot(storage_.get()));
  }

 private:
  static void drop(uintptr_t cookie) noexcept {
    delete reinterpret_cast<T *>(cookie);
  }
  struct Deleter {
    void operator()(WorkletsRustStorage *s) const noexcept {
      worklets_rust_storage_release(s);
    }
  };
  std::unique_ptr<WorkletsRustStorage, Deleter> storage_;
};
} // namespace worklets
#endif
