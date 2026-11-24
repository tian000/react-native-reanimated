// Actual concrete adapters, RTTI and weak-cache identity; no engine is created.
// Reproduce from packages/react-native-worklets after CocoaPods dependencies
// exist. Do not define NDEBUG: assertions are the conformance checks.
// clang-format off
/*
cargo +1.93.0 build --manifest-path rust-runtime/Cargo.toml --release --locked --target-dir /tmp/worklets-nodes-target
WORKLETS_RN_ROOT=../../node_modules/react-native
WORKLETS_HERMES_HEADERS=../../apps/fabric-example/ios/Pods/hermes-engine/destroot/include
WORKLETS_DEPS_HEADERS=../../apps/fabric-example/ios/Pods/ReactNativeDependencies/Headers
clang++ -std=c++20 -O1 -DWORKLETS_RUST_PROTOTYPE=1 -ffunction-sections -fdata-sections -Wl,-dead_strip -I Common/cpp -I rust-runtime/include -I "$WORKLETS_RN_ROOT/ReactCommon/jsi" -I "$WORKLETS_RN_ROOT/ReactCommon" -I "$WORKLETS_RN_ROOT/ReactCommon/callinvoker" -I "$WORKLETS_RN_ROOT/ReactCommon/react/nativemodule/core" -I "$WORKLETS_HERMES_HEADERS" -I "$WORKLETS_DEPS_HEADERS" Common/cpp/worklets/SharedItems/Serializable/Serializable{,Scalar,String,ArrayBuffer,Array,Object,Map,Set,BigInt,RegExp,Error}.cpp Common/cpp/worklets/Rust/RustNode.cpp "$WORKLETS_RN_ROOT/ReactCommon/jsi/jsi/jsi.cpp" rust-runtime/tests/nodes_ffi.cpp /tmp/worklets-nodes-target/release/libworklets_rust_runtime.a -o /tmp/worklets-nodes-ffi
/tmp/worklets-nodes-ffi
cargo +1.93.0 test --manifest-path rust-runtime/Cargo.toml --release --locked --test nodes --target-dir /tmp/worklets-nodes-target
*/
// clang-format on
#include <worklets/Rust/RustNode.h>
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
#include <cassert>
#include <cstdlib>
#include <iostream>
#include <new>
using namespace worklets;

namespace {
// Fail only C++ staging allocations, not Rust's allocator. Every injection is
// disabled before throwing, so exception handling and assertions can allocate.
thread_local ptrdiff_t allocationsBeforeFailure = -1;
class FailAllocation {
 public:
  explicit FailAllocation(ptrdiff_t count) {
    allocationsBeforeFailure = count;
  }
  ~FailAllocation() {
    allocationsBeforeFailure = -1;
  }
};
} // namespace
void *operator new(size_t size) {
  if (allocationsBeforeFailure == 0) {
    allocationsBeforeFailure = -1;
    throw std::bad_alloc();
  }
  if (allocationsBeforeFailure > 0) {
    --allocationsBeforeFailure;
  }
  if (void *allocation = std::malloc(size ? size : 1)) {
    return allocation;
  }
  throw std::bad_alloc();
}
void *operator new[](size_t size) {
  return ::operator new(size);
}
void operator delete(void *allocation) noexcept {
  std::free(allocation);
}
void operator delete[](void *allocation) noexcept {
  std::free(allocation);
}

class IdentityScalar : public SerializableScalar {
 public:
  using SerializableScalar::SerializableScalar;
};

class TrackedIdentityScalar : public SerializableScalar {
 public:
  explicit TrackedIdentityScalar(size_t &drops) : SerializableScalar(42.0), drops_(drops) {}
  ~TrackedIdentityScalar() override {
    ++drops_;
  }

 private:
  size_t &drops_;
};

class ForeignWithNode : public SerializableScalar {
 public:
  ForeignWithNode(RustNode node, size_t &drops) : SerializableScalar(42.0), node_(std::move(node)), drops_(drops) {}
  ~ForeignWithNode() override {
    ++drops_;
  }

 private:
  RustNode node_;
  size_t &drops_;
};

