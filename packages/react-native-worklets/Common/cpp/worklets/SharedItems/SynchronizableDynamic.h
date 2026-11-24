#pragma once

#include <worklets/SharedItems/Synchronizable.h>

#include <memory>

namespace worklets {

class SynchronizableDynamic final : public Synchronizable {
 public:
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
  explicit SynchronizableDynamic(const std::shared_ptr<Serializable> &value);
  ~SynchronizableDynamic() override;
#else
  explicit SynchronizableDynamic(const std::shared_ptr<Serializable> &value) : Synchronizable(false), value_(value) {}
#endif

  SynchronizableValue getDirty() override;

  SynchronizableValue getBlocking() override;

  void setDirty(const SynchronizableFixedValue &value) override;

  void setBlocking(const std::shared_ptr<Serializable> &value) override;

  void setBlocking(const SynchronizableFixedValue &value) override;

 private:
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
  WorkletsRustDynamic *value_;
#else
  std::shared_ptr<Serializable> value_;
#endif
};

} // namespace worklets
