#pragma once

#include <worklets_rust_registry.h>

#include <memory>
#include <string>

namespace worklets {

// Guards never escape their owning RuntimeManager call or cross threads.
class RustRegistry {
 public:
  explicit RustRegistry(uint64_t firstId) : registry_(worklets_rust_registry_new(firstId)) {}
  ~RustRegistry() {
    worklets_rust_registry_release(registry_);
  }
  RustRegistry(const RustRegistry &) = delete;
  RustRegistry &operator=(const RustRegistry &) = delete;

  class Read {
   public:
    explicit Read(const WorkletsRustRegistry *registry) : read_(worklets_rust_registry_read(registry)) {}
    ~Read() {
      worklets_rust_registry_read_release(read_);
    }
    Read(const Read &) = delete;
    Read &operator=(const Read &) = delete;
    bool contains(uint64_t id) const {
      return worklets_rust_registry_contains(read_, id);
    }
    void visit(bool all, uint64_t id, uintptr_t context, void (*fn)(uintptr_t, uint64_t, uintptr_t)) const {
      worklets_rust_registry_visit(read_, all, id, context, fn);
    }

   private:
    WorkletsRustRegistryRead *read_;
  };

  Read read() const {
    return Read(registry_);
  }
  uint64_t nextId() {
    return worklets_rust_registry_next_id(registry_);
  }
  void created(uint64_t id) {
    worklets_rust_registry_created(registry_, id);
  }
  void destroyed(uint64_t id) {
    worklets_rust_registry_destroyed(registry_, id);
  }

  void appendUpdate(const std::string &code, const std::string &source) {
    worklets_rust_registry_append_update(
        registry_,
        reinterpret_cast<const uint8_t *>(code.data()),
        code.size(),
        reinterpret_cast<const uint8_t *>(source.data()),
        source.size());
  }

  template <typename Fn>
  void replayUpdates(Fn &&fn) const {
    const std::unique_ptr<WorkletsRustRegistryUpdates, decltype(&worklets_rust_registry_updates_release)> updates(
        worklets_rust_registry_updates(registry_), worklets_rust_registry_updates_release);
    const auto count = worklets_rust_registry_updates_len(updates.get());
    for (size_t i = 0; i < count; ++i) {
      size_t codeSize, sourceSize;
      const auto *code = worklets_rust_registry_update_bytes(updates.get(), i, false, &codeSize);
      const auto *source = worklets_rust_registry_update_bytes(updates.get(), i, true, &sourceSize);
      fn(std::string(reinterpret_cast<const char *>(code), codeSize),
         std::string(reinterpret_cast<const char *>(source), sourceSize));
    }
  }

  template <typename T>
  bool ready(uint64_t id, const std::shared_ptr<T> &runtime) {
    auto weak = std::make_unique<std::weak_ptr<T>>(runtime);
    WorkletsRustWeakRuntime cookie{reinterpret_cast<uintptr_t>(weak.release()), [](uintptr_t context) {
                                     delete reinterpret_cast<std::weak_ptr<T> *>(context);
                                   }};
    return worklets_rust_registry_ready(registry_, id, cookie);
  }

 private:
  WorkletsRustRegistry *registry_;
};

} // namespace worklets