static void checkChild(const RustNode &node, size_t index, const RustNode::Child &expected) {
  auto actual = node[index];
  auto expectedScalar = std::dynamic_pointer_cast<SerializableScalar>(expected);
  assert(expectedScalar);
  if (const auto *native = expectedScalar->rustNodeForEmbedding()) {
    // Escaped native edges must still create the exact concrete facade.
    const auto *actualPointer = actual.get();
    assert(typeid(*actualPointer) == typeid(SerializableScalar));
    auto scalar = std::dynamic_pointer_cast<SerializableScalar>(actual);
    assert(scalar->rustNodeForEmbedding()->view().bits == native->view().bits);
  } else {
    assert(actual.get() == expected.get());
  }
}

static void constructionBoundaries() {
  for (size_t count : {0, 1, 8, 9, 257}) {
    std::vector<std::pair<std::string, RustNode::Child>> properties;
    std::vector<std::pair<RustNode::Child, RustNode::Child>> pairs;
    for (size_t i = 0; i < count; ++i) {
      RustNode::Child child = i % 3 == 0
          ? std::static_pointer_cast<Serializable>(std::make_shared<IdentityScalar>(static_cast<double>(i)))
          : std::static_pointer_cast<Serializable>(std::make_shared<SerializableScalar>(static_cast<double>(i)));
      // Long keys must be borrowed directly, including embedded NUL bytes.
      std::string key(80, 'k');
      key += std::to_string(i);
      if (i == count / 2) {
        key = "__proto__";
      } else if (i == 1) {
        key = std::string("key\0suffix", 10);
      }
      properties.emplace_back(std::move(key), child);
      pairs.emplace_back(std::make_shared<SerializableScalar>(-static_cast<double>(i)), std::move(child));
    }
    const auto object = RustNode::object(properties);
    const auto map = RustNode::map(pairs);
    assert(object.size() == count && map.size() == count * 2);
    for (size_t i = 0; i < count; ++i) {
      assert(*object.text(i) == properties[i].first);
      checkChild(object, i, properties[i].second);
      checkChild(map, i * 2, pairs[i].first);
      checkChild(map, i * 2 + 1, pairs[i].second);
    }
  }
  // Fixed-field text nodes also preserve absent versus empty stack.
  const std::vector<std::string> texts = {"Error", std::string(512, 'm'), ""};
  auto error = RustNode::make(WORKLETS_NODE_ERROR, 0, texts);
  assert(*error.text(0) == texts[0] && *error.text(1) == texts[1]);
  assert(error.text(2).has_value() && error.text(2)->empty());

  // With inputs already built, small native nodes need no C++ staging heap.
  const std::vector<RustNode::Child> nativeChildren(8, std::make_shared<SerializableScalar>(1.0));
  {
    FailAllocation inject(0);
    auto native = RustNode::make(WORKLETS_NODE_ARRAY, 0, {}, nativeChildren);
    auto fixedText = RustNode::make(WORKLETS_NODE_ERROR, 0, texts);
    auto borrowedText = RustNode::make(WORKLETS_NODE_ERROR, 0, {texts[0], texts[1], texts[2]});
    assert(native.size() == nativeChildren.size() && fixedText.view().kind == WORKLETS_NODE_ERROR);
    assert(borrowedText.view().kind == WORKLETS_NODE_ERROR);
  }
  // Text from full-expression temporaries must be copied before they expire.
  auto temporaryText = RustNode::make(WORKLETS_NODE_STRING, 0, {std::string(1024, 't')});
  assert(*temporaryText.text(0) == std::string(1024, 't'));
}

