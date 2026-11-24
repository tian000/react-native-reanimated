//! Counts allocator requests made by the real node ABI, without input/harness
//! allocation. Counts and requested bytes are not malloc size classes or RSS.
use std::{
    alloc::{GlobalAlloc, Layout, System},
    cell::Cell,
    hint::black_box,
    ptr,
};
use worklets_rust_runtime::*;

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
struct Counts {
    allocations: usize,
    bytes: usize,
    deallocations: usize,
    freed_bytes: usize,
}
thread_local! {
    static COUNTS: Cell<Option<Counts>> = const { Cell::new(None) };
}
struct CountingAllocator;
fn record(bytes: usize) {
    COUNTS.with(|counts| {
        if let Some(mut value) = counts.get() {
            value.allocations += 1;
            value.bytes += bytes;
            counts.set(Some(value));
        }
    });
}
fn record_free(bytes: usize) {
    COUNTS.with(|counts| {
        if let Some(mut value) = counts.get() {
            value.deallocations += 1;
            value.freed_bytes += bytes;
            counts.set(Some(value));
        }
    });
}
unsafe impl GlobalAlloc for CountingAllocator {
    unsafe fn alloc(&self, layout: Layout) -> *mut u8 {
        record(layout.size());
        unsafe { System.alloc(layout) }
    }
    unsafe fn alloc_zeroed(&self, layout: Layout) -> *mut u8 {
        record(layout.size());
        unsafe { System.alloc_zeroed(layout) }
    }
    unsafe fn realloc(&self, pointer: *mut u8, old: Layout, size: usize) -> *mut u8 {
        record(size);
        let result = unsafe { System.realloc(pointer, old, size) };
        if !result.is_null() {
            record_free(old.size());
        }
        result
    }
    unsafe fn dealloc(&self, pointer: *mut u8, layout: Layout) {
        record_free(layout.size());
        unsafe { System.dealloc(pointer, layout) }
    }
}
#[global_allocator]
static ALLOCATOR: CountingAllocator = CountingAllocator;

fn measured<T>(action: impl FnOnce() -> T) -> (T, Counts) {
    // A const-initialized, per-thread cell excludes other parallel test threads.
    COUNTS.with(|counts| assert!(counts.replace(Some(Counts::default())).is_none()));
    let value = black_box(action());
    let counts = COUNTS.with(|counts| counts.replace(None).unwrap());
    (value, counts)
}
fn view(kind: u32) -> WorkletsRustNodeView {
    WorkletsRustNodeView {
        kind,
        present: u64::MAX,
        ..Default::default()
    }
}

#[test]
fn direct_arc_construction_and_clone_allocation_budgets() {
    unsafe {
        let (scalar, scalar_cost) =
            measured(|| worklets_rust_node_new(view(3), ptr::null(), 0, ptr::null(), 0));
        assert!(!scalar.is_null());
        let (clone, clone_cost) = measured(|| worklets_rust_node_clone(scalar));
        assert_eq!(scalar, clone);
        assert_eq!(clone_cost, Counts::default());

        let field = WorkletsRustNodeText {
            data: b"key".as_ptr(),
            len: 3,
        };
        let (string, string_cost) =
            measured(|| worklets_rust_node_new(view(5), &field, 1, ptr::null(), 0));
        assert!(!string.is_null());
        let fields = [field; 3];
        let edges = [WorkletsRustNodeEdge {
            node: scalar,
            context: 0,
            drop: None,
        }; 3];
        let (object, object_cost) =
            measured(|| worklets_rust_node_new(view(6), fields.as_ptr(), 3, edges.as_ptr(), 3));
        assert!(!object.is_null());
        let (escaped, child_cost) = measured(|| worklets_rust_node_child_node(object, 1));
        assert_eq!(escaped, scalar);
        assert_eq!(child_cost, Counts::default());
        println!(
            "scalar {scalar_cost:?}; short string {string_cost:?}; 3-short-key object {object_cost:?}; clone {clone_cost:?}; child {child_cost:?}; NodeData {} bytes",
            size_of::<WorkletsRustNodeData>()
        );
        // Before direct Arc handles the same source paths require respectively
        // 2, 4 and 7 allocations, including one extra boxed handle each. Keep
        // these as ceilings so later packed snapshots can improve them further.
        assert_eq!(scalar_cost.allocations, 1);
        assert!(string_cost.allocations <= 3);
        assert!(object_cost.allocations <= 6);
        worklets_rust_node_release(scalar);
        worklets_rust_node_release(clone);
        worklets_rust_node_release(string);
        worklets_rust_node_release(object);
        worklets_rust_node_release(escaped);
    }
}

