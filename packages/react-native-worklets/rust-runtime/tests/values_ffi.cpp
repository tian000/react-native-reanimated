// Engine-free C++/Rust mixed graph ownership and pinned storage test.
// Reproduce from packages/react-native-worklets (do not define NDEBUG):
// clang-format off
/*
cargo +1.93.0 build --manifest-path rust-runtime/Cargo.toml --release --locked --target-dir /tmp/worklets-rust-ffi-target
clang++ -std=c++20 -Wall -Wextra -Werror -Wpedantic -DWORKLETS_RUST_PROTOTYPE=1 -I Common/cpp -I rust-runtime/include rust-runtime/tests/values_ffi.cpp /tmp/worklets-rust-ffi-target/release/libworklets_rust_runtime.a -o /tmp/worklets-values-ffi
/tmp/worklets-values-ffi
cargo +1.93.0 test --manifest-path rust-runtime/Cargo.toml --release --locked --test values --test storage --target-dir /tmp/worklets-rust-ffi-target
*/
// clang-format on
#include <cassert>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
namespace worklets {
class Serializable {
 public:
  explicit Serializable(int &drops) : drops_(drops) {}
  ~Serializable() {
    ++drops_;
  }

 private:
  int &drops_;
};
} // namespace worklets
#include <worklets/Rust/RustStorage.h>
#include <worklets/Rust/RustValue.h>
using namespace worklets;
int main() {
  int drops = 0;
  std::weak_ptr<Serializable> weak;
  {
    auto child = std::make_shared<Serializable>(drops);
    weak = child;
    RustList list({child, child});
    RustPairs pairs({{child, child}});
    std::vector<std::pair<std::string, RustValue::Child>> properties;
    for (int i = 0; i < 100; ++i) {
      properties.emplace_back(std::to_string(i), child);
    }
    properties.emplace_back(std::string("a\0b", 3), child);
    RustProperties object(properties);
    assert(object.size() == 101);
    assert(object[100].first == std::string("a\0b", 3));
    for (size_t i = 0; i < 100; ++i) {
      assert(object[i].first == std::to_string(i));
    }
    assert(list.size() == 2 && list[0] == child && list[1] == child);
    assert(pairs.size() == 1 && pairs[0].first == child && pairs[0].second == child);
    auto pin = list[1];
    child.reset();
    properties.clear();
    assert(!weak.expired() && drops == 0);
    try {
      (void)list[2];
      assert(false);
    } catch (const std::out_of_range &) {}
    RustList moved(std::move(list));
    assert(moved[0] == pin);
    // Simulate JSI reconstruction throwing after acquiring a child pin.
    try {
      auto local = moved[0];
      throw std::runtime_error("engine");
    } catch (const std::runtime_error &) {}
    assert(drops == 0);
  }
  assert(weak.expired() && drops == 1);
  // MemoryManager's actual storage composition: ordered Rust-owned payload
  // records with opaque shared_ptr children; snapshots pin records after owner.
  int registryDrops = 0;
  std::optional<RustStorage<RustValue>::Snapshot> snapshot;
  {
    RustStorage<RustValue> registry;
    auto child = std::make_shared<Serializable>(registryDrops);
    registry.push(std::make_unique<RustValue>(
        0, 17, std::vector<std::string>{}, std::vector<RustValue::Child>{child, child, child}));
    snapshot.emplace(registry.snapshot());
    assert(snapshot->size() == 1 && (*snapshot)[0].bits() == 17);
    assert((*snapshot)[0].child(0) == child && (*snapshot)[0].child(2) == child);
    registry.push(std::make_unique<RustValue>(0, 18));
    assert(snapshot->size() == 1 && registry.snapshot().size() == 2);
  }
  assert(registryDrops == 0);
  snapshot.reset();
  assert(registryDrops == 1);
  RustValue negativeZero(0, RustValue::numberBits(-0.0));
  assert(RustValue::numberBits(negativeZero.number()) == UINT64_C(0x8000000000000000));
  RustValue nan(0, UINT64_C(0x7ff8123456789abc));
  assert(RustValue::numberBits(nan.number()) == UINT64_C(0x7ff8123456789abc));
  RustValue error(0, 0, {"Error", "msg", ""}, {}, 3);
  assert(error.text(0) == "Error" && !error.text(2));
  RustValue emptyStack(0, 0, {"Error", "msg", ""});
  assert(emptyStack.text(2).has_value() && emptyStack.text(2)->empty());
}