static void foreignExceptionOwnership() {
  size_t drops = 0;
  auto foreign = std::make_shared<TrackedIdentityScalar>(drops);
  {
    const std::vector<RustNode::Child> children(17, foreign);
    std::vector<std::pair<std::string, RustNode::Child>> properties;
    std::vector<std::pair<RustNode::Child, RustNode::Child>> pairs;
    for (size_t i = 0; i < children.size(); ++i) {
      properties.emplace_back(std::string(80, 'k') + std::to_string(i), foreign);
      pairs.emplace_back(foreign, foreign);
    }
    const auto references = foreign.use_count();
    auto checkFailures = [&](auto construct, size_t transferredReferences) {
      bool succeeded = false;
      size_t failures = 0;
      for (ptrdiff_t allocation = 0; allocation < 128; ++allocation) {
        {
          FailAllocation inject(allocation);
          try {
            auto node = construct();
            assert(foreign.use_count() == references + static_cast<long>(transferredReferences));
            succeeded = true;
          } catch (const std::bad_alloc &) {
            ++failures;
          }
        }
        // Includes failures after multiple foreign cookies were prepared.
        assert(foreign.use_count() == references && drops == 0);
        if (succeeded) {
          break;
        }
      }
      assert(succeeded && failures > 1);
    };
    checkFailures([&] { return RustNode::make(WORKLETS_NODE_ARRAY, 0, {}, children); }, children.size());
    checkFailures([&] { return RustNode::object(properties); }, properties.size());
    checkFailures([&] { return RustNode::map(pairs); }, pairs.size() * 2);

    // Rust rejects an odd map only after C++ has prepared all foreign cookies.
    bool rejected = false;
    try {
      (void)RustNode::make(WORKLETS_NODE_MAP, 0, {}, children);
    } catch (const std::invalid_argument &) {
      rejected = true;
    }
    assert(rejected && foreign.use_count() == references && drops == 0);

    auto invalid = children;
    invalid.back().reset();
    const auto beforeInvalid = foreign.use_count();
    rejected = false;
    try {
      (void)RustNode::make(WORKLETS_NODE_ARRAY, 0, {}, invalid);
    } catch (const std::invalid_argument &) {
      rejected = true;
    }
    assert(rejected && foreign.use_count() == beforeInvalid && drops == 0);
  }
  assert(foreign.use_count() == 1);
  foreign.reset();
  assert(drops == 1);
}

