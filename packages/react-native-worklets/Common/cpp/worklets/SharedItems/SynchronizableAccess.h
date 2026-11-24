#pragma once

#include <condition_variable>
#include <mutex>
#include <thread>

#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
#include <worklets_rust_synchronizable.h>
#endif

namespace worklets {

class SynchronizableAccess {
 public:
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
  SynchronizableAccess() : rustAccess_(worklets_rust_access_new()) {}
  ~SynchronizableAccess() {
    worklets_rust_access_release(rustAccess_);
  }
  SynchronizableAccess(const SynchronizableAccess &) = delete;
  SynchronizableAccess &operator=(const SynchronizableAccess &) = delete;
#endif
  /**
   * Allows you to imperatively lock the synchronizable to perform a
   * transaction.
   */
  void lock();

  /**
   * Unlocks the synchronizable after an imperative lock when the transaction is
   * complete.
   */
  void unlock();

 protected:
  void getBlockingBefore();
  void getBlockingAfter();

  void setDirtyBefore();
  void setDirtyAfter();

  void setBlockingBefore();
  void setBlockingAfter();

 private:
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
  WorkletsRustAccess *rustAccess_;
#else
  int blockingReaders_{0};
  int dirtyWriters_{0};
  bool blockingWriter_{false};
  bool imperativelyLocked_{false};
  std::thread::id imperativeOwner_{};
  std::mutex accessLock_;
  std::condition_variable queue_;
#endif
};

} // namespace worklets
