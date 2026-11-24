#pragma once
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
/* Distinct typed ordinary graph API; NOT RustValue metadata kind tags. */
enum WorkletsRustNodeKind {
  WORKLETS_NODE_UNDEFINED = 0,
  WORKLETS_NODE_NULL = 1,
  WORKLETS_NODE_BOOLEAN = 2,
  WORKLETS_NODE_NUMBER = 3,
  WORKLETS_NODE_BIGINT = 4,
  WORKLETS_NODE_STRING = 5,
  WORKLETS_NODE_OBJECT = 6,
  WORKLETS_NODE_ARRAY = 7,
  WORKLETS_NODE_MAP = 8,
  WORKLETS_NODE_SET = 9,
  WORKLETS_NODE_BYTES = 10,
  WORKLETS_NODE_REGEXP = 11,
  WORKLETS_NODE_ERROR = 12
};
typedef struct WorkletsRustNode WorkletsRustNode;
typedef struct {
  const uint8_t *data;
  size_t len;
} WorkletsRustNodeText;
/* Native edge borrows node for constructor call (clones Arc), context=0/drop=NULL.
 * Foreign edge node=NULL, cookie+non-null drop owns a C++ Serializable wrapper.
 * No engine pointer is interpreted by Rust. No Send/Sync engine assertion.
 * Foreign drops run on release caller, outside locks; must not unwind. */
typedef struct {
  const WorkletsRustNode *node;
  uintptr_t context;
  void (*drop)(uintptr_t);
} WorkletsRustNodeEdge;
typedef struct {
  uint32_t kind;
  uint64_t bits;
  size_t aux1;
  size_t aux2;
  uint64_t present;
} WorkletsRustNodeView;
/* Typed schema: scalar no texts/children; bool bits 0/1; bigint aux1=1 =>
 * signed int64 bits, else aux1=0 + decimal text0; string text0;
 * object one key text/child; array/set children; map interleaved even children;
 * bytes text0 raw bytes, present bit1 => text1 typename+aux1 offset/aux2 length;
 * regexp texts pattern,flags; error texts name,message,stack(present bit2).
 * new copies texts, clones native edges, consumes foreign cookies ONLY on
 * success; all inputs retained on NULL (invalid schema/pointers). NULL buffers
 * allowed only for zero length. All typed pointers must be aligned/readable.
 * Any nonnull pointer/handle must remain live for call, no concurrent release. */
WorkletsRustNode *worklets_rust_node_new(
    WorkletsRustNodeView view,
    const WorkletsRustNodeText *texts,
    size_t text_count,
    const WorkletsRustNodeEdge *edges,
    size_t edge_count);
/* Owned handles represent Arc strong references, not unique pointer values.
 * clone and child_node may return the SAME address as an existing owned handle;
 * each successful return owns one reference and needs one matching release.
 * An independently owned alias pins the node while another alias is released.
 * Borrowed NodeData pointers never acquire ownership and must not be released. */
WorkletsRustNode *worklets_rust_node_clone(const WorkletsRustNode *node);
void worklets_rust_node_release(WorkletsRustNode *node);
/* False propagates from any foreign descendant. C++ additionally denies
 * export of retaining/subclass/nativeState roots to preserve weak cache identity. */
int32_t worklets_rust_node_detachable(const WorkletsRustNode *node);
int32_t worklets_rust_node_view(const WorkletsRustNode *node, WorkletsRustNodeView *out);
size_t worklets_rust_node_len(const WorkletsRustNode *node);
/* Text is borrowed until parent release, absent=0/present=1/invalid=-1.
 * On non-success outputs unchanged; text bytes are not UTF8 validated. */
int32_t worklets_rust_node_text(const WorkletsRustNode *node, size_t index, WorkletsRustNodeText *out);
/* Returns OWNED cloned native child handle, NULL foreign/invalid. */
WorkletsRustNode *worklets_rust_node_child_node(const WorkletsRustNode *node, size_t index);
/* Foreign cookie borrowed until parent release; 1 foreign/0 native/-1 invalid.
 * Out unchanged unless 1; cookie denotes shared_ptr wrapper, never engine ptr. */
