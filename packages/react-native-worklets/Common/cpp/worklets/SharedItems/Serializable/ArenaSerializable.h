#pragma once

#include <jsi/jsi.h>
#include <worklets/SharedItems/Serializable/ArenaAllocator.h>
#include <worklets/SharedItems/Serializable/Serializable.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <vector>

namespace worklets {

enum class ArenaNodeKind : uint8_t {
  Undefined,
  Null,
  Boolean,
  Number,
  String,
  Array,
  Object,
  ArrayBuffer,
  External,
};

struct ArenaNode {
  ArenaNodeKind kind{ArenaNodeKind::Undefined};
  union Payload {
    bool boolean;
    double number;
    uint32_t index;

    constexpr Payload() noexcept : index(0) {}
  } payload{};

  static constexpr ArenaNode makeUndefined() noexcept {
    return {};
  }

  static constexpr ArenaNode makeNull() noexcept {
    ArenaNode node;
    node.kind = ArenaNodeKind::Null;
    return node;
  }

  static constexpr ArenaNode makeBoolean(bool value) noexcept {
    ArenaNode node;
    node.kind = ArenaNodeKind::Boolean;
    node.payload.boolean = value;
    return node;
  }

  static constexpr ArenaNode makeNumber(double value) noexcept {
    ArenaNode node;
    node.kind = ArenaNodeKind::Number;
    node.payload.number = value;
    return node;
  }

  static constexpr ArenaNode makeString(uint32_t idx) noexcept {
    ArenaNode node;
    node.kind = ArenaNodeKind::String;
    node.payload.index = idx;
    return node;
  }

  static constexpr ArenaNode makeArray(uint32_t idx) noexcept {
    ArenaNode node;
    node.kind = ArenaNodeKind::Array;
    node.payload.index = idx;
    return node;
  }

  static constexpr ArenaNode makeObject(uint32_t idx) noexcept {
    ArenaNode node;
    node.kind = ArenaNodeKind::Object;
    node.payload.index = idx;
    return node;
  }

  static constexpr ArenaNode makeArrayBuffer(uint32_t idx) noexcept {
    ArenaNode node;
    node.kind = ArenaNodeKind::ArrayBuffer;
    node.payload.index = idx;
    return node;
  }

  static constexpr ArenaNode makeExternal(uint32_t idx) noexcept {
    ArenaNode node;
    node.kind = ArenaNodeKind::External;
    node.payload.index = idx;
    return node;
  }
};

static_assert(std::is_trivially_copyable_v<ArenaNode>);
static_assert(std::is_trivially_destructible_v<ArenaNode>);

struct ArenaObjectEntry {
  ArenaString key;
  ArenaNode value;
};

struct ArenaObjectData {
  ArenaVector<ArenaObjectEntry> entries;
  int32_t nativeStateIndex{-1};
  bool hasProtoKey{false};
};

struct ArenaArrayData {
  ArenaVector<ArenaNode> elements;
};

struct ArenaBufferData {
  ArenaVector<uint8_t> bytes;
  bool hasViewMetadata{false};
  ArenaString viewTypeName;
  size_t byteOffset{0};
  size_t length{0};
};

/**
 * Single-root-owned Serializable storing an entire serialized object/array/
 * buffer graph inside one BumpArena using ArenaAllocator<T> containers.
 *
 * Non-arena/complex nodes (worklets, host objects, remote functions, maps,
 * sets, errors, regexes, bigints, cached entries) are stored via an
 * escape-hatch table of std::shared_ptr<Serializable>.
 */
class ArenaSerializable : public Serializable, public std::enable_shared_from_this<ArenaSerializable> {
 public:
  static constexpr size_t kLazyObjectKeyThreshold = 32;

  ArenaSerializable()
      : Serializable(ValueType::UndefinedType),
        arena_(),
        strings_(allocator<ArenaString>()),
        arrays_(allocator<ArenaArrayData>()),
        objects_(allocator<ArenaObjectData>()),
        buffers_(allocator<ArenaBufferData>()),
        externals_(allocator<std::shared_ptr<Serializable>>()),
        nativeStates_(allocator<std::shared_ptr<facebook::jsi::NativeState>>()) {}

