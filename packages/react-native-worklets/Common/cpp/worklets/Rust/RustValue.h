#pragma once
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
#include <worklets_rust_values.h>
#include <cstdint>
#include <cstring>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>
namespace worklets {
class Serializable;
// Transitional mixed graph: Rust owns ordered payload storage; each child
// cookie owns a C++ shared_ptr wrapper. Engine-aware lifetime/identity remain
// the responsibility of Serializable, never a Rust Send/Sync assertion.
class RustValue {
 public:
  using Child = std::shared_ptr<Serializable>;
  RustValue(
      uint32_t kind = 0,
      uint64_t bits = 0,
      const std::vector<std::string> &texts = {},
      const std::vector<Child> &children = {},
      uint64_t hasText = UINT64_MAX) {
    std::vector<WorkletsRustText> views;
    views.reserve(texts.size());
    for (const auto &text : texts) {
      views.push_back({reinterpret_cast<const uint8_t *>(text.data()), text.size()});
    }
    std::vector<std::unique_ptr<Child>> owners;
    std::vector<WorkletsRustChild> edges;
    owners.reserve(children.size());
    edges.reserve(children.size());
    for (const auto &child : children) {
      owners.push_back(std::make_unique<Child>(child));
      edges.push_back({reinterpret_cast<uintptr_t>(owners.back().get()), dropChild});
    }
    value_.reset(worklets_rust_value_new(kind, bits, views.data(), views.size(), hasText, edges.data(), edges.size()));
    if (!value_) {
      throw std::invalid_argument("[Worklets] Invalid Rust value snapshot.");
    }
    for (auto &owner : owners) {
      (void)owner.release();
    }
  }
  uint32_t kind() const {
    return worklets_rust_value_kind(value_.get());
  }
  uint64_t bits() const {
    return worklets_rust_value_bits(value_.get());
  }
  size_t size() const {
    return worklets_rust_value_len(value_.get());
  }
  Child child(size_t i) const {
    uintptr_t cookie = 0;
    if (worklets_rust_value_child(value_.get(), i, &cookie) != 1) {
      throw std::out_of_range("[Worklets] Rust child index.");
    }
    return *reinterpret_cast<const Child *>(cookie);
  }
  std::optional<std::string> text(size_t i) const {
    WorkletsRustText view{};
    const auto status = worklets_rust_value_text(value_.get(), i, &view);
    if (status < 0) {
      throw std::out_of_range("[Worklets] Rust text index.");
    }
    if (!status) {
      return std::nullopt;
    }
    return std::string(reinterpret_cast<const char *>(view.data), view.len);
  }
  static uint64_t numberBits(double number) {
    uint64_t bits;
    static_assert(sizeof(bits) == sizeof(number));
    std::memcpy(&bits, &number, sizeof(bits));
    return bits;
  }
  double number() const {
    auto raw = bits();
    double number;
    std::memcpy(&number, &raw, sizeof(number));
    return number;
  }

 private:
  static void dropChild(uintptr_t cookie) noexcept {
    delete reinterpret_cast<Child *>(cookie);
  }
  struct Deleter {
    void operator()(WorkletsRustValue *value) const noexcept {
      worklets_rust_value_release(value);
    }
  };
  std::unique_ptr<WorkletsRustValue, Deleter> value_;
};
// Non-owning indexed view over Rust's ordered child storage. No cached vector.
class RustList {
 public:
  explicit RustList(const std::vector<RustValue::Child> &children = {}) : value_(0, 0, {}, children) {}
  size_t size() const {
    return value_.size();
  }
  RustValue::Child operator[](size_t i) const {
    return value_.child(i);
  }

 private:
  RustValue value_;
};
class RustPairs {
 public:
  explicit RustPairs(const std::vector<std::pair<RustValue::Child, RustValue::Child>> &pairs = {})
      : value_(0, 0, {}, flatten(pairs)) {}
  size_t size() const {
    return value_.size() / 2;
  }
  std::pair<RustValue::Child, RustValue::Child> operator[](size_t i) const {
    return {value_.child(i * 2), value_.child(i * 2 + 1)};
  }

 private:
  static std::vector<RustValue::Child> flatten(
      const std::vector<std::pair<RustValue::Child, RustValue::Child>> &pairs) {
    std::vector<RustValue::Child> result;
    result.reserve(pairs.size() * 2);
    for (const auto &pair : pairs) {
      result.push_back(pair.first);
      result.push_back(pair.second);
    }
    return result;
  }
  RustValue value_;
};
class RustProperties {
 public:
  explicit RustProperties(const std::vector<std::pair<std::string, RustValue::Child>> &properties = {})
      : value_(0, 0, keys(properties), children(properties)) {}
  size_t size() const {
    return value_.size();
  }
  std::pair<std::string, RustValue::Child> operator[](size_t i) const {
    return {*value_.text(i), value_.child(i)};
  }

 private:
  static std::vector<std::string> keys(const std::vector<std::pair<std::string, RustValue::Child>> &properties) {
    std::vector<std::string> result;
    result.reserve(properties.size());
    for (const auto &property : properties) {
      result.push_back(property.first);
    }
    return result;
  }
  static std::vector<RustValue::Child> children(
      const std::vector<std::pair<std::string, RustValue::Child>> &properties) {
    std::vector<RustValue::Child> result;
    result.reserve(properties.size());
    for (const auto &property : properties) {
      result.push_back(property.second);
    }
    return result;
  }
  RustValue value_;
};
} // namespace worklets
#endif