int32_t worklets_rust_node_child_foreign(const WorkletsRustNode *node, size_t index, uintptr_t *out);
/* Allocation-free borrowed traversal. Root/ancestor owning handle must remain
 * live for the complete traversal, including all foreign callbacks. Never
 * release or treat NodeData as an owned Node handle. No mutation/aliasing out.
 * data_child returns borrowed native data, NULL foreign/invalid; data_foreign
 * has same status/output rules as child_foreign. */
typedef struct WorkletsRustNodeData WorkletsRustNodeData;
const WorkletsRustNodeData *worklets_rust_node_borrow(const WorkletsRustNode *node);
int32_t worklets_rust_node_data_view(const WorkletsRustNodeData *data, WorkletsRustNodeView *out);
size_t worklets_rust_node_data_len(const WorkletsRustNodeData *data);
int32_t worklets_rust_node_data_text(const WorkletsRustNodeData *data, size_t index, WorkletsRustNodeText *out);
const WorkletsRustNodeData *worklets_rust_node_data_child(const WorkletsRustNodeData *data, size_t index);
int32_t worklets_rust_node_data_foreign(const WorkletsRustNodeData *data, size_t index, uintptr_t *out);
/* Contiguous capture snapshots. The arena owns packed node/edge/text/byte buffers.
 * A node descriptor passed to a read call is borrowed; a successful append,
 * clone or node_child result owns ONE strong arena reference (except the
 * allocation-free scalar/empty markers documented below). Equal descriptor
 * values may represent independent owned references; release each exactly once.
 * No per-node handle allocation is required. A child can retain its whole arena.
 * No engine pointers, mutable JS values or engine Send/Sync claims are involved. */
typedef struct WorkletsRustArena WorkletsRustArena;
typedef struct {
  WorkletsRustArena *arena;
  size_t index;
} WorkletsRustArenaNode;
typedef struct {
  WorkletsRustArenaNode node;
  uintptr_t context;
  void (*drop)(uintptr_t);
} WorkletsRustArenaEdge;
/* Scalar/empty immediates preserve this two-word descriptor. arena points
 * to a real static marker owner (NEVER a fabricated pointer), index holds bits.
 * clone/release retain the ownership protocol but need no refcount operation.
 * Supports undefined/null/bool/number, int64 BigInt (aux1=1), and empty ordinary
 * objects/arrays. The caller MUST establish zero texts/edges for empty inputs;
 * empty metadata must be bits=aux1=aux2=0, present=UINT64_MAX. Their index is 0.
 * Unsupported/noncanonical metadata falls back with 0. Returns 1 on
 * success, 0 unsupported kind/payload, -1 invalid boolean/NULL out. Output only
 * changes on 1. Payloads that cannot fit size_t on 32-bit targets return 0 and
 * MUST use the ordinary arena fallback: no truncation of -0/NaN/int64 bits.
 * Imported immediates become local packed records, not Arc imports. Empty
 * payload identity never denotes mutable JS object identity: materialization
 * still creates fresh objects/arrays; wrapper/retaining guards remain required.
 * Marker arenas are permanently sealed: seal succeeds, append returns 0;
 * arena_clone/release are also safe no-ops on marker owners. Descriptor internals
 * remain opaque to callers. No static owner retains a capture snapshot. */
