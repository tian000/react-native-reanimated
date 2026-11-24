#include <worklets_rust_nodes.h>
#include <cassert>
#include <cstdint>
static int drops = 0;
static void dropZero(uintptr_t cookie) {
  assert(cookie == 0);
  ++drops;
}
int main() {
  auto *arena = worklets_rust_arena_new();
  WorkletsRustNodeView view{};
  view.kind = WORKLETS_NODE_NUMBER;
  view.bits = UINT64_C(0x8000000000000000);
  WorkletsRustArenaNode scalar{}, parent{};
  assert(worklets_rust_arena_append(arena, view, nullptr, 0, nullptr, 0, &scalar) == 1);
  WorkletsRustArenaEdge edge{scalar, 0, nullptr};
  view.kind = WORKLETS_NODE_ARRAY;
  assert(worklets_rust_arena_append(arena, view, nullptr, 0, &edge, 1, &parent) == 1);
  WorkletsRustArenaChildView out{};
  assert(worklets_rust_arena_node_borrow_child_view(parent, 0, &out) == WORKLETS_ARENA_CHILD_NATIVE);
  assert(out.node.arena == scalar.arena && out.node.index == scalar.index);
  assert(out.view.kind == WORKLETS_NODE_NUMBER && out.view.bits == UINT64_C(0x8000000000000000));
  assert(out.child_count == 0 && out.foreign_context == 0);
  out.child_count = 123;
  assert(worklets_rust_arena_node_borrow_child_view(parent, 1, &out) == WORKLETS_ARENA_CHILD_INVALID);
  assert(out.child_count == 123);
  auto *foreignArena = worklets_rust_arena_new();
  WorkletsRustArenaNode mixed{};
  WorkletsRustArenaEdge foreign{{nullptr, 0}, 0, dropZero};
  assert(worklets_rust_arena_append(foreignArena, view, nullptr, 0, &foreign, 1, &mixed) == 1);
  assert(worklets_rust_arena_node_borrow_child_view(mixed, 0, &out) == WORKLETS_ARENA_CHILD_FOREIGN);
  assert(out.foreign_context == 0 && out.node.arena == nullptr && out.child_count == 0 && drops == 0);
  worklets_rust_arena_node_release(mixed);
  worklets_rust_arena_release(foreignArena);
  assert(drops == 1);
  worklets_rust_arena_node_release(parent);
  worklets_rust_arena_node_release(scalar);
  worklets_rust_arena_release(arena);
}
