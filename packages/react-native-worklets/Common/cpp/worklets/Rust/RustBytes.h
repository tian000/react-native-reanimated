#pragma once

#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE

#include <worklets_rust_bytes.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <string>

namespace worklets {

// Engine-independent snapshot. This class never owns or exposes a JSI handle.
// Borrowed data remains valid for the lifetime of this object.
class RustBytes {
 public:
  RustBytes(const uint8_t *data, size_t size) : bytes_(worklets_rust_bytes_new(data, size)) {
    if (!bytes_) {
      throw std::invalid_argument("[Worklets] Invalid Rust byte snapshot.");
    }
  }

  explicit RustBytes(const std::string &value)
      : RustBytes(reinterpret_cast<const uint8_t *>(value.data()), value.size()) {}

  const uint8_t *data() const noexcept {
    return worklets_rust_bytes_data(bytes_.get());
  }

  size_t size() const noexcept {
    return worklets_rust_bytes_len(bytes_.get());
  }

 private:
  struct Deleter {
    void operator()(WorkletsRustBytes *bytes) const noexcept {
      worklets_rust_bytes_release(bytes);
    }
  };
  std::unique_ptr<WorkletsRustBytes, Deleter> bytes_;
};

} // namespace worklets

#endif