static void captureScopes() {
  std::optional<RustNode> root;
  std::optional<RustNode> escaped;
  std::optional<RustNode> nested;
  std::optional<RustNode> afterThrow;
  const auto expected = std::string(4096, 's');
  {
    RustNodeCaptureScope outer(nullptr);
    assert(outer.runtime() == nullptr);
    auto text = RustNode::make(WORKLETS_NODE_STRING, 0, {expected});
    // A copied/moved descriptor owns its reference even when pointer values
    // alias, and a text read freezes a segment before later construction.
    auto copy = text;
    auto moved = std::move(copy);
    copy = moved;
    auto *copyAlias = &copy;
    auto *moveAlias = &moved;
    copy = *copyAlias;
    moved = std::move(*moveAlias);
    auto bytes = text.borrowedText(0);
    {
      RustNodeCaptureScope reentrant(nullptr);
      nested.emplace(RustNode::make(WORKLETS_NODE_STRING, 0, {std::string(8192, 'n')}));
      assert(*nested->text(0) == std::string(8192, 'n'));
    }
    std::vector<RustNode::Child> children;
    children.push_back(serializableFromRustNode(std::move(text)));
    children.push_back(serializableFromRustNode(*nested));
    for (size_t i = 0; i < 257; ++i) {
      children.push_back(std::make_shared<SerializableScalar>(static_cast<double>(i)));
    }
    root.emplace(RustNode::make(WORKLETS_NODE_ARRAY, 0, {}, children));
    escaped.emplace(*std::dynamic_pointer_cast<SerializableString>((*root)[0])->rustNodeForEmbedding());
    // Child reads freeze the active segment; a failed nested capture must pop
    // its frame without invalidating cached descriptors or the outer capture.
    try {
      RustNodeCaptureScope failing(nullptr);
      afterThrow.emplace(RustNode::make(WORKLETS_NODE_STRING, 0, {std::string(2048, 'e')}));
      throw std::runtime_error("intentional capture failure");
    } catch (const std::runtime_error &) {}
    auto tail = RustNode::make(WORKLETS_NODE_STRING, 0, {"tail"});
    assert(*tail.text(0) == "tail");
    assert(bytes.len == expected.size());
    assert(std::memcmp(bytes.data, expected.data(), expected.size()) == 0);
  }
  assert(root->size() == 259 && *escaped->text(0) == expected);
  assert(*afterThrow->text(0) == std::string(2048, 'e'));
  root.reset();
  nested.reset();
  assert(*escaped->text(0) == expected);
  escaped.reset();
  afterThrow.reset();

  // A foreign wrapper can own an earlier node in the current capture. Putting
  // that cookie in the same arena would create an arena -> wrapper -> arena
  // cycle. A foreign append must rotate before accepting ownership.
  size_t drops = 0;
  std::weak_ptr<Serializable> weak;
  {
    RustNodeCaptureScope scope(nullptr);
    auto earlier = RustNode::make(WORKLETS_NODE_STRING, 0, {"earlier"});
    auto foreign = std::make_shared<ForeignWithNode>(std::move(earlier), drops);
    weak = foreign;
    root.emplace(RustNode::make(WORKLETS_NODE_ARRAY, 0, {}, {foreign}));
    const auto original = foreign.get();
    foreign.reset();
    assert((*root)[0].get() == original);
    auto later = RustNode::make(WORKLETS_NODE_STRING, 0, {"later"});
    assert(*later.text(0) == "later" && drops == 0);
  }
  assert(!weak.expired() && drops == 0);
  root.reset();
  assert(weak.expired() && drops == 1);

  // Nested foreign ancestor owners must not form cycles when the outer capture
  // imports a later pure sibling. Foreign segments must also remain isolated:
  // keeping the pure sibling alive must not retain the unrelated foreign owner.
  drops = 0;
  {
    RustNodeCaptureScope outer(nullptr);
    auto earlier = RustNode::make(WORKLETS_NODE_STRING, 0, {"ancestor"});
    auto foreign = std::make_shared<ForeignWithNode>(std::move(earlier), drops);
    weak = foreign;
    std::optional<RustNode> pureSibling;
    {
      RustNodeCaptureScope inner(nullptr);
      auto mixed = RustNode::make(WORKLETS_NODE_ARRAY, 0, {}, {foreign});
      pureSibling.emplace(RustNode::make(WORKLETS_NODE_STRING, 0, {"pure sibling"}));
      assert(pureSibling->detachable());
    }
    foreign.reset();
    auto siblingFacade = serializableFromRustNode(std::move(*pureSibling));
    root.emplace(RustNode::make(WORKLETS_NODE_ARRAY, 0, {}, {siblingFacade}));
  }
  assert(drops == 1 && weak.expired());
  root.reset();
  assert(weak.expired() && drops == 1);

  drops = 0;
  {
    RustNodeCaptureScope scope(nullptr);
    auto foreign = std::make_shared<TrackedIdentityScalar>(drops);
    weak = foreign;
    {
      auto mixed = RustNode::make(WORKLETS_NODE_ARRAY, 0, {}, {foreign});
      root.emplace(RustNode::make(WORKLETS_NODE_STRING, 0, {"independent pure cache"}));
    }
    foreign.reset();
  }
  assert(weak.expired() && drops == 1);
  assert(*root->text(0) == "independent pure cache");
  root.reset();

  drops = 0;
  {
    RustNodeCaptureScope stillActive(nullptr);
    auto foreign = std::make_shared<TrackedIdentityScalar>(drops);
    weak = foreign;
    root.emplace(RustNode::make(WORKLETS_NODE_ARRAY, 0, {}, {foreign}));
    foreign.reset();
    assert(!weak.expired() && drops == 0);
    root.reset();
    // The frame itself must not pin this isolated sensitive segment.
    assert(weak.expired() && drops == 1);
  }
}

