#include <worklets/Rust/RustNode.h>
#if defined(WORKLETS_RUST_PROTOTYPE) && WORKLETS_RUST_PROTOTYPE
#include <jsi/jsi.h>
#include <worklets/SharedItems/Serializable/Serializable.h>
#include <worklets/SharedItems/Serializable/SerializableArray.h>
#include <worklets/SharedItems/Serializable/SerializableArrayBuffer.h>
#include <worklets/SharedItems/Serializable/SerializableBigInt.h>
#include <worklets/SharedItems/Serializable/SerializableError.h>
#include <worklets/SharedItems/Serializable/SerializableMap.h>
#include <worklets/SharedItems/Serializable/SerializableObject.h>
#include <worklets/SharedItems/Serializable/SerializableRegExp.h>
#include <worklets/SharedItems/Serializable/SerializableScalar.h>
#include <worklets/SharedItems/Serializable/SerializableSet.h>
#include <worklets/SharedItems/Serializable/SerializableString.h>
#include <array>
#include <limits>
namespace worklets {
using namespace facebook;
namespace {
// Common nodes need no descriptor allocations. Larger nodes allocate each
// descriptor array once, without copying the source strings/shared_ptrs.
template <typename T>
class NodeDescriptors {
 public:
  explicit NodeDescriptors(size_t count) : heap_(count > inline_.size() ? new T[count] : nullptr) {}
  T *data() noexcept {
    return heap_ ? heap_.get() : inline_.data();
  }

 private:
  std::array<T, 8> inline_;
  std::unique_ptr<T[]> heap_;
};

} // namespace
class RustNode::Construction {
 public:
  Construction(size_t textCount, size_t edgeCount) : texts_(textCount), edges_(edgeCount), textCount_(textCount) {}
  Construction(const Construction &) = delete;
  Construction &operator=(const Construction &) = delete;
  ~Construction() {
    // Until new succeeds, the descriptors themselves own foreign cookies.
    // Native handles only borrow the source children for this synchronous call.
    for (size_t i = 0; i < edgeCount_; ++i) {
      const auto &edge = edges_.data()[i];
      if (edge.drop) {
        edge.drop(edge.context);
      }
    }
  }
  void text(size_t index, std::string_view text) noexcept {
    texts_.data()[index] = {reinterpret_cast<const uint8_t *>(text.data()), text.size()};
  }
  void edge(WorkletsRustArenaEdge edge) noexcept {
    edges_.data()[edgeCount_++] = edge;
  }
  RustNode finish(WorkletsRustNodeView view) {
    RustNode node = construct(view, texts_.data(), textCount_, edges_.data(), edgeCount_);
    // A rejected constructor throws above, leaving all cookies guarded.
    edgeCount_ = 0;
    return node;
  }

