#pragma once
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
#include <worklets_rust_nodes.h>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <typeinfo>
#include <utility>
#include <vector>
namespace facebook::jsi {
class Runtime;
class Value;
} // namespace facebook::jsi
namespace worklets {
class Serializable;
class RustNode;
struct RustNodeAdoptTag {};
// One synchronous external capture. Recursive serialization shares this frame;
// reentrant external entrypoints push a distinct frame, even on the same runtime.
class RustNodeCaptureScope {
 public:
  explicit RustNodeCaptureScope(facebook::jsi::Runtime &runtime) : RustNodeCaptureScope(&runtime) {}
  // nullptr supports engine-independent native captures and host conformance tests.
  explicit RustNodeCaptureScope(const facebook::jsi::Runtime *runtime) noexcept;
  ~RustNodeCaptureScope();
  RustNodeCaptureScope(const RustNodeCaptureScope &) = delete;
  RustNodeCaptureScope &operator=(const RustNodeCaptureScope &) = delete;
  const facebook::jsi::Runtime *runtime() const noexcept {
    return runtime_;
  }

 private:
  friend class RustNode;
  static thread_local RustNodeCaptureScope *current_;
  RustNodeCaptureScope *previous_;
  const facebook::jsi::Runtime *runtime_;
  WorkletsRustArena *arena_ = nullptr;
};
// Sibling interface on internal concrete facades. StableApi::Serializable's
// fields, vtable and ABI stay untouched. Subclasses must not silently detach.
class RustNodeProvider {
 public:
  virtual const RustNode *rustNodeForEmbedding() const noexcept = 0;
  virtual ~RustNodeProvider() = default;
};
class RustNode {
 public:
  using Child = std::shared_ptr<Serializable>;
  // Default undefined is an allocation-free immediate, independent of captures.
  RustNode();
  explicit RustNode(WorkletsRustArenaNode owned);
  ~RustNode();
  RustNode(const RustNode &other);
  RustNode &operator=(const RustNode &other);
  RustNode(RustNode &&other) noexcept;
  RustNode &operator=(RustNode &&other) noexcept;
  static RustNode make(
      uint32_t kind,
      uint64_t bits = 0,
      const std::vector<std::string> &texts = {},
      const std::vector<Child> &children = {},
      size_t aux1 = 0,
      size_t aux2 = 0,
      uint64_t present = UINT64_MAX);
  // Fixed-field callsites borrow their text arguments for the synchronous copy,
  // without first allocating a vector<string> or copying long strings.
  static RustNode make(
      uint32_t kind,
      uint64_t bits,
      std::initializer_list<std::string_view> texts,
      const std::vector<Child> &children = {},
      size_t aux1 = 0,
      size_t aux2 = 0,
      uint64_t present = UINT64_MAX);
  static RustNode bytes(const uint8_t *bytes, size_t size, const std::string *typeName, size_t offset, size_t length);
  static RustNode object(const std::vector<std::pair<std::string, Child>> &properties);
  static RustNode map(const std::vector<std::pair<Child, Child>> &pairs);
  static uint64_t numberBits(double number) {
    uint64_t bits;
    static_assert(sizeof(bits) == sizeof(number));
    std::memcpy(&bits, &number, sizeof(bits));
    return bits;
  }
  WorkletsRustNodeView view() const;
  bool detachable() const noexcept {
    return worklets_rust_arena_node_detachable(node_) != 0;
  }
  size_t size() const {
    return worklets_rust_arena_node_len(node_);
  }
  std::optional<std::string> text(size_t index) const;
  WorkletsRustNodeText borrowedText(size_t index) const;
  Child operator[](size_t index) const;
  // Synchronous borrowed traversal: owning facade/root must remain live through
  // all JSI callbacks until return. No borrowed data escapes these methods.
  facebook::jsi::Value childToJSValue(facebook::jsi::Runtime &rt, size_t index) const;
  facebook::jsi::Value toJSValue(facebook::jsi::Runtime &rt) const;

 private:
  class Construction;
  static void dropChild(uintptr_t cookie) noexcept;
  static WorkletsRustArenaEdge borrowOrOwnChild(const Child &child);
  static RustNode construct(
      WorkletsRustNodeView view,
      const WorkletsRustNodeText *texts,
      size_t textCount,
      const WorkletsRustArenaEdge *edges,
      size_t edgeCount,
      bool joinCapture = true);
  WorkletsRustArenaNode node_;
};
// Preserves concrete RTTI required by internal batching and StableApi extracts.
std::shared_ptr<Serializable> serializableFromRustNode(RustNode node);
} // namespace worklets
#endif