void standaloneImmediateScalars() {
  static_assert(sizeof(WorkletsRustArenaNode) == sizeof(void *) + sizeof(size_t));
  // First use as well as copies/reads need zero C++ staging allocations. Rust's
  // counting-allocator test independently covers ALL Rust allocator requests.
  // No facade shared_ptr or JSI engine allocation is part of this claim.
  {
    FailAllocation failOnFirst(0);
    RustNode undefined;
    RustNode null = RustNode::make(WORKLETS_NODE_NULL);
    auto boolean = RustNode::make(WORKLETS_NODE_BOOLEAN, 1);
    assert(undefined.view().kind == WORKLETS_NODE_UNDEFINED);
    assert(null.view().kind == WORKLETS_NODE_NULL);
    assert(boolean.view().bits == 1);
    for (uint64_t bits :
         {UINT64_C(0),
          UINT64_C(1),
          UINT64_C(0x8000000000000000),
          UINT64_C(0x7ff8123456789abc),
          UINT64_C(0x7ff0000000000001),
          UINT64_C(0xfff89876543210ff),
          UINT64_MAX}) {
      auto number = RustNode::make(WORKLETS_NODE_NUMBER, bits);
      auto copy = number;
      auto moved = std::move(number);
      number = undefined;
      assert(copy.view().bits == bits && moved.view().bits == bits);
      assert(copy.detachable() && copy.size() == 0);
      auto bigint = RustNode::make(WORKLETS_NODE_BIGINT, bits, {}, {}, 1);
      assert(bigint.view().bits == bits && bigint.view().aux1 == 1);
      double value;
      std::memcpy(&value, &bits, sizeof(value));
      SerializableScalar actualFacade(value);
      assert(actualFacade.rustNodeForEmbedding()->view().bits == bits);
    }
    SerializableScalar actualUndefined;
    SerializableScalar actualNull(nullptr);
    SerializableScalar actualBoolean(true);
    assert(actualUndefined.rustNodeForEmbedding()->view().kind == WORKLETS_NODE_UNDEFINED);
    assert(actualNull.rustNodeForEmbedding()->view().kind == WORKLETS_NODE_NULL);
    assert(actualBoolean.rustNodeForEmbedding()->view().bits == 1);
    assert(allocationsBeforeFailure == 0);
  }
  // An immediate can cross an active capture's import boundary, survive local
  // root destruction and still produce the actual concrete scalar RTTI.
  auto outside = std::make_shared<SerializableScalar>(-0.0);
  RustNode imported;
  {
    RustNodeCaptureScope scope(nullptr);
    RustNode placeholder; // Must never pin this capture, even on first use.
    auto packedScalar = std::make_shared<SerializableScalar>(123.0);
    imported = RustNode::make(WORKLETS_NODE_ARRAY, 0, {}, {outside, packedScalar, outside});
    auto later = RustNode::make(WORKLETS_NODE_NUMBER, UINT64_C(0x7ff8123456789abc));
    assert(later.view().bits == UINT64_C(0x7ff8123456789abc));
  }
  outside.reset();
  auto escaped = std::dynamic_pointer_cast<SerializableScalar>(imported[2]);
  assert(escaped && escaped->rustNodeForEmbedding()->view().bits == UINT64_C(0x8000000000000000));
  imported = RustNode();
  assert(escaped->rustNodeForEmbedding()->view().bits == UINT64_C(0x8000000000000000));
}

class IdentityEmptyArray : public SerializableArray {
 public:
  using SerializableArray::SerializableArray;
};
class NativeStateEmptyFixture : public SerializableObject {
 public:
  explicit NativeStateEmptyFixture(std::shared_ptr<facebook::jsi::NativeState> state)
      : SerializableObject(RustNode::object({}), RustNodeAdoptTag{}) {
    nativeState_ = std::move(state);
  }
};