fn empty_node() -> WorkletsRustArenaNode {
    WorkletsRustArenaNode {
        arena: ptr::null_mut(),
        index: 0,
    }
}
unsafe fn arena_append(
    arena: *mut WorkletsRustArena,
    kind: u32,
    texts: &[WorkletsRustNodeText],
    edges: &[WorkletsRustArenaEdge],
) -> WorkletsRustArenaNode {
    let mut out = empty_node();
    let status = unsafe {
        worklets_rust_arena_append(
            arena,
            view(kind),
            texts.as_ptr(),
            texts.len(),
            edges.as_ptr(),
            edges.len(),
            &mut out,
        )
    };
    assert_eq!(status, 1);
    out
}
fn edge(node: WorkletsRustArenaNode) -> WorkletsRustArenaEdge {
    WorkletsRustArenaEdge {
        node,
        context: 0,
        drop: None,
    }
}

#[test]
fn packed_capture_allocations_grow_by_buffers_not_by_nodes_or_keys() {
    const COUNT: usize = 2048;
    unsafe {
        // Descriptor inputs live on the stack and are excluded from measurement.
        let mut inputs = [edge(empty_node()); COUNT];
        let text = WorkletsRustNodeText {
            data: b"k\0\xff".as_ptr(),
            len: 3,
        };
        for kind in [3, 5, 6] {
            let ((arena, root), cost) = measured(|| {
                let arena = worklets_rust_arena_new();
                let scalar = arena_append(arena, 3, &[], &[]);
                for slot in &mut inputs {
                    let node = match kind {
                        3 => arena_append(arena, 3, &[], &[]),
                        5 => arena_append(arena, 5, &[text], &[]),
                        6 => arena_append(arena, 6, &[text; 3], &[edge(scalar); 3]),
                        _ => unreachable!(),
                    };
                    *slot = edge(node);
                    // Its index stays in the arena; local edges need no refcount.
                    worklets_rust_arena_node_release(node);
                }
                let root = arena_append(arena, 7, &[], &inputs);
                worklets_rust_arena_node_release(scalar);
                worklets_rust_arena_seal(arena);
                (arena, root)
            });
            let mut raw_inputs = [WorkletsRustNodeEdge {
                node: ptr::null(),
                context: 0,
                drop: None,
            }; COUNT];
            let (raw_root, raw_cost) = measured(|| {
                let seed = worklets_rust_node_new(view(3), ptr::null(), 0, ptr::null(), 0);
                let raw_edges = [WorkletsRustNodeEdge {
                    node: seed,
                    context: 0,
                    drop: None,
                }; 3];
                for slot in &mut raw_inputs {
                    let fields = [text; 3];
                    let node = match kind {
                        3 => worklets_rust_node_new(view(3), ptr::null(), 0, ptr::null(), 0),
                        5 => worklets_rust_node_new(view(5), &text, 1, ptr::null(), 0),
                        6 => worklets_rust_node_new(
                            view(6),
                            fields.as_ptr(),
                            3,
                            raw_edges.as_ptr(),
                            3,
                        ),
                        _ => unreachable!(),
                    };
                    assert!(!node.is_null());
                    slot.node = node;
                }
                let root =
                    worklets_rust_node_new(view(7), ptr::null(), 0, raw_inputs.as_ptr(), COUNT);
                for slot in &raw_inputs {
                    worklets_rust_node_release(slot.node.cast_mut());
                }
                worklets_rust_node_release(seed);
                root
            });
            assert!(!raw_root.is_null());
            let raw_retained = raw_cost.bytes - raw_cost.freed_bytes;
            println!("raw Arc kind={kind}: {raw_cost:?}; retained requested bytes {raw_retained}");
            let retained = cost.bytes - cost.freed_bytes;
            assert!(
                retained < raw_retained,
                "arena={retained}, raw={raw_retained}"
            );
            assert!(cost.allocations * 16 < raw_cost.allocations);
            worklets_rust_node_release(raw_root);
            println!(
                "arena kind={kind}, {} records: {cost:?}; retained requested bytes {retained}",
                COUNT + 2
            );
            // Four geometric-growth buffers for objects: tighter 12.5% byte
            // growth and 25% edges trade more requests for less coarse slack.
            // Measured Darwin requests: 22 scalar / 45 text / 78 object, versus
            // 2051 / 6147 / 12291 independent-node requests. Keep a bounded
            // buffer-growth budget, not an allocation per record or key.
            assert!(cost.allocations < 96, "{cost:?}");
            assert!(cost.allocations * 24 < COUNT, "{cost:?}");
            let (_, traversal_cost) = measured(|| {
                for i in 0..COUNT {
                    let alias = worklets_rust_arena_node_clone(root);
                    let mut child = empty_node();
                    assert_eq!(
                        worklets_rust_arena_node_borrow_child(root, i, &mut child),
                        1
                    );
                    let mut metadata = WorkletsRustNodeView::default();
                    assert_eq!(worklets_rust_arena_node_view(child, &mut metadata), 1);
                    assert_eq!(metadata.kind, kind);
                    worklets_rust_arena_node_release(alias);
                }
            });
            assert_eq!(traversal_cost, Counts::default());
            let (_, fused_cost) = measured(|| {
                for i in 0..COUNT {
                    let mut child = WorkletsRustArenaChildView {
                        node: empty_node(),
                        view: WorkletsRustNodeView::default(),
                        child_count: 0,
                        foreign_context: 0,
                    };
                    assert_eq!(
                        worklets_rust_arena_node_borrow_child_view(root, i, &mut child),
                        1
                    );
                    assert_eq!(child.view.kind, kind);
                    assert_eq!(child.child_count, if kind == 6 { 3 } else { 0 });
                    black_box(child);
                }
            });
            assert_eq!(fused_cost, Counts::default());

            let (escaped, child_cost) = measured(|| {
                let mut child = empty_node();
                assert_eq!(
                    worklets_rust_arena_node_child(root, COUNT - 1, &mut child),
                    1
                );
                child
            });
            assert_eq!(child_cost, Counts::default());
            worklets_rust_arena_node_release(root);
            worklets_rust_arena_release(arena);
            // An escaped node intentionally retains its ENTIRE shared segment.
            assert_eq!(
                worklets_rust_arena_node_len(escaped),
                if kind == 6 { 3 } else { 0 }
            );
            worklets_rust_arena_node_release(escaped);
        }
    }
}