  // Constructor overload for RetainingSerializable<ArenaSerializable>(rt).
  explicit ArenaSerializable(facebook::jsi::Runtime &) : ArenaSerializable() {
    isRetaining_ = true;
  }

  ~ArenaSerializable() override = default;

  template <typename T>
  [[nodiscard]] ArenaAllocator<T> allocator() noexcept {
    return ArenaAllocator<T>(arena_);
  }

  [[nodiscard]] ArenaString makeString(std::string_view sv) {
    return ArenaString(sv.data(), sv.size(), allocator<char>());
  }

  [[nodiscard]] uint32_t addString(std::string_view sv) {
    const auto idx = static_cast<uint32_t>(strings_.size());
    strings_.emplace_back(sv.data(), sv.size(), allocator<char>());
    return idx;
  }

  [[nodiscard]] uint32_t addArray(ArenaVector<ArenaNode> &&elements) {
    const auto idx = static_cast<uint32_t>(arrays_.size());
    arrays_.push_back(ArenaArrayData{std::move(elements)});
    return idx;
  }

  [[nodiscard]] uint32_t addObject(ArenaVector<ArenaObjectEntry> &&entries, int32_t nativeStateIndex = -1) {
    const auto idx = static_cast<uint32_t>(objects_.size());
    bool hasProtoKey = false;
    for (const auto &entry : entries) {
      if (entry.key == "__proto__") [[unlikely]] {
        hasProtoKey = true;
        break;
      }
    }
    objects_.push_back(ArenaObjectData{std::move(entries), nativeStateIndex, hasProtoKey});
    return idx;
  }

  [[nodiscard]] uint32_t addBuffer(const uint8_t *data, size_t size) {
    const auto idx = static_cast<uint32_t>(buffers_.size());
    ArenaVector<uint8_t> bytes(allocator<uint8_t>());
    if (size > 0 && data != nullptr) {
      bytes.assign(data, data + size);
    }
    buffers_.push_back(ArenaBufferData{std::move(bytes), false, ArenaString(allocator<char>()), 0, 0});
    return idx;
  }

  [[nodiscard]] uint32_t
  addBufferView(const uint8_t *data, size_t size, std::string_view viewTypeName, size_t byteOffset, size_t length) {
    const auto idx = static_cast<uint32_t>(buffers_.size());
    ArenaVector<uint8_t> bytes(allocator<uint8_t>());
    if (size > 0 && data != nullptr) {
      bytes.assign(data, data + size);
    }
    buffers_.push_back(ArenaBufferData{
        std::move(bytes), true, ArenaString(viewTypeName.data(), viewTypeName.size(), allocator<char>()), byteOffset, length});
    return idx;
  }

  [[nodiscard]] uint32_t addExternal(std::shared_ptr<Serializable> &&ext) {
    const auto idx = static_cast<uint32_t>(externals_.size());
    externals_.push_back(std::move(ext));
    return idx;
  }

  [[nodiscard]] int32_t addNativeState(std::shared_ptr<facebook::jsi::NativeState> &&state) {
    const auto idx = static_cast<int32_t>(nativeStates_.size());
    nativeStates_.push_back(std::move(state));
    return idx;
  }

  void setRoot(ArenaNode root, ValueType rootType) noexcept {
    root_ = root;
    valueType_ = rootType;
  }

  [[nodiscard]] bool isRootObject(uint32_t objectIdx) const noexcept {
    return root_.kind == ArenaNodeKind::Object && root_.payload.index == objectIdx;
  }

  [[nodiscard]] const ArenaObjectData &objectData(uint32_t objectIdx) const noexcept {
    return objects_[objectIdx];
  }

  facebook::jsi::Value toJSValue(facebook::jsi::Runtime &rt) override;