void immediateEmptyContainers() {
  // Zero C++ staging allocations outside/inside a fresh capture, including the
  // object builder path. Rust's first-use counting test covers marker storage.
  {
    FailAllocation failOnFirst(0);
    auto outside = RustNode::make(WORKLETS_NODE_ARRAY);
    auto object = RustNode::object({});
    RustNodeCaptureScope scope(nullptr);
    auto inside = RustNode::make(WORKLETS_NODE_ARRAY);
    auto insideObject = RustNode::object({});
    auto copy = inside;
    auto moved = std::move(copy);
    copy = object;
    assert(outside.size() == 0 && object.size() == 0 && insideObject.size() == 0);
    assert(moved.view().kind == WORKLETS_NODE_ARRAY && copy.view().kind == WORKLETS_NODE_OBJECT);
    assert(inside.detachable() && object.detachable());
    assert(allocationsBeforeFailure == 0);
  }
  std::optional<RustNode> escaped;
  {
    RustNodeCaptureScope scope(nullptr);
    auto first = std::make_shared<SerializableString>("before");
    auto array = std::make_shared<SerializableArray>(RustNode::make(WORKLETS_NODE_ARRAY), RustNodeAdoptTag{});
    auto object = std::make_shared<SerializableObject>(RustNode::object({}), RustNodeAdoptTag{});
    assert(array->getList().size() == 0 && array->rustNodeForEmbedding());
    assert(object->rustNodeForEmbedding());
    try {
      RustNodeCaptureScope nested(nullptr); // Ancestor seal MUST still occur.
      auto empty = RustNode::make(WORKLETS_NODE_ARRAY);
      assert(empty.size() == 0);
      throw 42;
    } catch (int) {}
    auto last = std::make_shared<SerializableString>("after");
    escaped.emplace(RustNode::make(WORKLETS_NODE_ARRAY, 0, {}, {first, array, object, array, last}));
  }
  assert(escaped->size() == 5);
  auto array = std::dynamic_pointer_cast<SerializableArray>((*escaped)[1]);
  auto object = std::dynamic_pointer_cast<SerializableObject>((*escaped)[2]);
  assert(array && object && array->getList().size() == 0);
  assert(typeid(*array) == typeid(SerializableArray) && typeid(*object) == typeid(SerializableObject));
  auto repeated = (*escaped)[3];
  assert(repeated.get() != array.get()); // Transient facades, never cache identity.
  escaped.reset();
  assert(array->rustNodeForEmbedding()->view().kind == WORKLETS_NODE_ARRAY);
  assert(object->rustNodeForEmbedding()->view().kind == WORKLETS_NODE_OBJECT);

  auto identity = std::make_shared<IdentityEmptyArray>(RustNode::make(WORKLETS_NODE_ARRAY), RustNodeAdoptTag{});
  assert(!identity->rustNodeForEmbedding());
  WeakSerializableJSRef marker(identity);
  auto mixed = std::make_unique<RustNode>(RustNode::make(WORKLETS_NODE_ARRAY, 0, {}, {identity}));
  auto *original = identity.get();
  identity.reset();
  assert(!mixed->detachable() && marker.lock().get() == original && (*mixed)[0].get() == original);
  mixed.reset();
  assert(!marker.lock());

  std::weak_ptr<facebook::jsi::NativeState> stateWeak;
  auto nativeObject = [&] {
    auto state = std::make_shared<facebook::jsi::NativeState>();
    stateWeak = state;
    NativeStateEmptyFixture fixture(state);
    // Slice into the EXACT ordinary concrete type: the state guard, rather
    // than merely subclass RTTI, must forbid detaching this empty payload.
    return std::make_shared<SerializableObject>(fixture);
  }();
  assert(typeid(*nativeObject) == typeid(SerializableObject));
  assert(!nativeObject->rustNodeForEmbedding());
  WeakSerializableJSRef nativeMarker(nativeObject);
  mixed = std::make_unique<RustNode>(RustNode::make(WORKLETS_NODE_ARRAY, 0, {}, {nativeObject}));
  nativeObject.reset();
  assert(nativeMarker.lock() && !stateWeak.expired() && !mixed->detachable());
  mixed.reset();
  assert(!nativeMarker.lock() && stateWeak.expired());
}