#[test]
fn singleton_arena_overhead_is_measured_separately_from_packed_captures() {
    unsafe {
        let ((arena, node), cost) = measured(|| {
            let arena = worklets_rust_arena_new();
            let node = arena_append(arena, 3, &[], &[]);
            worklets_rust_arena_seal(arena);
            (arena, node)
        });
        println!(
            "singleton arena: state={} bytes, record=24 bytes, edge=8 bytes, {cost:?}, retained requested={} bytes",
            size_of::<WorkletsRustArena>(),
            cost.bytes - cost.freed_bytes
        );
        // Fixed overhead is real: the Arc and node buffer plus, on platforms
        // such as Darwin, a lazily allocated OS mutex. Singleton arenas can
        // exceed the independent scalar representation substantially.
        assert!((2..=3).contains(&cost.allocations), "{cost:?}");
        worklets_rust_arena_node_release(node);
        worklets_rust_arena_release(arena);
    }
}

#[test]
fn packed_record_growth_requests_exactly_24_bytes_per_slot() {
    unsafe {
        let arena = worklets_rust_arena_new();
        for _ in 0..128 {
            let node = arena_append(arena, 3, &[], &[]);
            worklets_rust_arena_node_release(node);
        }
        // The unchanged 25% growth rule advances128 slots to160. This checks
        // actual allocator layouts rather than assuming the private Rust size.
        let (node, growth) = measured(|| arena_append(arena, 3, &[], &[]));
        assert_eq!(growth.allocations, 1, "{growth:?}");
        assert_eq!(growth.bytes, 160 * 24, "{growth:?}");
        assert_eq!(growth.freed_bytes, 128 * 24, "{growth:?}");
        assert_eq!(node.index, 128);
        let (_, publication) = measured(|| worklets_rust_arena_seal(arena));
        assert_eq!(publication, Counts::default());
        println!("compact record128->160 slots: {growth:?}");
        worklets_rust_arena_release(arena);
        let mut v = WorkletsRustNodeView::default();
        assert_eq!(worklets_rust_arena_node_view(node, &mut v), 1);
        assert_eq!(v.kind, 3);
        worklets_rust_arena_node_release(node);
    }
}

#[test]
fn immediate_scalars_construct_clone_read_release_without_any_allocation() {
    // Includes the FIRST call: no OnceLock/heap-backed canonical initialization
    // is warmed up or excluded. Rust static marker owners need no Arc refcount.
    for kind in 0..=4 {
        for bits in [0, 1, 0x8000_0000_0000_0000, 0x7ff8_1234_5678_9abc, u64::MAX] {
            if kind == 2 && bits > 1 {
                continue;
            }
            let input = WorkletsRustNodeView {
                bits,
                aux1: usize::from(kind == 4),
                ..view(kind)
            };
            let (_, cost) = measured(|| unsafe {
                let mut node = empty_node();
                let status = worklets_rust_arena_node_immediate(input, &mut node);
                let expected_bits = if kind <= 1 { 0 } else { bits };
                if usize::try_from(expected_bits).is_err() {
                    assert_eq!(status, 0);
                    return;
                }
                assert_eq!(status, 1);
                for _ in 0..100 {
                    let alias = worklets_rust_arena_node_clone(node);
                    let mut actual = WorkletsRustNodeView::default();
                    assert_eq!(worklets_rust_arena_node_view(alias, &mut actual), 1);
                    assert_eq!(actual.bits, expected_bits);
                    assert_eq!(worklets_rust_arena_node_len(alias), 0);
                    assert_eq!(worklets_rust_arena_node_detachable(alias), 1);
                    assert_eq!(worklets_rust_arena_seal(alias.arena), 1);
                    worklets_rust_arena_node_release(alias);
                }
                worklets_rust_arena_node_release(node);
            });
            assert_eq!(cost, Counts::default(), "kind {kind} bits {bits:#x}");
        }
    }
}