  [[nodiscard]] std::vector<facebook::jsi::Value> toJSIValueArray(facebook::jsi::Runtime &rt);

 private:
  friend class LazyArenaObjectHostObject;

  [[nodiscard]] facebook::jsi::Value materializeNode(facebook::jsi::Runtime &rt, const ArenaNode &node);
  [[nodiscard]] facebook::jsi::Value materializeObject(facebook::jsi::Runtime &rt, uint32_t objectIdx);
  [[nodiscard]] facebook::jsi::Value materializeBuffer(facebook::jsi::Runtime &rt, const ArenaBufferData &buf) const;

  // IMPORTANT: arena_ MUST be declared first so all arena-backed containers
  // below are destroyed before ~BumpArena() frees the underlying slabs.
  BumpArena arena_;
  ArenaNode root_{};
  bool isRetaining_{false};
  ArenaVector<ArenaString> strings_;
  ArenaVector<ArenaArrayData> arrays_;
  ArenaVector<ArenaObjectData> objects_;
  ArenaVector<ArenaBufferData> buffers_;
  ArenaVector<std::shared_ptr<Serializable>> externals_;
  ArenaVector<std::shared_ptr<facebook::jsi::NativeState>> nativeStates_;
};

/**
 * Lazy jsi::HostObject view over a wide (> 32 keys) plain object stored inside
 * an immutable ArenaSerializable.
 *
 * - Materializing the object into a JSI runtime is O(1) (no eager key walk).
 * - Individual property reads build an on-demand string_view -> entry index
 *   over the arena's immutable entries and decode only the requested property.
 * - Property writes go into a per-instance override map, preserving isolation
 *   and leaving the shared ArenaSerializable untouched.
 * - Unmodified root instances support O(1) pass-through re-serialization back
 *   across runtime boundaries without re-walking their keys.
 */
class LazyArenaObjectHostObject : public facebook::jsi::HostObject {
 public:
  LazyArenaObjectHostObject(std::shared_ptr<ArenaSerializable> arena, uint32_t objectIdx) noexcept
      : arena_(std::move(arena)), objectIdx_(objectIdx) {}

  ~LazyArenaObjectHostObject() override = default;

  facebook::jsi::Value get(facebook::jsi::Runtime &rt, const facebook::jsi::PropNameID &name) override;

  void set(facebook::jsi::Runtime &rt, const facebook::jsi::PropNameID &name, const facebook::jsi::Value &value)
      override;

  std::vector<facebook::jsi::PropNameID> getPropertyNames(facebook::jsi::Runtime &rt) override;

  [[nodiscard]] const std::shared_ptr<ArenaSerializable> &arena() const noexcept {
    return arena_;
  }

  [[nodiscard]] uint32_t objectIdx() const noexcept {
    return objectIdx_;
  }

  [[nodiscard]] bool hasOverrides() const noexcept {
    return !overrides_.empty();
  }

  [[nodiscard]] bool isUnmodifiedRoot() const noexcept {
    return !hasOverrides() && arena_ != nullptr && arena_->isRootObject(objectIdx_);
  }

 private:
  void ensureIndex();

  // IMPORTANT: arena_ MUST be declared before keyIndex_ so keyIndex_'s
  // std::string_view keys remain valid until keyIndex_ is destroyed.
  std::shared_ptr<ArenaSerializable> arena_;
  uint32_t objectIdx_;
  bool indexBuilt_{false};
  std::unordered_map<std::string_view, uint32_t> keyIndex_;
  std::unordered_map<std::string, facebook::jsi::Value> overrides_;
  std::vector<std::string> addedKeys_;
};

[[nodiscard]] std::shared_ptr<Serializable> extractSerializableArrayOrThrow(
    facebook::jsi::Runtime &rt,
    const facebook::jsi::Value &value,
    const std::string &errorMessage);

[[nodiscard]] std::vector<facebook::jsi::Value> toJSIValueArray(
    facebook::jsi::Runtime &rt,
    const std::shared_ptr<Serializable> &serializable);

} // namespace worklets