 private:
  NodeDescriptors<WorkletsRustNodeText> texts_;
  NodeDescriptors<WorkletsRustArenaEdge> edges_;
  size_t textCount_;
  size_t edgeCount_ = 0;
};
thread_local RustNodeCaptureScope *RustNodeCaptureScope::current_ = nullptr;
RustNodeCaptureScope::RustNodeCaptureScope(const jsi::Runtime *runtime) noexcept
    : previous_(current_), runtime_(runtime) {
  // A nested capture may hide a reference to this arena inside a foreign
  // wrapper, then return a pure sibling node. Freeze the ancestor before that
  // can happen, so importing the sibling later cannot form an ownership cycle.
  if (previous_ && previous_->arena_) {
    worklets_rust_arena_seal(previous_->arena_);
  }
  current_ = this;
}
RustNodeCaptureScope::~RustNodeCaptureScope() {
  // Pop first: foreign cleanup may reenter serialization and must never reuse a
  // frame being destroyed. Escaped node descriptors independently pin arenas.
  current_ = previous_;
  if (arena_) {
    worklets_rust_arena_seal(arena_);
    worklets_rust_arena_release(arena_);
  }
}
RustNode RustNode::construct(
    WorkletsRustNodeView view,
    const WorkletsRustNodeText *texts,
    size_t textCount,
    const WorkletsRustArenaEdge *edges,
    size_t edgeCount,
    bool joinCapture) {
  auto *capture = joinCapture ? RustNodeCaptureScope::current_ : nullptr;
  const bool emptyContainer = view.kind == WORKLETS_NODE_ARRAY || view.kind == WORKLETS_NODE_OBJECT;
  if ((!capture || emptyContainer) && textCount == 0 && edgeCount == 0) {
    WorkletsRustArenaNode immediate{};
    const auto status = worklets_rust_arena_node_immediate(view, &immediate);
    if (status == 1) {
      return RustNode(immediate);
    }
    if (status == -1) {
      throw std::invalid_argument("[Worklets] Invalid Rust ordinary immediate.");
    }
    // A 32-bit descriptor cannot hold every 64-bit payload: retain the exact
    // bits through the existing arena path instead of truncating the value.
    // Empty payloads also bypass active capture: no segment is created, sealed
    // or pinned. Reconstruction still creates a fresh mutable JS container.
  }
  std::unique_ptr<WorkletsRustArena, decltype(&worklets_rust_arena_release)> isolated(
      nullptr, worklets_rust_arena_release);
  auto *arena = capture ? capture->arena_ : nullptr;
  auto rotate = [&] {
    auto *next = worklets_rust_arena_new();
    if (!next) {
      throw std::bad_alloc();
    }
    if (capture) {
      auto *previous = std::exchange(capture->arena_, next);
      worklets_rust_arena_release(previous);
      // Foreign cleanup may construct another node on this frame.
      arena = capture->arena_;
    } else {
      arena = next;
      isolated.reset(next);
    }
  };
  if (!arena) {
    rotate();
  }
  for (;;) {
    // External snapshots are immutable imports. Same-segment edges stay local
    // indices and must not freeze the segment during recursive construction.
    for (size_t i = 0; i < edgeCount; ++i) {
      if (edges[i].node.arena && edges[i].node.arena != arena) {
        worklets_rust_arena_seal(edges[i].node.arena);
      }
    }
    WorkletsRustArenaNode out{};
    const auto status = worklets_rust_arena_append(arena, view, texts, textCount, edges, edgeCount, &out);
    if (status == 1) {
      if (!capture) {
        worklets_rust_arena_seal(arena);
      } else if (worklets_rust_arena_node_detachable(out) == 0 && capture->arena_ == arena) {
        // Sensitive nodes already seal their own segment. The capture frame
        // must not prolong foreign weak identities beyond actual node owners.
        capture->arena_ = nullptr;
        worklets_rust_arena_release(arena);
      }
      return RustNode(out);
    }
    if (status != 0) {
      throw std::invalid_argument("[Worklets] Invalid Rust ordinary node.");
    }
    // Reads or foreign edges seal a segment. Cookies remain C++-owned across
    // retries, and a fresh segment cannot be referenced by an existing wrapper.
    rotate();
  }
}
// Default placeholders never join an active snapshot and allocate nothing on
// 32-bit or 64-bit hosts. The static marker cannot retain a capture arena.
RustNode::RustNode()
    : RustNode(construct({WORKLETS_NODE_UNDEFINED, 0, 0, 0, UINT64_MAX}, nullptr, 0, nullptr, 0, false)) {}
RustNode::RustNode(WorkletsRustArenaNode owned) : node_(owned) {
  if (!node_.arena) {
    throw std::invalid_argument("[Worklets] Invalid Rust ordinary node.");
  }
}
RustNode::~RustNode() {
  worklets_rust_arena_node_release(node_);
}
RustNode::RustNode(const RustNode &other) : RustNode(worklets_rust_arena_node_clone(other.node_)) {}
RustNode::RustNode(RustNode &&other) noexcept : node_(std::exchange(other.node_, {})) {}
RustNode &RustNode::operator=(RustNode &&other) noexcept {
  if (this != &other) {
    const auto previous = std::exchange(node_, std::exchange(other.node_, {}));
    worklets_rust_arena_node_release(previous);
  }
  return *this;
}
RustNode &RustNode::operator=(const RustNode &other) {
  if (this != &other) {
    RustNode copy(other);
    std::swap(node_, copy.node_);
  }
  return *this;
}
void RustNode::dropChild(uintptr_t cookie) noexcept {
  delete reinterpret_cast<Child *>(cookie);
}
WorkletsRustArenaEdge RustNode::borrowOrOwnChild(const Child &child) {
  if (!child) {
    throw std::invalid_argument("[Worklets] Null serializable child.");
  }
  const auto *provider = dynamic_cast<const RustNodeProvider *>(child.get());
  const auto *native = provider ? provider->rustNodeForEmbedding() : nullptr;
  if (native) {
    return {native->node_, 0, nullptr};
  }
  return {{nullptr, 0}, reinterpret_cast<uintptr_t>(new Child(child)), dropChild};
}
RustNode RustNode::make(
    uint32_t kind,
    uint64_t bits,
    const std::vector<std::string> &texts,
    const std::vector<Child> &children,
    size_t aux1,
    size_t aux2,
    uint64_t present) {
  Construction inputs(texts.size(), children.size());
  for (size_t i = 0; i < texts.size(); ++i) {
    inputs.text(i, texts[i]);
  }
  for (const auto &child : children) {
    inputs.edge(borrowOrOwnChild(child));
  }
  return inputs.finish({kind, bits, aux1, aux2, present});
}
RustNode RustNode::make(
    uint32_t kind,
    uint64_t bits,
    std::initializer_list<std::string_view> texts,
    const std::vector<Child> &children,
    size_t aux1,
    size_t aux2,
    uint64_t present) {
  Construction inputs(texts.size(), children.size());
  size_t index = 0;
  for (const auto text : texts) {
    inputs.text(index++, text);
  }
  for (const auto &child : children) {
    inputs.edge(borrowOrOwnChild(child));
  }
  return inputs.finish({kind, bits, aux1, aux2, present});
}
RustNode RustNode::bytes(const uint8_t *bytes, size_t size, const std::string *name, size_t offset, size_t length) {
  const WorkletsRustNodeText fields[] = {
      {bytes, size},
      {name ? reinterpret_cast<const uint8_t *>(name->data()) : nullptr, name ? name->size() : 0},
  };
  return construct(
      {WORKLETS_NODE_BYTES, 0, offset, length, name ? UINT64_C(3) : UINT64_C(1)}, fields, name ? 2 : 1, nullptr, 0);
}
RustNode RustNode::object(const std::vector<std::pair<std::string, Child>> &properties) {
  Construction inputs(properties.size(), properties.size());
  for (size_t i = 0; i < properties.size(); ++i) {
    inputs.text(i, properties[i].first);
    inputs.edge(borrowOrOwnChild(properties[i].second));
  }
  return inputs.finish({WORKLETS_NODE_OBJECT, 0, 0, 0, UINT64_MAX});
}
RustNode RustNode::map(const std::vector<std::pair<Child, Child>> &pairs) {
  if (pairs.size() > std::numeric_limits<size_t>::max() / 2) {
    throw std::length_error("[Worklets] Too many Rust map entries.");
  }
  Construction inputs(0, pairs.size() * 2);
  for (const auto &pair : pairs) {
    inputs.edge(borrowOrOwnChild(pair.first));
    inputs.edge(borrowOrOwnChild(pair.second));
  }
  return inputs.finish({WORKLETS_NODE_MAP, 0, 0, 0, UINT64_MAX});
}
WorkletsRustNodeView RustNode::view() const {
  WorkletsRustNodeView out{};
  if (worklets_rust_arena_node_view(node_, &out) != 1) {
    throw std::runtime_error("[Worklets] Invalid Rust node view.");
  }
  return out;
}
std::optional<std::string> RustNode::text(size_t index) const {
  WorkletsRustNodeText out{};
  const auto status = worklets_rust_arena_node_text(node_, index, &out);
  if (status < 0) {
    throw std::out_of_range("[Worklets] Rust node text index.");
  }
  if (status == 0) {
    return std::nullopt;
  }
  return std::string(reinterpret_cast<const char *>(out.data), out.len);
}
WorkletsRustNodeText RustNode::borrowedText(size_t index) const {
  WorkletsRustNodeText out{};
  if (worklets_rust_arena_node_text(node_, index, &out) != 1) {
    throw std::out_of_range("[Worklets] Rust node text index.");
  }
  return out;
}
RustNode::Child RustNode::operator[](size_t index) const {
  WorkletsRustArenaNode native{};
  if (worklets_rust_arena_node_child(node_, index, &native) == 1) {
    return serializableFromRustNode(RustNode(native));
  }
  uintptr_t cookie = 0;
  if (worklets_rust_arena_node_foreign(node_, index, &cookie) != 1) {
    throw std::out_of_range("[Worklets] Rust node child index.");
  }
  return *reinterpret_cast<const Child *>(cookie);
}

namespace {
void defineOwnDataProperty(jsi::Runtime &rt, const jsi::Object &target, const std::string &key, jsi::Value value) {
  jsi::Object descriptor(rt);
  descriptor.setProperty(rt, "configurable", true);
  descriptor.setProperty(rt, "enumerable", true);
  descriptor.setProperty(rt, "writable", true);
  descriptor.setProperty(rt, "value", std::move(value));
  const auto objectCtor = rt.global().getPropertyAsObject(rt, "Object");
  const auto defineProperty = objectCtor.getPropertyAsFunction(rt, "defineProperty");
  defineProperty.call(rt, jsi::Value(rt, target), jsi::String::createFromUtf8(rt, key), std::move(descriptor));
}
} // namespace
namespace {
// Borrowed only: caller's root handle pins the entire traversal.
class BorrowedNode {
 public:
  explicit BorrowedNode(WorkletsRustArenaNode data) : data_(data) {}
  WorkletsRustNodeView view() const {
    WorkletsRustNodeView out{};
    if (worklets_rust_arena_node_view(data_, &out) != 1) {
      throw std::runtime_error("[Worklets] Invalid Rust node borrow.");
    }
    return out;
  }
  size_t size() const {
    return worklets_rust_arena_node_len(data_);
  }
  std::optional<std::string> text(size_t i) const {
    WorkletsRustNodeText out{};
    const auto status = worklets_rust_arena_node_text(data_, i, &out);
    if (status < 0) {
      throw std::out_of_range("[Worklets] Rust node text index.");
    }
    if (!status) {
      return std::nullopt;
    }
    return std::string(reinterpret_cast<const char *>(out.data), out.len);
  }
  WorkletsRustNodeText borrowedText(size_t i) const {
    WorkletsRustNodeText out{};
    if (worklets_rust_arena_node_text(data_, i, &out) != 1) {
      throw std::out_of_range("[Worklets] Rust node text index.");
    }
    return out;
  }
  jsi::Value childToJSValue(jsi::Runtime &rt, size_t i) const {
    WorkletsRustArenaChildView child{};
    const auto status = worklets_rust_arena_node_borrow_child_view(data_, i, &child);
    if (status == WORKLETS_ARENA_CHILD_NATIVE) {
      return BorrowedNode(child.node).toJSValue(rt, child.view, child.child_count);
    }
    if (status != WORKLETS_ARENA_CHILD_FOREIGN) {
      throw std::out_of_range("[Worklets] Rust node child index.");
    }
    const auto foreign = *reinterpret_cast<const RustNode::Child *>(child.foreign_context);
    return foreign->toJSValue(rt);
  }
  jsi::Value toJSValue(jsi::Runtime &rt) const;
  jsi::Value toJSValue(jsi::Runtime &rt, const WorkletsRustNodeView &v, size_t childCount) const;