int32_t worklets_rust_arena_node_immediate(WorkletsRustNodeView view, WorkletsRustArenaNode *out);
WorkletsRustArena *worklets_rust_arena_new(void);
WorkletsRustArena *worklets_rust_arena_clone(WorkletsRustArena *arena);
void worklets_rust_arena_release(WorkletsRustArena *arena);
/* Idempotent; 1 valid arena, -1 NULL. Sealing freezes buffers permanently. */
int32_t worklets_rust_arena_seal(WorkletsRustArena *arena);
/* Same typed schema as node_new. Returns 1 and an OWNED descriptor on success;
 * 0 if sealed (retry in a new arena); -1 invalid. Output unchanged unless 1.
 * Foreign cookies transfer ONLY on 1; native descriptors always borrow.
 * An identity-sensitive edge (foreign or a non-detachable imported node) with
 * prior nodes seals this arena and returns 0 BEFORE transfer: rotate segments,
 * preserving descriptors/cookies on retry. Successful sensitive nodes seal
 * immediately and are the ONLY node in their arena. Pure nodes therefore never
 * retain unrelated identity-sensitive wrappers through shared arena ownership.
 * Same-arena edges must reference already appended nodes. External arenas must
 * already be sealed; imports are shared references, never copied subgraphs.
 * All pointers are call-scoped readable/aligned; out must not alias inputs.
 * Mutation is serialized internally; foreign callbacks NEVER run under locks.
 * All arena references hidden in foreign cookies MUST already be sealed. The
 * caller seals the previous active arena BEFORE entering a nested capture scope,
 * so indirect foreign ownership cannot create cycles through pending ancestors.
 * Never hide references to this NEW empty arena in foreign cookies.
 * Every call needs a live arena reference; independently owned aliases may be
 * released concurrently. Partial captures are released normally on exceptions. */
int32_t worklets_rust_arena_append(
    WorkletsRustArena *arena,
    WorkletsRustNodeView view,
    const WorkletsRustNodeText *texts,
    size_t text_count,
    const WorkletsRustArenaEdge *edges,
    size_t edge_count,
    WorkletsRustArenaNode *out);
WorkletsRustArenaNode worklets_rust_arena_node_clone(WorkletsRustArenaNode node);
void worklets_rust_arena_node_release(WorkletsRustArenaNode node);
/* Metadata copies are pending-safe; no pointers into a mutable buffer escape. */
int32_t worklets_rust_arena_node_view(WorkletsRustArenaNode node, WorkletsRustNodeView *out);
size_t worklets_rust_arena_node_len(WorkletsRustArenaNode node);
int32_t worklets_rust_arena_node_detachable(WorkletsRustArenaNode node);
/* Text/child traversal seals first. Text bytes are borrowed/raw (NUL/non-UTF8
 * preserved); 1 present, 0 absent, -1 invalid. Output unchanged unless 1. */
int32_t worklets_rust_arena_node_text(WorkletsRustArenaNode node, size_t index, WorkletsRustNodeText *out);
/* 1 native / 0 foreign / -1 invalid; output unchanged unless 1. */
int32_t worklets_rust_arena_node_child(WorkletsRustArenaNode node, size_t index, WorkletsRustArenaNode *out);
/* Same traversal but NO new ownership. Pin the ancestor through the COMPLETE
 * traversal, including foreign callbacks. Never release the borrowed result. */
int32_t worklets_rust_arena_node_borrow_child(WorkletsRustArenaNode node, size_t index, WorkletsRustArenaNode *out);
int32_t worklets_rust_arena_node_foreign(WorkletsRustArenaNode node, size_t index, uintptr_t *out);
/* Borrowed traversal result: parent/ancestor must stay pinned through all uses.
 * Native=1, foreign=0, invalid=-1. Never release the borrowed node. A foreign
 * cookie may be zero. Invalid leaves output unchanged; unused native fields on
 * foreign results are zero/null and do not represent a payload. */
typedef struct {
  WorkletsRustArenaNode node;
  WorkletsRustNodeView view;
  size_t child_count;
  uintptr_t foreign_context;
} WorkletsRustArenaChildView;
enum { WORKLETS_ARENA_CHILD_INVALID = -1, WORKLETS_ARENA_CHILD_FOREIGN = 0, WORKLETS_ARENA_CHILD_NATIVE = 1 };
int32_t
worklets_rust_arena_node_borrow_child_view(WorkletsRustArenaNode node, size_t index, WorkletsRustArenaChildView *out);

#ifdef __cplusplus
}
#endif