int main() {
  immediateEmptyContainers();
  standaloneImmediateScalars();
  constructionBoundaries();
  foreignExceptionOwnership();
  captureScopes();
  auto scalar = std::make_shared<SerializableScalar>(-0.0);
  auto string = std::make_shared<SerializableString>(std::string("a\0b", 3));
  auto scalarWeak = std::weak_ptr<Serializable>(scalar);
  auto stringWeak = std::weak_ptr<Serializable>(string);
  auto inner = std::make_shared<SerializableArray>(
      RustNode::make(WORKLETS_NODE_ARRAY, 0, {}, {scalar, string}), RustNodeAdoptTag{});
  assert(inner->rustNodeForEmbedding() != nullptr);
  auto arrayWeak = std::weak_ptr<Serializable>(inner);
  auto root = RustNode::make(WORKLETS_NODE_ARRAY, 0, {}, {inner, inner});
  scalar.reset();
  string.reset();
  inner.reset();
  assert(scalarWeak.expired() && stringWeak.expired() && arrayWeak.expired());
  assert(root.detachable());
  auto escaped = std::dynamic_pointer_cast<SerializableArray>(root[0]);
  assert(escaped);
  auto number = std::dynamic_pointer_cast<SerializableScalar>(escaped->getList()[0]);
  assert(number);
  assert(number->valueType() == Serializable::ValueType::NumberType);
  auto numberNode = number->rustNodeForEmbedding();
  assert(numberNode && numberNode->view().bits == UINT64_C(0x8000000000000000));
  auto text = std::dynamic_pointer_cast<SerializableString>(escaped->getList()[1]);
  assert(text);
  assert(*text->rustNodeForEmbedding()->text(0) == std::string("a\0b", 3));
  // A subclass stands in for identity-bearing/overridden facades: exact RTTI
  // must defeat inherited export, independent of the payload's pure node.
  auto identity = std::make_shared<IdentityScalar>(7.0);
  assert(identity->rustNodeForEmbedding() == nullptr);
  auto mixed =
      std::make_shared<SerializableArray>(RustNode::make(WORKLETS_NODE_ARRAY, 0, {}, {identity}), RustNodeAdoptTag{});
  auto original = mixed.get();
  assert(mixed->rustNodeForEmbedding() == nullptr);
  WeakSerializableJSRef marker(mixed);
  auto parent = std::make_unique<RustNode>(RustNode::make(WORKLETS_NODE_ARRAY, 0, {}, {mixed}));
  mixed.reset();
  identity.reset();
  assert(marker.lock().get() == original);
  assert((*parent)[0].get() == original);
  assert(!parent->detachable());
  parent.reset();
  assert(!marker.lock());
  // Factory must preserve concrete RTTI and StableApi valueType for all variants.
  struct Test {
    uint32_t kind;
    Serializable::ValueType type;
  };
  for (auto test :
       {Test{WORKLETS_NODE_UNDEFINED, Serializable::ValueType::UndefinedType},
        Test{WORKLETS_NODE_NULL, Serializable::ValueType::NullType},
        Test{WORKLETS_NODE_BOOLEAN, Serializable::ValueType::BooleanType},
        Test{WORKLETS_NODE_NUMBER, Serializable::ValueType::NumberType}}) {
    auto facade = serializableFromRustNode(RustNode::make(test.kind));
    assert(facade->valueType() == test.type);
    assert(std::dynamic_pointer_cast<SerializableScalar>(facade));
  }
  auto object = serializableFromRustNode(RustNode::make(WORKLETS_NODE_OBJECT));
  assert(std::dynamic_pointer_cast<SerializableObject>(object));
  auto map = serializableFromRustNode(RustNode::make(WORKLETS_NODE_MAP));
  assert(std::dynamic_pointer_cast<SerializableMap>(map));
  auto set = serializableFromRustNode(RustNode::make(WORKLETS_NODE_SET));
  assert(std::dynamic_pointer_cast<SerializableSet>(set));
  auto bigint = serializableFromRustNode(RustNode::make(WORKLETS_NODE_BIGINT, 0, {"123456789012345678901234567890"}));
  assert(std::dynamic_pointer_cast<SerializableBigInt>(bigint));
  auto regexp = serializableFromRustNode(RustNode::make(WORKLETS_NODE_REGEXP, 0, {"a*", "g"}));
  assert(std::dynamic_pointer_cast<SerializableRegExp>(regexp));
  auto error = serializableFromRustNode(RustNode::make(WORKLETS_NODE_ERROR, 0, {"Error", "msg", ""}));
  assert(std::dynamic_pointer_cast<SerializableError>(error));
  const uint8_t bytes[] = {0, 255, 128, 42};
  const std::string type = "Uint8Array";
  auto bytesNode = RustNode::bytes(bytes, sizeof(bytes), &type, 1, 2);
  assert(bytesNode.view().aux1 == 1 && bytesNode.view().aux2 == 2);
  assert(*bytesNode.text(1) == type);
  auto buffer = serializableFromRustNode(std::move(bytesNode));
  assert(std::dynamic_pointer_cast<SerializableArrayBuffer>(buffer));
  std::cout << "Actual native graph facade/RTTI/weak-identity PASS\n";
}