 private:
  WorkletsRustArenaNode data_;
};
} // namespace
jsi::Value BorrowedNode::toJSValue(jsi::Runtime &rt) const {
  const auto v = view();
  const auto count = v.kind >= WORKLETS_NODE_OBJECT && v.kind <= WORKLETS_NODE_SET ? size() : 0;
  return toJSValue(rt, v, count);
}
jsi::Value BorrowedNode::toJSValue(jsi::Runtime &rt, const WorkletsRustNodeView &v, size_t childCount) const {
  switch (v.kind) {
    case WORKLETS_NODE_UNDEFINED:
      return jsi::Value();
    case WORKLETS_NODE_NULL:
      return jsi::Value(nullptr);
    case WORKLETS_NODE_BOOLEAN:
      return jsi::Value(v.bits != 0);
    case WORKLETS_NODE_NUMBER: {
      double number;
      std::memcpy(&number, &v.bits, sizeof(number));
      return jsi::Value(number);
    }
    case WORKLETS_NODE_BIGINT:
      if (v.aux1 == 1) {
        int64_t number;
        std::memcpy(&number, &v.bits, sizeof(number));
        return jsi::BigInt::fromInt64(rt, number);
      }
      return rt.global().getPropertyAsFunction(rt, "BigInt").call(rt, jsi::String::createFromUtf8(rt, *text(0)));
    case WORKLETS_NODE_STRING: {
      const auto data = borrowedText(0);
      return jsi::String::createFromUtf8(rt, data.data, data.len);
    }
    case WORKLETS_NODE_ARRAY: {
      const auto count = childCount;
      auto array = jsi::Array(rt, count);
      for (size_t i = 0; i < count; ++i) {
        array.setValueAtIndex(rt, i, childToJSValue(rt, i));
      }
      return array;
    }
    case WORKLETS_NODE_OBJECT: {
      auto object = jsi::Object(rt);
      const auto count = childCount;
      for (size_t i = 0; i < count; ++i) {
        const auto key = borrowedText(i);
        const std::string_view keyView(reinterpret_cast<const char *>(key.data), key.len);
        if (keyView == "__proto__") [[unlikely]] {
          defineOwnDataProperty(rt, object, "__proto__", childToJSValue(rt, i));
        } else {
          object.setProperty(rt, jsi::String::createFromUtf8(rt, key.data, key.len), childToJSValue(rt, i));
        }
      }
      return object;
    }
    case WORKLETS_NODE_MAP: {
      const auto count = childCount / 2;
      const auto pairs = jsi::Array(rt, count);
      for (size_t i = 0; i < count; ++i) {
        const auto pair = jsi::Array(rt, 2);
        pair.setValueAtIndex(rt, 0, childToJSValue(rt, i * 2));
        pair.setValueAtIndex(rt, 1, childToJSValue(rt, i * 2 + 1));
        pairs.setValueAtIndex(rt, i, std::move(pair));
      }
      return rt.global().getPropertyAsFunction(rt, "Map").callAsConstructor(rt, std::move(pairs));
    }
    case WORKLETS_NODE_SET: {
      const auto count = childCount;
      const auto values = jsi::Array(rt, count);
      for (size_t i = 0; i < count; ++i) {
        values.setValueAtIndex(rt, i, childToJSValue(rt, i));
      }
      return rt.global().getPropertyAsFunction(rt, "Set").callAsConstructor(rt, std::move(values));
    }
    case WORKLETS_NODE_BYTES: {
      const auto bytes = borrowedText(0);
      const auto count = static_cast<int>(bytes.len);
      auto buffer = rt.global()
                        .getPropertyAsFunction(rt, "ArrayBuffer")
                        .callAsConstructor(rt, count)
                        .getObject(rt)
                        .getArrayBuffer(rt);
      std::memcpy(buffer.data(rt), bytes.data, count);
      if ((v.present & 2) == 0) {
        return buffer;
      }
      auto constructor = rt.global().getPropertyAsFunction(rt, text(1)->c_str());
      return constructor.callAsConstructor(rt, buffer, static_cast<double>(v.aux1), static_cast<double>(v.aux2));
    }
    case WORKLETS_NODE_REGEXP:
      return rt.global()
          .getPropertyAsFunction(rt, "RegExp")
          .callAsConstructor(rt, jsi::String::createFromUtf8(rt, *text(0)), jsi::String::createFromUtf8(rt, *text(1)));
    case WORKLETS_NODE_ERROR: {
      auto error = rt.global()
                       .getPropertyAsFunction(rt, "Error")
                       .callAsConstructor(rt, jsi::String::createFromUtf8(rt, *text(1)))
                       .getObject(rt);
      error.setProperty(rt, "name", jsi::String::createFromUtf8(rt, *text(0)));
      error.setProperty(rt, "stack", jsi::String::createFromUtf8(rt, text(2).value_or("")));
      return error;
    }
    default:
      throw std::runtime_error("[Worklets] Unsupported Rust ordinary node.");
  }
}
jsi::Value RustNode::toJSValue(jsi::Runtime &rt) const {
  worklets_rust_arena_seal(node_.arena);
  return BorrowedNode(node_).toJSValue(rt);
}
jsi::Value RustNode::childToJSValue(jsi::Runtime &rt, size_t i) const {
  worklets_rust_arena_seal(node_.arena);
  return BorrowedNode(node_).childToJSValue(rt, i);
}
std::shared_ptr<Serializable> serializableFromRustNode(RustNode node) {
  switch (node.view().kind) {
    case WORKLETS_NODE_UNDEFINED:
    case WORKLETS_NODE_NULL:
    case WORKLETS_NODE_BOOLEAN:
    case WORKLETS_NODE_NUMBER:
      return std::make_shared<SerializableScalar>(std::move(node), RustNodeAdoptTag{});
    case WORKLETS_NODE_BIGINT:
      return std::make_shared<SerializableBigInt>(std::move(node), RustNodeAdoptTag{});
    case WORKLETS_NODE_STRING:
      return std::make_shared<SerializableString>(std::move(node), RustNodeAdoptTag{});
    case WORKLETS_NODE_OBJECT:
      return std::make_shared<SerializableObject>(std::move(node), RustNodeAdoptTag{});
    case WORKLETS_NODE_ARRAY:
      return std::make_shared<SerializableArray>(std::move(node), RustNodeAdoptTag{});
    case WORKLETS_NODE_MAP:
      return std::make_shared<SerializableMap>(std::move(node), RustNodeAdoptTag{});
    case WORKLETS_NODE_SET:
      return std::make_shared<SerializableSet>(std::move(node), RustNodeAdoptTag{});
    case WORKLETS_NODE_BYTES:
      return std::make_shared<SerializableArrayBuffer>(std::move(node), RustNodeAdoptTag{});
    case WORKLETS_NODE_REGEXP:
      return std::make_shared<SerializableRegExp>(std::move(node), RustNodeAdoptTag{});
    case WORKLETS_NODE_ERROR:
      return std::make_shared<SerializableError>(std::move(node), RustNodeAdoptTag{});
    default:
      throw std::runtime_error("[Worklets] Invalid Rust facade node.");
  }
}
} // namespace worklets
#endif