#[test]
fn bounded_growth_preserves_text_without_reallocating_at_seal() {
    unsafe {
        let bytes = [0x61u8; 8192];
        let arena = worklets_rust_arena_new();
        let first = arena_append(
            arena,
            5,
            &[WorkletsRustNodeText {
                data: bytes.as_ptr(),
                len: bytes.len(),
            }],
            &[],
        );
        let (second, growth_cost) = measured(|| {
            arena_append(
                arena,
                5,
                &[WorkletsRustNodeText {
                    data: b"z".as_ptr(),
                    len: 1,
                }],
                &[],
            )
        });
        // A byte beyond 8 KiB grows by 12.5% (rounded to 1 KiB), not 25%/100%.
        assert_eq!(growth_cost.allocations, 1);
        assert!(growth_cost.bytes <= 9216, "{growth_cost:?}");
        let (_, seal_cost) = measured(|| worklets_rust_arena_seal(arena));
        assert_eq!(seal_cost, Counts::default());
        let mut text = WorkletsRustNodeText {
            data: ptr::null(),
            len: 0,
        };
        assert_eq!(worklets_rust_arena_node_text(first, 0, &mut text), 1);
        assert_eq!(std::slice::from_raw_parts(text.data, text.len), bytes);
        let address = text.data;
        let (_, repeated_cost) = measured(|| worklets_rust_arena_seal(arena));
        assert_eq!(repeated_cost, Counts::default());
        assert_eq!(worklets_rust_arena_node_text(first, 0, &mut text), 1);
        assert_eq!(text.data, address);
        worklets_rust_arena_release(arena);
        worklets_rust_arena_node_release(second);
        assert_eq!(worklets_rust_arena_node_text(first, 0, &mut text), 1);
        assert_eq!(std::slice::from_raw_parts(text.data, text.len), bytes);
        worklets_rust_arena_node_release(first);
    }
}

#[test]
fn immediate_empties_first_use_and_full_lifecycle_allocate_nothing() {
    for kind in [6, 7] {
        let (_, cost) = measured(|| unsafe {
            let mut node = empty_node();
            assert_eq!(worklets_rust_arena_node_immediate(view(kind), &mut node), 1);
            for _ in 0..100 {
                let alias = worklets_rust_arena_node_clone(node);
                let arena = worklets_rust_arena_clone(alias.arena);
                assert_eq!(worklets_rust_arena_seal(arena), 1);
                let mut actual = view(99);
                assert_eq!(worklets_rust_arena_node_view(alias, &mut actual), 1);
                assert_eq!((actual.kind, actual.bits), (kind, 0));
                assert_eq!(worklets_rust_arena_node_len(alias), 0);
                assert_eq!(worklets_rust_arena_node_detachable(alias), 1);
                worklets_rust_arena_release(arena);
                worklets_rust_arena_node_release(alias);
            }
            worklets_rust_arena_node_release(node);
        });
        assert_eq!(cost, Counts::default(), "empty kind {kind}");
    }
}

#[test]
fn packed_edge_growth_is_bounded_before_seal() {
    unsafe {
        let arena = worklets_rust_arena_new();
        let seed = arena_append(arena, 3, &[], &[]);
        let edges = [edge(seed); 512];
        let first = arena_append(arena, 7, &[], &edges);
        let (second, cost) = measured(|| arena_append(arena, 7, &[], &[edge(seed)]));
        // 512 -> 640 edge slots at 8 bytes, instead of Vec's doubling to 1024.
        assert_eq!(cost.allocations, 1, "{cost:?}");
        assert!(cost.bytes <= 640 * 8, "{cost:?}");
        let (_, seal) = measured(|| worklets_rust_arena_seal(arena));
        assert_eq!(seal, Counts::default());
        assert_eq!(worklets_rust_arena_node_len(first), 512);
        assert_eq!(worklets_rust_arena_node_len(second), 1);
        for node in [seed, first, second] {
            worklets_rust_arena_node_release(node);
        }
        worklets_rust_arena_release(arena);
    }
}
