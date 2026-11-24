//! Public typed-node ABI conformance, sharing, foreign ownership and deep release.
use std::{
    ptr,
    sync::{
        Arc,
        atomic::{AtomicUsize, Ordering},
    },
};
use worklets_rust_runtime::*;
fn view(kind: u32) -> WorkletsRustNodeView {
    WorkletsRustNodeView {
        kind,
        bits: 0,
        aux1: 0,
        aux2: 0,
        present: u64::MAX,
    }
}
unsafe fn make(
    v: WorkletsRustNodeView,
    texts: &[&[u8]],
    edges: &[WorkletsRustNodeEdge],
) -> *mut WorkletsRustNode {
    let texts = texts
        .iter()
        .map(|t| WorkletsRustNodeText {
            data: t.as_ptr(),
            len: t.len(),
        })
        .collect::<Vec<_>>();
    unsafe { worklets_rust_node_new(v, texts.as_ptr(), texts.len(), edges.as_ptr(), edges.len()) }
}
fn native(node: *const WorkletsRustNode) -> WorkletsRustNodeEdge {
    WorkletsRustNodeEdge {
        node,
        context: 0,
        drop: None,
    }
}
unsafe fn getview(node: *const WorkletsRustNode) -> WorkletsRustNodeView {
    let mut out = WorkletsRustNodeView::default();
    assert_eq!(unsafe { worklets_rust_node_view(node, &mut out) }, 1);
    out
}
unsafe fn text(node: *const WorkletsRustNode, i: usize) -> Option<Vec<u8>> {
    let mut out = WorkletsRustNodeText {
        data: ptr::null(),
        len: 999,
    };
    let status = unsafe { worklets_rust_node_text(node, i, &mut out) };
    assert!(status >= 0);
    if status == 0 {
        assert_eq!(out.len, 999);
        None
    } else {
        Some(unsafe { std::slice::from_raw_parts(out.data, out.len) }.to_vec())
    }
}
unsafe extern "C" fn drop_count(cookie: usize) {
    let count = unsafe { Box::from_raw(cookie as *mut Arc<AtomicUsize>) };
    count.fetch_add(1, Ordering::SeqCst);
}
fn foreign(count: &Arc<AtomicUsize>) -> WorkletsRustNodeEdge {
    WorkletsRustNodeEdge {
        node: ptr::null(),
        context: Box::into_raw(Box::new(count.clone())) as usize,
        drop: Some(drop_count),
    }
}
#[test]
fn typed_scalars_preserve_exact_bits_and_bigint_paths() {
    unsafe {
        for kind in [0, 1, 2, 3, 4] {
            let mut v = view(kind);
            if kind == 4 {
                v.aux1 = 1;
            }
            for bits in if kind == 2 {
                vec![0, 1]
            } else {
                vec![
                    0,
                    1,
                    (-0.0f64).to_bits(),
                    0x7ff8123456789abc,
                    i64::MIN as u64,
                    u64::MAX,
                ]
            } {
                v.bits = bits;
                let n = make(v, &[], &[]);
                assert!(!n.is_null());
                let out = getview(n);
                assert_eq!(out.kind, kind);
                if kind >= 2 {
                    assert_eq!(out.bits, bits);
                }
                assert_eq!(worklets_rust_node_detachable(n), 1);
                worklets_rust_node_release(n);
            }
        }
        let decimal = b"-18446744073709551616000000";
        let n = make(view(4), &[decimal], &[]);
        assert_eq!(text(n, 0).unwrap(), decimal);
        assert_eq!(getview(n).aux1, 0);
        worklets_rust_node_release(n);
    }
}
#[test]
fn typed_texts_bytes_metadata_and_error_optional_stack() {
    unsafe {
        for (kind, texts) in [
            (5, vec![b"a\0b".as_slice()]),
            (11, vec![b"a*".as_slice(), b"gim".as_slice()]),
            (
                12,
                vec![b"TypeError".as_slice(), b"msg".as_slice(), b"".as_slice()],
            ),
        ] {
            let n = make(view(kind), &texts, &[]);
            assert!(!n.is_null());
            for (i, t) in texts.iter().enumerate() {
                assert_eq!(text(n, i).unwrap(), *t);
            }
            worklets_rust_node_release(n);
        }
        let mut v = view(10);
        v.aux1 = 8;
        v.aux2 = 3;
        v.present = 3;
        let n = make(v, &[&[0xff, 0, 0x80], b"Uint16Array"], &[]);
        assert_eq!(text(n, 0).unwrap(), [0xff, 0, 0x80]);
        assert_eq!(text(n, 1).unwrap(), b"Uint16Array");
        let out = getview(n);
        assert_eq!((out.aux1, out.aux2, out.present), (8, 3, 3));
        worklets_rust_node_release(n);
        v.present = 1;
        let n = make(v, &[b""], &[]);
        assert_eq!(text(n, 1), None);
        worklets_rust_node_release(n);
        v = view(12);
        v.present = 3;
        let n = make(v, &[b"Error", b"message", b"ignored"], &[]);
        assert_eq!(text(n, 2), None);
        worklets_rust_node_release(n);
    }
}
#[test]
fn direct_edges_share_nodes_and_survive_original_handle_release() {
    unsafe {
        let leaf = make(view(5), &[b"shared"], &[]);
        let leaf_data = worklets_rust_node_borrow(leaf);
        let array = make(view(7), &[], &[native(leaf), native(leaf)]);
        assert_eq!(worklets_rust_node_len(array), 2);
        let data = worklets_rust_node_borrow(array);
        assert_eq!(worklets_rust_node_data_child(data, 0), leaf_data);
        assert_eq!(worklets_rust_node_data_child(data, 1), leaf_data);
        worklets_rust_node_release(leaf);
        let escaped = worklets_rust_node_child_node(array, 1);
        assert!(!escaped.is_null());
        worklets_rust_node_release(array);
        assert_eq!(text(escaped, 0).unwrap(), b"shared");
        worklets_rust_node_release(escaped);
    }
}
#[test]
fn ordered_objects_large_keys_maps_and_sets() {
    unsafe {
        let scalar = make(view(3), &[], &[]);
        let keys = (0..100)
            .map(|i| format!("key{i}").into_bytes())
            .collect::<Vec<_>>();
        let keyrefs = keys.iter().map(Vec::as_slice).collect::<Vec<_>>();
        let edges = (0..100).map(|_| native(scalar)).collect::<Vec<_>>();
        let object = make(view(6), &keyrefs, &edges);
        for (i, key) in keys.iter().enumerate() {
            assert_eq!(&text(object, i).unwrap(), key);
        }
        assert_eq!(worklets_rust_node_detachable(object), 1);
        for kind in [8, 9] {
            let n = make(view(kind), &[], &[native(scalar), native(object)]);
            assert_eq!(getview(n).kind, kind);
            assert_eq!(worklets_rust_node_len(n), 2);
            worklets_rust_node_release(n);
        }
        worklets_rust_node_release(scalar);
        worklets_rust_node_release(object);
    }
}
#[test]
fn foreign_lifetime_is_shared_and_sensitivity_propagates() {
    unsafe {
        let count = Arc::new(AtomicUsize::new(0));
        let edge = foreign(&count);
        let mixed = make(view(7), &[], &[edge]);
        assert_eq!(worklets_rust_node_detachable(mixed), 0);
        let parent = make(view(7), &[], &[native(mixed), native(mixed)]);
        assert_eq!(worklets_rust_node_detachable(parent), 0);
        let mut cookie = 0;
        assert_eq!(worklets_rust_node_child_foreign(mixed, 0, &mut cookie), 1);
        assert_eq!(cookie, edge.context);
        assert!(worklets_rust_node_child_node(mixed, 0).is_null());
        worklets_rust_node_release(mixed);
        assert_eq!(count.load(Ordering::SeqCst), 0);
        worklets_rust_node_release(parent);
        assert_eq!(count.load(Ordering::SeqCst), 1);
    }
}
#[test]
fn invalid_schema_retains_all_foreign_ownership() {
    unsafe {
        let count = Arc::new(AtomicUsize::new(0));
        let edge = foreign(&count);
        for kind in [0, 1, 2, 3, 4, 5, 10, 11, 12, 99] {
            assert!(make(view(kind), &[], &[edge]).is_null());
        }
        assert!(make(view(8), &[], &[edge]).is_null());
        assert!(make(view(6), &[], &[edge]).is_null());
        let invalid = WorkletsRustNodeEdge {
            node: ptr::null(),
            context: 0,
            drop: None,
        };
        assert!(make(view(7), &[], &[edge, invalid]).is_null());
        let mut boolv = view(2);
        boolv.bits = 2;
        assert!(make(boolv, &[], &[]).is_null());
        assert_eq!(count.load(Ordering::SeqCst), 0);
        drop_count(edge.context);
        assert_eq!(count.load(Ordering::SeqCst), 1);
    }
}
#[test]
fn borrowed_traversal_outputs_and_invalid_pointers() {
    unsafe {
        let n = make(view(5), &[b"hello"], &[]);
        let data = worklets_rust_node_borrow(n);
        let mut out = WorkletsRustNodeView::default();
        assert_eq!(worklets_rust_node_data_view(data, &mut out), 1);
        assert_eq!(out.kind, 5);
        assert_eq!(worklets_rust_node_data_len(data), 0);
        let mut t = WorkletsRustNodeText {
            data: ptr::null(),
            len: 777,
        };
        assert_eq!(worklets_rust_node_data_text(data, 0, &mut t), 1);
        assert_eq!(std::slice::from_raw_parts(t.data, t.len), b"hello");
        assert_eq!(worklets_rust_node_data_text(data, 1, &mut t), -1);
        assert_eq!(t.len, 5);
        assert!(worklets_rust_node_data_child(data, 0).is_null());
        let mut cookie = 123;
        assert_eq!(worklets_rust_node_data_foreign(data, 0, &mut cookie), -1);
        assert_eq!(cookie, 123);
        assert_eq!(worklets_rust_node_view(n, ptr::null_mut()), -1);
        assert!(worklets_rust_node_clone(ptr::null()).is_null());
        worklets_rust_node_release(ptr::null_mut());
        assert!(worklets_rust_node_new(view(0), ptr::null(), 1, ptr::null(), 0).is_null());
        worklets_rust_node_release(n);
    }
}
fn deep_graph(shared: bool) {
    std::thread::Builder::new()
        .stack_size(64 * 1024)
        .spawn(move || unsafe {
            let mut n = make(view(0), &[], &[]);
            for _ in 0..50_000 {
                let edges = if shared {
                    vec![native(n), native(n)]
                } else {
                    vec![native(n)]
                };
                let parent = make(view(7), &[], &edges);
                worklets_rust_node_release(n);
                n = parent;
            }
            worklets_rust_node_release(n);
        })
        .unwrap()
        .join()
        .unwrap();
}
#[test]
fn deep_native_chain_release_small_stack() {
    deep_graph(false);
}
#[test]
fn deep_shared_native_dag_release_small_stack() {
    deep_graph(true);
}
#[test]
fn concurrent_shared_dag_final_release() {
    unsafe {
        let mut n = make(view(0), &[], &[]);
        for _ in 0..10_000 {
            let parent = make(view(7), &[], &[native(n), native(n)]);
            worklets_rust_node_release(n);
            n = parent;
        }
        let barrier = Arc::new(std::sync::Barrier::new(8));
        let mut threads = vec![];
        for _ in 0..8 {
            let clone = worklets_rust_node_clone(n) as usize;
            let barrier = barrier.clone();
            threads.push(std::thread::spawn(move || {
                barrier.wait();
                worklets_rust_node_release(clone as *mut WorkletsRustNode);
            }));
        }
        worklets_rust_node_release(n);
        for t in threads {
            t.join().unwrap();
        }
    }
}
#[test]
fn foreign_drop_reenters_node_creation_without_locks() {
    unsafe extern "C" fn reenter(_: usize) {
        unsafe {
            let n = make(view(0), &[], &[]);
            worklets_rust_node_release(n);
        }
    }
    unsafe {
        let edge = WorkletsRustNodeEdge {
            node: ptr::null(),
            context: 0,
            drop: Some(reenter),
        };
        let n = make(view(7), &[], &[edge]);
        worklets_rust_node_release(n);
    }
}

#[test]
fn cloned_owned_handles_alias_and_pin_borrowed_graph() {
    unsafe {
        let count = Arc::new(AtomicUsize::new(0));
        let node = make(view(7), &[], &[foreign(&count)]);
        let alias = worklets_rust_node_clone(node);
        assert_eq!(alias, node);
        let data = worklets_rust_node_borrow(node);
        worklets_rust_node_release(node);
        assert_eq!(count.load(Ordering::SeqCst), 0);
        assert_eq!(worklets_rust_node_data_len(data), 1);
        let mut cookie = 0;
        assert_eq!(worklets_rust_node_data_foreign(data, 0, &mut cookie), 1);
        assert_ne!(cookie, 0);
        worklets_rust_node_release(alias);
        assert_eq!(count.load(Ordering::SeqCst), 1);
    }
}

#[test]
fn owned_child_aliases_survive_parent_and_concurrent_alias_release() {
    unsafe {
        let count = Arc::new(AtomicUsize::new(0));
        let child = make(view(7), &[], &[foreign(&count)]);
        let parent = make(view(7), &[], &[native(child), native(child)]);
        let escaped = worklets_rust_node_child_node(parent, 0);
        assert_eq!(escaped, child);
        let barrier = Arc::new(std::sync::Barrier::new(8));
        let mut threads = Vec::new();
        for _ in 0..8 {
            let alias = worklets_rust_node_clone(child) as usize;
            let barrier = barrier.clone();
            threads.push(std::thread::spawn(move || {
                barrier.wait();
                worklets_rust_node_release(alias as *mut WorkletsRustNode);
            }));
        }
        worklets_rust_node_release(child);
        worklets_rust_node_release(parent);
        for thread in threads {
            thread.join().unwrap();
        }
        assert_eq!(count.load(Ordering::SeqCst), 0);
        assert_eq!(worklets_rust_node_len(escaped), 1);
        worklets_rust_node_release(escaped);
        assert_eq!(count.load(Ordering::SeqCst), 1);
    }
}

fn arena_native(node: WorkletsRustArenaNode) -> WorkletsRustArenaEdge {
    WorkletsRustArenaEdge {
        node,
        context: 0,
        drop: None,
    }
}
fn arena_foreign(count: &Arc<AtomicUsize>) -> WorkletsRustArenaEdge {
    let edge = foreign(count);
    WorkletsRustArenaEdge {
        node: WorkletsRustArenaNode {
            arena: ptr::null_mut(),
            index: 0,
        },
        context: edge.context,
        drop: edge.drop,
    }
}
fn empty_arena_node() -> WorkletsRustArenaNode {
    WorkletsRustArenaNode {
        arena: ptr::null_mut(),
        index: usize::MAX,
    }
}
unsafe fn append(
    arena: *mut WorkletsRustArena,
    v: WorkletsRustNodeView,
    texts: &[&[u8]],
    edges: &[WorkletsRustArenaEdge],
) -> WorkletsRustArenaNode {
    let texts = texts
        .iter()
        .map(|t| WorkletsRustNodeText {
            data: t.as_ptr(),
            len: t.len(),
        })
        .collect::<Vec<_>>();
    let mut out = empty_arena_node();
    assert_eq!(
        unsafe {
            worklets_rust_arena_append(
                arena,
                v,
                texts.as_ptr(),
                texts.len(),
                edges.as_ptr(),
                edges.len(),
                &mut out,
            )
        },
        1
    );
    assert_eq!(out.arena, arena);
    out
}
unsafe fn arena_view(node: WorkletsRustArenaNode) -> WorkletsRustNodeView {
    let mut out = WorkletsRustNodeView::default();
    assert_eq!(unsafe { worklets_rust_arena_node_view(node, &mut out) }, 1);
    out
}
unsafe fn arena_text(node: WorkletsRustArenaNode, i: usize) -> Option<Vec<u8>> {
    let mut out = WorkletsRustNodeText {
        data: ptr::null(),
        len: 999,
    };
    match unsafe { worklets_rust_arena_node_text(node, i, &mut out) } {
        0 => {
            assert_eq!(out.len, 999);
            None
        }
        1 => Some(unsafe { std::slice::from_raw_parts(out.data, out.len) }.to_vec()),
        status => panic!("unexpected text status {status}"),
    }
}

#[test]
fn arena_pending_metadata_and_local_sharing_seal_on_pointer_read() {
    unsafe {
        let arena = worklets_rust_arena_new();
        let number = append(arena, view(3), &[], &[]);
        let text = append(arena, view(5), &[b"short\0\xff\x80"], &[]);
        let array = append(
            arena,
            view(7),
            &[],
            &[arena_native(number), arena_native(text), arena_native(text)],
        );
        assert_eq!(worklets_rust_arena_node_len(array), 3);
        assert_eq!(arena_view(array).kind, 7);
        assert_eq!(worklets_rust_arena_node_detachable(array), 1);
        // All the metadata reads above leave the same segment appendable.
        let last = append(arena, view(1), &[], &[]);
        let mut borrowed = empty_arena_node();
        assert_eq!(
            worklets_rust_arena_node_borrow_child(array, 1, &mut borrowed),
            1
        );
        assert_eq!((borrowed.arena, borrowed.index), (text.arena, text.index));
        let mut rejected = empty_arena_node();
        assert_eq!(
            worklets_rust_arena_append(
                arena,
                view(0),
                ptr::null(),
                0,
                ptr::null(),
                0,
                &mut rejected
            ),
            0
        );
        assert!(rejected.arena.is_null());
        assert_eq!(rejected.index, usize::MAX);
        worklets_rust_arena_node_release(number);
        worklets_rust_arena_node_release(text);
        worklets_rust_arena_node_release(last);
        worklets_rust_arena_release(arena);
        assert_eq!(arena_text(borrowed, 0).unwrap(), b"short\0\xff\x80");
        let mut escaped = empty_arena_node();
        assert_eq!(worklets_rust_arena_node_child(array, 2, &mut escaped), 1);
        worklets_rust_arena_node_release(array);
        assert_eq!(arena_text(escaped, 0).unwrap(), b"short\0\xff\x80");
        worklets_rust_arena_node_release(escaped);
    }
}

#[test]
fn arena_typed_payloads_match_standalone_schema_and_raw_bytes() {
    unsafe {
        // Use standalone API as an independent semantic oracle for all payloads.
        for (kind, fields, aux1, aux2, present, bits) in [
            (0, vec![], 0, 0, u64::MAX, 0),
            (1, vec![], 0, 0, u64::MAX, 0),
            (2, vec![], 0, 0, u64::MAX, 1),
            (3, vec![], 0, 0, u64::MAX, (-0.0f64).to_bits()),
            (3, vec![], 0, 0, u64::MAX, 0x7ff8123456789abc),
            (4, vec![], 1, 0, u64::MAX, i64::MIN as u64),
            (
                4,
                vec![b"-18446744073709551616000000".as_slice()],
                0,
                0,
                u64::MAX,
                0,
            ),
            (5, vec![b"\0\xff\x80".as_slice()], 0, 0, u64::MAX, 0),
            (10, vec![b"\0\xff\x80".as_slice()], 0, 0, 1, 0),
            (
                10,
                vec![b"\0\xff\x80".as_slice(), b"Uint16Array".as_slice()],
                11,
                5,
                3,
                0,
            ),
            (
                11,
                vec![b"p\0\xff".as_slice(), b"gim".as_slice()],
                0,
                0,
                u64::MAX,
                0,
            ),
            (
                12,
                vec![
                    b"Error".as_slice(),
                    b"message".as_slice(),
                    b"\xff\0".as_slice(),
                ],
                0,
                0,
                7,
                0,
            ),
            (
                12,
                vec![
                    b"Error".as_slice(),
                    b"message".as_slice(),
                    b"ignored".as_slice(),
                ],
                0,
                0,
                3,
                0,
            ),
        ] {
            let mut v = view(kind);
            v.aux1 = aux1;
            v.aux2 = aux2;
            v.present = present;
            v.bits = bits;
            let arena = worklets_rust_arena_new();
            let packed = append(arena, v, &fields, &[]);
            let baseline = make(v, &fields, &[]);
            let actual = arena_view(packed);
            let expected = getview(baseline);
            assert_eq!(
                (
                    actual.kind,
                    actual.bits,
                    actual.aux1,
                    actual.aux2,
                    actual.present
                ),
                (
                    expected.kind,
                    expected.bits,
                    expected.aux1,
                    expected.aux2,
                    expected.present
                )
            );
            for i in 0..fields.len() {
                assert_eq!(arena_text(packed, i), text(baseline, i));
            }
            worklets_rust_arena_node_release(packed);
            worklets_rust_arena_release(arena);
            worklets_rust_node_release(baseline);
        }
    }
}

#[test]
fn arena_text_sizes_empty_nul_malformed_and_borrow_stability() {
    unsafe {
        for len in [0, 1, 21, 22, 23, 24, 31, 32, 255, 4096, 65_537] {
            let source = (0..len)
                .map(|i| [0, 0xff, 0x80, b'x'][i % 4])
                .collect::<Vec<_>>();
            let arena = worklets_rust_arena_new();
            let node = append(arena, view(5), &[&source], &[]);
            let mut borrowed = WorkletsRustNodeText {
                data: ptr::null(),
                len: 999,
            };
            assert_eq!(worklets_rust_arena_node_text(node, 0, &mut borrowed), 1);
            drop(source);
            let alias = worklets_rust_arena_node_clone(node);
            worklets_rust_arena_node_release(node);
            worklets_rust_arena_release(arena);
            assert_eq!(
                std::slice::from_raw_parts(borrowed.data, borrowed.len),
                (0..len)
                    .map(|i| [0, 0xff, 0x80, b'x'][i % 4])
                    .collect::<Vec<_>>()
            );
            worklets_rust_arena_node_release(alias);
        }
    }
}

#[test]
fn arena_ordered_objects_maps_sets_and_large_local_indices() {
    unsafe {
        let arena = worklets_rust_arena_new();
        let mut nodes = vec![];
        for bits in 0..1000 {
            let mut v = view(3);
            v.bits = bits;
            nodes.push(append(arena, v, &[], &[]));
        }
        let names = (0..nodes.len())
            .map(|i| format!("key{i}\0").into_bytes())
            .collect::<Vec<_>>();
        let refs = names.iter().map(Vec::as_slice).collect::<Vec<_>>();
        let edges = nodes.iter().copied().map(arena_native).collect::<Vec<_>>();
        let object = append(arena, view(6), &refs, &edges);
        let map = append(arena, view(8), &[], &edges);
        let set = append(arena, view(9), &[], &edges);
        for node in [object, map, set] {
            assert_eq!(worklets_rust_arena_node_len(node), 1000);
            for i in 0..1000 {
                let mut borrowed = empty_arena_node();
                assert_eq!(
                    worklets_rust_arena_node_borrow_child(node, i, &mut borrowed),
                    1
                );
                assert_eq!(arena_view(borrowed).bits, i as u64);
                if node.index == object.index {
                    assert_eq!(arena_text(node, i).unwrap(), names[i]);
                }
            }
        }
        for node in nodes.into_iter().chain([object, map, set]) {
            worklets_rust_arena_node_release(node);
        }
        worklets_rust_arena_release(arena);
    }
}

#[test]
fn arena_imports_share_old_snapshot_and_child_pins_after_root_release() {
    unsafe {
        let old = worklets_rust_arena_new();
        let child = append(old, view(5), &[b"old"], &[]);
        worklets_rust_arena_seal(old);
        let new = worklets_rust_arena_new();
        let parent = append(
            new,
            view(7),
            &[],
            &[arena_native(child), arena_native(child)],
        );
        worklets_rust_arena_node_release(child);
        worklets_rust_arena_release(old);
        let mut escaped = empty_arena_node();
        assert_eq!(worklets_rust_arena_node_child(parent, 1, &mut escaped), 1);
        assert_eq!(escaped.arena, old);
        assert_eq!(escaped.index, child.index);
        worklets_rust_arena_node_release(parent);
        worklets_rust_arena_release(new);
        assert_eq!(arena_text(escaped, 0).unwrap(), b"old");
        worklets_rust_arena_node_release(escaped);
    }
}

#[test]
fn arena_foreign_barrier_retries_without_consuming_and_drops_once() {
    unsafe {
        let count = Arc::new(AtomicUsize::new(0));
        let old = worklets_rust_arena_new();
        let child = append(old, view(0), &[], &[]);
        let edge = arena_foreign(&count);
        let mut untouched = empty_arena_node();
        assert_eq!(
            worklets_rust_arena_append(old, view(7), ptr::null(), 0, &edge, 1, &mut untouched),
            0
        );
        assert_eq!(untouched.index, usize::MAX);
        assert_eq!(count.load(Ordering::SeqCst), 0);
        let current = worklets_rust_arena_new();
        let mixed = append(current, view(7), &[], &[arena_native(child), edge]);
        assert_eq!(worklets_rust_arena_node_detachable(mixed), 0);
        let next = worklets_rust_arena_new();
        let parent = append(next, view(7), &[], &[arena_native(mixed)]);
        assert_eq!(worklets_rust_arena_node_detachable(parent), 0);
        let mut cookie = 99;
        assert_eq!(worklets_rust_arena_node_foreign(mixed, 1, &mut cookie), 1);
        assert_eq!(cookie, edge.context);
        let alias = worklets_rust_arena_node_clone(parent);
        worklets_rust_arena_node_release(child);
        worklets_rust_arena_release(old);
        worklets_rust_arena_node_release(mixed);
        worklets_rust_arena_node_release(parent);
        worklets_rust_arena_release(current);
        worklets_rust_arena_release(next);
        assert_eq!(count.load(Ordering::SeqCst), 0);
        worklets_rust_arena_node_release(alias);
        assert_eq!(count.load(Ordering::SeqCst), 1);
    }
}

#[test]
fn arena_invalid_inputs_retain_cookies_and_leave_outputs_unchanged() {
    unsafe {
        let count = Arc::new(AtomicUsize::new(0));
        let arena = worklets_rust_arena_new();
        let edge = arena_foreign(&count);
        let mut out = empty_arena_node();
        for kind in [0, 1, 2, 3, 4, 5, 6, 8, 10, 11, 12, 99] {
            assert_eq!(
                worklets_rust_arena_append(arena, view(kind), ptr::null(), 0, &edge, 1, &mut out),
                -1
            );
            assert!(out.arena.is_null());
            assert_eq!(out.index, usize::MAX);
        }
        let invalid = WorkletsRustArenaEdge {
            node: WorkletsRustArenaNode { arena, index: 999 },
            context: 0,
            drop: None,
        };
        assert_eq!(
            worklets_rust_arena_append(
                arena,
                view(7),
                ptr::null(),
                0,
                [edge, invalid].as_ptr(),
                2,
                &mut out
            ),
            -1
        );
        let other = worklets_rust_arena_new();
        let pending = append(other, view(0), &[], &[]);
        assert_eq!(
            worklets_rust_arena_append(
                arena,
                view(7),
                ptr::null(),
                0,
                &arena_native(pending),
                1,
                &mut out
            ),
            -1
        );
        assert_eq!(count.load(Ordering::SeqCst), 0);
        let accepted = append(arena, view(7), &[], &[edge]);
        worklets_rust_arena_node_release(accepted);
        worklets_rust_arena_release(arena);
        assert_eq!(count.load(Ordering::SeqCst), 1);
        worklets_rust_arena_node_release(pending);
        worklets_rust_arena_release(other);
        assert_eq!(worklets_rust_arena_seal(ptr::null_mut()), -1);
        assert!(worklets_rust_arena_clone(ptr::null_mut()).is_null());
        worklets_rust_arena_node_release(empty_arena_node());
    }
}

#[test]
fn arena_partial_capture_cleanup_reenters_without_lock() {
    unsafe extern "C" fn reenter(cookie: usize) {
        unsafe {
            let count = Box::from_raw(cookie as *mut Arc<AtomicUsize>);
            let arena = worklets_rust_arena_new();
            let node = append(arena, view(0), &[], &[]);
            worklets_rust_arena_node_release(node);
            worklets_rust_arena_release(arena);
            count.fetch_add(1, Ordering::SeqCst);
        }
    }
    unsafe {
        let count = Arc::new(AtomicUsize::new(0));
        for seal in [false, true] {
            let arena = worklets_rust_arena_new();
            let edge = WorkletsRustArenaEdge {
                node: empty_arena_node(),
                context: Box::into_raw(Box::new(count.clone())) as usize,
                drop: Some(reenter),
            };
            let node = append(arena, view(7), &[], &[edge]);
            worklets_rust_arena_node_release(node);
            if seal {
                worklets_rust_arena_seal(arena);
            }
            worklets_rust_arena_release(arena);
        }
        assert_eq!(count.load(Ordering::SeqCst), 2);
    }
}

fn deep_arena_graph(external: bool, shared: bool) {
    std::thread::Builder::new()
        .stack_size(64 * 1024)
        .spawn(move || unsafe {
            let mut arena = worklets_rust_arena_new();
            let mut node = append(arena, view(0), &[], &[]);
            for _ in 0..50_000 {
                if external {
                    worklets_rust_arena_seal(arena);
                    worklets_rust_arena_release(arena);
                    arena = worklets_rust_arena_new();
                }
                let edge = arena_native(node);
                let edges = [edge, edge];
                let next = append(arena, view(7), &[], &edges[..if shared { 2 } else { 1 }]);
                worklets_rust_arena_node_release(node);
                node = next;
            }
            worklets_rust_arena_release(arena);
            worklets_rust_arena_node_release(node);
        })
        .unwrap()
        .join()
        .unwrap();
}
#[test]
fn arena_50k_local_chain_and_shared_dag_on_64k_stack() {
    deep_arena_graph(false, false);
    deep_arena_graph(false, true);
}
#[test]
fn arena_50k_cross_snapshot_chain_and_shared_dag_on_64k_stack() {
    deep_arena_graph(true, false);
    deep_arena_graph(true, true);
}

#[test]
fn arena_concurrent_seal_append_and_shared_dag_release() {
    unsafe {
        let count = Arc::new(AtomicUsize::new(0));
        let mut arena = worklets_rust_arena_new();
        let mut node = append(arena, view(7), &[], &[arena_foreign(&count)]);
        for _ in 0..1000 {
            worklets_rust_arena_seal(arena);
            worklets_rust_arena_release(arena);
            arena = worklets_rust_arena_new();
            let next = append(
                arena,
                view(7),
                &[],
                &[arena_native(node), arena_native(node)],
            );
            worklets_rust_arena_node_release(node);
            node = next;
        }
        let gate = Arc::new(std::sync::Barrier::new(8));
        let mut threads = Vec::new();
        for i in 0..8 {
            let owned = worklets_rust_arena_node_clone(node);
            let address = owned.arena as usize;
            let index = owned.index;
            let gate = gate.clone();
            threads.push(std::thread::spawn(move || {
                let arena = address as *mut WorkletsRustArena;
                let node = WorkletsRustArenaNode { arena, index };
                gate.wait();
                if i % 2 == 0 {
                    worklets_rust_arena_seal(arena);
                } else {
                    let mut out = empty_arena_node();
                    match worklets_rust_arena_append(
                        arena,
                        view(0),
                        ptr::null(),
                        0,
                        ptr::null(),
                        0,
                        &mut out,
                    ) {
                        1 => worklets_rust_arena_node_release(out),
                        0 => {}
                        status => panic!("unexpected append status {status}"),
                    }
                }
                assert_eq!(worklets_rust_arena_node_len(node), 2);
                worklets_rust_arena_node_release(node);
            }));
        }
        worklets_rust_arena_node_release(node);
        worklets_rust_arena_release(arena);
        for thread in threads {
            thread.join().unwrap();
        }
        assert_eq!(count.load(Ordering::SeqCst), 1);
    }
}

#[test]
fn arena_sensitive_nodes_are_isolated_from_pure_cache_lifetimes() {
    unsafe {
        let count = Arc::new(AtomicUsize::new(0));
        let sensitive_arena = worklets_rust_arena_new();
        let sensitive = append(sensitive_arena, view(7), &[], &[arena_foreign(&count)]);
        let mut out = empty_arena_node();
        // Successful foreign construction seals immediately, without any read.
        assert_eq!(
            worklets_rust_arena_append(
                sensitive_arena,
                view(3),
                ptr::null(),
                0,
                ptr::null(),
                0,
                &mut out
            ),
            0
        );
        let pure_arena = worklets_rust_arena_new();
        let pure = append(pure_arena, view(3), &[], &[]);
        // The stronger low-level guarantee also covers native imports whose
        // descendants are foreign (production C++ normally sends a cookie).
        assert_eq!(
            worklets_rust_arena_append(
                pure_arena,
                view(7),
                ptr::null(),
                0,
                &arena_native(sensitive),
                1,
                &mut out
            ),
            0
        );
        assert!(out.arena.is_null());
        let imported_arena = worklets_rust_arena_new();
        let imported = append(imported_arena, view(7), &[], &[arena_native(sensitive)]);
        assert_eq!(worklets_rust_arena_node_detachable(imported), 0);
        assert_eq!(
            worklets_rust_arena_append(
                imported_arena,
                view(3),
                ptr::null(),
                0,
                ptr::null(),
                0,
                &mut out
            ),
            0
        );
        worklets_rust_arena_node_release(sensitive);
        worklets_rust_arena_release(sensitive_arena);
        assert_eq!(count.load(Ordering::SeqCst), 0);
        worklets_rust_arena_node_release(imported);
        worklets_rust_arena_release(imported_arena);
        assert_eq!(count.load(Ordering::SeqCst), 1);
        // The independently cached pure node still exists without retaining the
        // foreign cookie or either identity-sensitive snapshot.
        assert_eq!(arena_view(pure).kind, 3);
        worklets_rust_arena_node_release(pure);
        worklets_rust_arena_release(pure_arena);
    }
}

#[test]
fn immediate_scalars_exact_bits_aliases_and_marker_contract() {
    unsafe {
        for kind in 0..=4 {
            for bits in [
                0,
                1,
                0x8000_0000_0000_0000,
                0x7ff8_1234_5678_9abc,
                0x7ff0_0000_0000_0001,
                0xfff8_9876_5432_10ff,
                u64::MAX,
            ] {
                if kind == 2 && bits > 1 {
                    continue;
                }
                let input = WorkletsRustNodeView {
                    bits,
                    aux1: usize::from(kind == 4),
                    ..view(kind)
                };
                let mut node = empty_arena_node();
                let status = worklets_rust_arena_node_immediate(input, &mut node);
                let canonical_bits = if kind <= 1 { 0 } else { bits };
                if usize::try_from(canonical_bits).is_err() {
                    assert_eq!(status, 0); // Exact fallback on 32-bit, never truncate.
                    assert!(node.arena.is_null());
                    assert_eq!(node.index, usize::MAX);
                    continue;
                }
                assert_eq!(status, 1);
                assert!(!node.arena.is_null());
                let actual = arena_view(node);
                assert_eq!(
                    (
                        actual.kind,
                        actual.bits,
                        actual.aux1,
                        actual.aux2,
                        actual.present
                    ),
                    (kind, canonical_bits, usize::from(kind == 4), 0, u64::MAX)
                );
                let alias = worklets_rust_arena_node_clone(node);
                assert_eq!((alias.arena, alias.index), (node.arena, node.index));
                assert_eq!(worklets_rust_arena_clone(node.arena), node.arena);
                assert_eq!(worklets_rust_arena_seal(node.arena), 1);
                worklets_rust_arena_release(node.arena);
                worklets_rust_arena_node_release(node);
                assert_eq!(arena_view(alias).bits, canonical_bits);
                assert_eq!(worklets_rust_arena_node_detachable(alias), 1);
                assert_eq!(worklets_rust_arena_node_len(alias), 0);
                let mut child = empty_arena_node();
                assert_eq!(
                    worklets_rust_arena_node_borrow_child(alias, 0, &mut child),
                    -1
                );
                assert_eq!(worklets_rust_arena_node_child(alias, 0, &mut child), -1);
                assert!(child.arena.is_null() && child.index == usize::MAX);
                let mut text = WorkletsRustNodeText {
                    data: ptr::null(),
                    len: 987,
                };
                assert_eq!(worklets_rust_arena_node_text(alias, 0, &mut text), -1);
                assert!(text.data.is_null() && text.len == 987);
                let mut cookie = 654;
                assert_eq!(worklets_rust_arena_node_foreign(alias, 0, &mut cookie), -1);
                assert_eq!(cookie, 654);
                assert_eq!(
                    worklets_rust_arena_append(
                        alias.arena,
                        view(0),
                        ptr::null(),
                        0,
                        ptr::null(),
                        0,
                        &mut child
                    ),
                    0
                );
                assert!(child.arena.is_null() && child.index == usize::MAX);
                worklets_rust_arena_node_release(alias);
            }
        }
    }
}

#[test]
fn immediate_rejection_preserves_outputs_and_foreign_ownership() {
    unsafe {
        let mut out = empty_arena_node();
        for input in [view(5), view(8), view(4)] {
            assert_eq!(worklets_rust_arena_node_immediate(input, &mut out), 0);
            assert!(out.arena.is_null() && out.index == usize::MAX);
        }
        assert_eq!(
            worklets_rust_arena_node_immediate(view(0), ptr::null_mut()),
            -1
        );
        assert_eq!(
            worklets_rust_arena_node_immediate(
                WorkletsRustNodeView { bits: 2, ..view(2) },
                &mut out
            ),
            -1
        );
        assert!(out.arena.is_null() && out.index == usize::MAX);
        assert_eq!(worklets_rust_arena_node_immediate(view(2), &mut out), 1);
        let malformed = WorkletsRustArenaNode { index: 2, ..out };
        assert!(worklets_rust_arena_node_clone(malformed).arena.is_null());
        let mut metadata = view(99);
        assert_eq!(worklets_rust_arena_node_view(malformed, &mut metadata), -1);
        assert_eq!(metadata.kind, 99);
        assert_eq!(worklets_rust_arena_node_detachable(malformed), 0);
        let count = Arc::new(AtomicUsize::new(0));
        let foreign = arena_foreign(&count);
        let edges = [foreign, arena_native(malformed)];
        let arena = worklets_rust_arena_new();
        let mut unchanged = empty_arena_node();
        assert_eq!(
            worklets_rust_arena_append(
                arena,
                view(7),
                ptr::null(),
                0,
                edges.as_ptr(),
                2,
                &mut unchanged
            ),
            -1
        );
        assert!(unchanged.arena.is_null() && unchanged.index == usize::MAX);
        worklets_rust_arena_release(arena);
        assert_eq!(count.load(Ordering::SeqCst), 0);
        foreign.drop.unwrap()(foreign.context);
        assert_eq!(count.load(Ordering::SeqCst), 1);
        worklets_rust_arena_node_release(out);
    }
}

#[test]
fn immediate_imports_are_local_packed_nodes_with_normal_owned_borrowed_refs() {
    unsafe {
        let mut number = empty_arena_node();
        let bits = if usize::BITS == 64 {
            0x7ff8_1234_5678_9abc
        } else {
            123
        };
        assert_eq!(
            worklets_rust_arena_node_immediate(
                WorkletsRustNodeView { bits, ..view(3) },
                &mut number
            ),
            1
        );
        let arena = worklets_rust_arena_new();
        let parent = append(
            arena,
            view(7),
            &[],
            &[arena_native(number), arena_native(number)],
        );
        let owner = std::mem::ManuallyDrop::new(Arc::from_raw(arena));
        assert_eq!(Arc::strong_count(&owner), 2); // caller + parent, no scalar imports
        let mut borrowed = empty_arena_node();
        assert_eq!(
            worklets_rust_arena_node_borrow_child(parent, 0, &mut borrowed),
            1
        );
        assert_eq!(borrowed.arena, arena);
        assert!(borrowed.index < parent.index);
        assert_eq!(Arc::strong_count(&owner), 2);
        let mut escaped = empty_arena_node();
        assert_eq!(worklets_rust_arena_node_child(parent, 1, &mut escaped), 1);
        assert_eq!(Arc::strong_count(&owner), 3);
        worklets_rust_arena_node_release(number);
        worklets_rust_arena_node_release(parent);
        assert_eq!(Arc::strong_count(&owner), 2);
        assert_eq!(arena_view(borrowed).bits, bits);
        worklets_rust_arena_release(arena);
        assert_eq!(arena_view(escaped).bits, bits);
        let alias = worklets_rust_arena_node_clone(escaped);
        worklets_rust_arena_node_release(escaped);
        assert_eq!(arena_view(alias).bits, bits);
        worklets_rust_arena_node_release(alias);
    }
}

#[test]
fn immediate_aliases_are_independent_across_threads_without_refcounts() {
    let threads = (0..8)
        .map(|thread| {
            std::thread::spawn(move || unsafe {
                for i in 0..1024 {
                    let mut node = empty_arena_node();
                    let bits = (thread * 1024 + i) as u64;
                    assert_eq!(
                        worklets_rust_arena_node_immediate(
                            WorkletsRustNodeView { bits, ..view(3) },
                            &mut node
                        ),
                        1
                    );
                    let alias = worklets_rust_arena_node_clone(node);
                    worklets_rust_arena_node_release(node);
                    assert_eq!(arena_view(alias).bits, bits);
                    worklets_rust_arena_node_release(alias);
                }
            })
        })
        .collect::<Vec<_>>();
    for thread in threads {
        thread.join().unwrap();
    }
}

#[test]
fn immediate_empty_kinds_canonical_metadata_and_invalid_reads() {
    unsafe {
        for kind in [6, 7] {
            let mut node = empty_arena_node();
            assert_eq!(worklets_rust_arena_node_immediate(view(kind), &mut node), 1);
            assert_eq!(node.index, 0);
            let actual = arena_view(node);
            assert_eq!(
                (
                    actual.kind,
                    actual.bits,
                    actual.aux1,
                    actual.aux2,
                    actual.present
                ),
                (kind, 0, 0, 0, u64::MAX)
            );
            let alias = worklets_rust_arena_node_clone(node);
            assert_eq!((alias.arena, alias.index), (node.arena, node.index));
            assert_eq!(worklets_rust_arena_clone(node.arena), node.arena);
            assert_eq!(worklets_rust_arena_seal(node.arena), 1);
            worklets_rust_arena_release(node.arena);
            worklets_rust_arena_node_release(node);
            assert_eq!(arena_view(alias).kind, kind);
            assert_eq!(worklets_rust_arena_node_len(alias), 0);
            assert_eq!(worklets_rust_arena_node_detachable(alias), 1);
            let mut unchanged = empty_arena_node();
            assert_eq!(
                worklets_rust_arena_node_borrow_child(alias, 0, &mut unchanged),
                -1
            );
            assert_eq!(worklets_rust_arena_node_child(alias, 0, &mut unchanged), -1);
            assert_eq!(
                worklets_rust_arena_append(
                    alias.arena,
                    view(7),
                    ptr::null(),
                    0,
                    ptr::null(),
                    0,
                    &mut unchanged
                ),
                0
            );
            assert!(unchanged.arena.is_null() && unchanged.index == usize::MAX);
            let mut text = WorkletsRustNodeText {
                data: ptr::null(),
                len: 123,
            };
            assert_eq!(worklets_rust_arena_node_text(alias, 0, &mut text), -1);
            assert!(text.data.is_null() && text.len == 123);
            let mut cookie = 456;
            assert_eq!(worklets_rust_arena_node_foreign(alias, 0, &mut cookie), -1);
            assert_eq!(cookie, 456);
            let malformed = WorkletsRustArenaNode { index: 1, ..alias };
            assert!(worklets_rust_arena_node_clone(malformed).arena.is_null());
            assert_eq!(worklets_rust_arena_node_detachable(malformed), 0);
            let mut output = view(99);
            assert_eq!(worklets_rust_arena_node_view(malformed, &mut output), -1);
            assert_eq!(output.kind, 99);
            for noncanonical in [
                WorkletsRustNodeView {
                    bits: 1,
                    ..view(kind)
                },
                WorkletsRustNodeView {
                    aux1: 1,
                    ..view(kind)
                },
                WorkletsRustNodeView {
                    aux2: 1,
                    ..view(kind)
                },
                WorkletsRustNodeView {
                    present: 0,
                    ..view(kind)
                },
            ] {
                assert_eq!(
                    worklets_rust_arena_node_immediate(noncanonical, &mut unchanged),
                    0
                );
                assert!(unchanged.arena.is_null() && unchanged.index == usize::MAX);
            }
            assert_eq!(
                worklets_rust_arena_node_immediate(view(kind), ptr::null_mut()),
                -1
            );
            worklets_rust_arena_node_release(alias);
        }
        // Dense owner ordinals must not accidentally recognize string kind 5.
        assert_eq!(
            worklets_rust_arena_node_immediate(view(5), &mut empty_arena_node()),
            0
        );
    }
}

#[test]
fn immediate_empty_imports_are_local_and_foreign_cleanup_is_exact() {
    unsafe {
        let mut object = empty_arena_node();
        let mut array = empty_arena_node();
        assert_eq!(worklets_rust_arena_node_immediate(view(6), &mut object), 1);
        assert_eq!(worklets_rust_arena_node_immediate(view(7), &mut array), 1);
        assert_ne!(object.arena, array.arena);
        let arena = worklets_rust_arena_new();
        let root = append(
            arena,
            view(7),
            &[],
            &[
                arena_native(object),
                arena_native(array),
                arena_native(object),
            ],
        );
        let owner = std::mem::ManuallyDrop::new(Arc::from_raw(arena));
        assert_eq!(Arc::strong_count(&owner), 2);
        for (i, kind) in [6, 7, 6].into_iter().enumerate() {
            let mut child = empty_arena_node();
            assert_eq!(
                worklets_rust_arena_node_borrow_child(root, i, &mut child),
                1
            );
            assert_eq!(child.arena, arena);
            assert!(child.index < root.index);
            assert_eq!(arena_view(child).kind, kind);
            assert_eq!(worklets_rust_arena_node_len(child), 0);
            assert_eq!(Arc::strong_count(&owner), 2);
        }
        let mut escaped = empty_arena_node();
        assert_eq!(worklets_rust_arena_node_child(root, 1, &mut escaped), 1);
        assert_eq!(Arc::strong_count(&owner), 3);
        worklets_rust_arena_node_release(root);
        worklets_rust_arena_release(arena);
        assert_eq!(arena_view(escaped).kind, 7);
        worklets_rust_arena_node_release(escaped);

        let count = Arc::new(AtomicUsize::new(0));
        let mixed_arena = worklets_rust_arena_new();
        let mixed = append(
            mixed_arena,
            view(6),
            &[b"object", b"foreign", b"array"],
            &[
                arena_native(object),
                arena_foreign(&count),
                arena_native(array),
            ],
        );
        assert_eq!(worklets_rust_arena_node_detachable(mixed), 0);
        let mut child = empty_arena_node();
        assert_eq!(worklets_rust_arena_node_child(mixed, 0, &mut child), 1);
        worklets_rust_arena_node_release(object);
        worklets_rust_arena_node_release(array);
        worklets_rust_arena_node_release(mixed);
        worklets_rust_arena_release(mixed_arena);
        // Escaping a child pins its enclosing snapshot, including foreign siblings.
        assert_eq!(count.load(Ordering::SeqCst), 0);
        assert_eq!(arena_view(child).kind, 6);
        worklets_rust_arena_node_release(child);
        assert_eq!(count.load(Ordering::SeqCst), 1);
    }
}

#[test]
fn packed_common_count_preserves_all_schema_ranges_in_one_snapshot() {
    unsafe {
        let arena = worklets_rust_arena_new();
        let mut scalar_view = view(3);
        scalar_view.bits = (-0.0f64).to_bits();
        let scalar = append(arena, scalar_view, &[], &[]);
        let raw_scalar = make(scalar_view, &[], &[]);
        let mut cases = Vec::new();
        for kind in 0..=12 {
            let mut v = view(kind);
            let (fields, children): (Vec<&[u8]>, usize) = match kind {
                2 => {
                    v.bits = 1;
                    (vec![], 0)
                }
                3 => {
                    v.bits = 0x7ff8_1234_5678_9abc;
                    (vec![], 0)
                }
                4 => (vec![b"-18446744073709551616000000"], 0),
                5 => (vec![b"string\0\xff"], 0),
                6 => (vec![b"first", b"__proto__", b"last\0"], 3),
                7 | 8 => (vec![], 4),
                9 => (vec![], 2),
                10 => {
                    v.present = 1;
                    (vec![b"bytes\0\xff"], 0)
                }
                11 => (vec![b"pattern\0", b"gim"], 0),
                12 => {
                    v.present = 3;
                    (vec![b"Error", b"message", b"ignored absent stack"], 0)
                }
                _ => (vec![], 0),
            };
            cases.push((v, fields, children));
        }
        let mut int64 = view(4);
        int64.aux1 = 1;
        int64.bits = i64::MIN as u64;
        cases.push((int64, vec![], 0));
        let mut typed_bytes = view(10);
        typed_bytes.present = 3;
        typed_bytes.aux1 = 11;
        typed_bytes.aux2 = 5;
        cases.push((typed_bytes, vec![b"\0\xff", b"Uint16Array"], 0));
        let mut error = view(12);
        error.present = 7;
        cases.push((error, vec![b"TypeError", b"message2", b"stack\0"], 0));
        let mut nodes = Vec::new();
        for (v, fields, children) in &cases {
            let packed = append(arena, *v, fields, &vec![arena_native(scalar); *children]);
            let raw = make(*v, fields, &vec![native(raw_scalar); *children]);
            nodes.push((packed, raw));
        }
        // Pending metadata reads must not confuse text counts with child counts.
        for ((packed, raw), (_, _, children)) in nodes.iter().zip(&cases) {
            let actual = arena_view(*packed);
            let expected = getview(*raw);
            assert_eq!(actual.kind, expected.kind);
            assert_eq!(actual.bits, expected.bits);
            assert_eq!(actual.aux1, expected.aux1);
            assert_eq!(actual.aux2, expected.aux2);
            assert_eq!(actual.present, expected.present);
            assert_eq!(worklets_rust_arena_node_len(*packed), *children);
        }
        assert_eq!(worklets_rust_arena_seal(arena), 1);
        for ((packed, raw), (_, fields, children)) in nodes.iter().zip(&cases) {
            let outer = worklets_rust_arena_new();
            let outer_node = append(outer, view(7), &[], &[arena_native(*packed)]);
            check_fused(outer_node, 0);
            worklets_rust_arena_release(outer);
            worklets_rust_arena_node_release(outer_node);
            for i in 0..fields.len() {
                assert_eq!(arena_text(*packed, i), text(*raw, i));
            }
            for i in 0..*children {
                let mut child = empty_arena_node();
                assert_eq!(
                    worklets_rust_arena_node_borrow_child(*packed, i, &mut child),
                    1
                );
                assert_eq!(arena_view(child).bits, scalar_view.bits);
            }
            let mut child = empty_arena_node();
            assert_eq!(
                worklets_rust_arena_node_borrow_child(*packed, *children, &mut child),
                -1
            );
            assert!(child.arena.is_null());
            assert_eq!(child.index, usize::MAX);
            let mut bytes = WorkletsRustNodeText {
                data: ptr::null(),
                len: 999,
            };
            assert_eq!(
                worklets_rust_arena_node_text(*packed, fields.len() + 1, &mut bytes),
                -1
            );
            assert!(bytes.data.is_null());
            assert_eq!(bytes.len, 999);
        }
        worklets_rust_arena_release(arena);
        // Each returned facade still independently pins the shared snapshot.
        for ((packed, raw), (_, fields, _)) in nodes.into_iter().zip(&cases) {
            for i in 0..fields.len() {
                assert_eq!(arena_text(packed, i), text(raw, i));
            }
            worklets_rust_arena_node_release(packed);
            worklets_rust_node_release(raw);
        }
        worklets_rust_arena_node_release(scalar);
        worklets_rust_node_release(raw_scalar);
    }
}

#[test]
fn packed_invalid_text_size_retains_foreign_ownership_and_output() {
    unsafe {
        let arena = worklets_rust_arena_new();
        let count = Arc::new(AtomicUsize::new(0));
        let edge = arena_foreign(&count);
        let invalid = WorkletsRustNodeText {
            data: b"key".as_ptr(),
            len: isize::MAX as usize + 1,
        };
        let mut out = empty_arena_node();
        // The oversized span is rejected before reading bytes or taking cookies.
        assert_eq!(
            worklets_rust_arena_append(arena, view(6), &invalid, 1, &edge, 1, &mut out),
            -1
        );
        assert!(out.arena.is_null());
        assert_eq!(out.index, usize::MAX);
        assert_eq!(count.load(Ordering::SeqCst), 0);
        let accepted = append(arena, view(6), &[b"key"], &[edge]);
        assert_eq!(worklets_rust_arena_node_len(accepted), 1);
        assert_eq!(arena_text(accepted, 0), Some(b"key".to_vec()));
        worklets_rust_arena_release(arena);
        assert_eq!(count.load(Ordering::SeqCst), 0);
        worklets_rust_arena_node_release(accepted);
        assert_eq!(count.load(Ordering::SeqCst), 1);
    }
}

unsafe fn check_fused(parent: WorkletsRustArenaNode, i: usize) {
    unsafe {
        let mut old = empty_arena_node();
        assert_eq!(
            worklets_rust_arena_node_borrow_child(parent, i, &mut old),
            1
        );
        let mut out = WorkletsRustArenaChildView {
            node: empty_arena_node(),
            view: view(99),
            child_count: 999,
            foreign_context: 777,
        };
        assert_eq!(
            worklets_rust_arena_node_borrow_child_view(parent, i, &mut out),
            1
        );
        let expected = arena_view(old);
        assert_eq!((out.node.arena, out.node.index), (old.arena, old.index));
        assert_eq!(
            (
                out.view.kind,
                out.view.bits,
                out.view.aux1,
                out.view.aux2,
                out.view.present
            ),
            (
                expected.kind,
                expected.bits,
                expected.aux1,
                expected.aux2,
                expected.present
            )
        );
        assert_eq!(out.child_count, worklets_rust_arena_node_len(old));
        assert_eq!(out.foreign_context, 0);
    }
}
#[test]
fn fused_child_local_external_foreign_and_invalid_outputs() {
    unsafe extern "C" fn zero_drop(context: usize) {
        assert_eq!(context, 0);
    }
    unsafe {
        let a = worklets_rust_arena_new();
        let scalar = append(a, view(3), &[], &[]);
        let parent = append(a, view(7), &[], &[arena_native(scalar)]);
        check_fused(parent, 0);
        let b = worklets_rust_arena_new();
        let imported = append(b, view(7), &[], &[arena_native(parent)]);
        check_fused(imported, 0);
        let clone = worklets_rust_arena_node_clone(imported);
        worklets_rust_arena_node_release(imported);
        check_fused(clone, 0);
        let mut out = WorkletsRustArenaChildView {
            node: empty_arena_node(),
            view: view(99),
            child_count: 999,
            foreign_context: 777,
        };
        assert_eq!(
            worklets_rust_arena_node_borrow_child_view(parent, 1, &mut out),
            -1
        );
        assert_eq!(
            (out.view.kind, out.child_count, out.foreign_context),
            (99, 999, 777)
        );
        assert_eq!(
            worklets_rust_arena_node_borrow_child_view(parent, 0, ptr::null_mut()),
            -1
        );
        assert_eq!(
            worklets_rust_arena_node_borrow_child_view(empty_arena_node(), 0, &mut out),
            -1
        );
        let c = worklets_rust_arena_new();
        let count = Arc::new(AtomicUsize::new(0));
        let mixed = append(
            c,
            view(7),
            &[],
            &[
                WorkletsRustArenaEdge {
                    node: empty_arena_node(),
                    context: 0,
                    drop: Some(zero_drop),
                },
                arena_foreign(&count),
            ],
        );
        assert_eq!(
            worklets_rust_arena_node_borrow_child_view(mixed, 0, &mut out),
            0
        );
        assert_eq!(out.foreign_context, 0);
        assert!(out.node.arena.is_null());
        assert_eq!(
            worklets_rust_arena_node_borrow_child_view(mixed, 1, &mut out),
            0
        );
        assert_ne!(out.foreign_context, 0);
        assert_eq!(count.load(Ordering::SeqCst), 0);
        worklets_rust_arena_release(c);
        worklets_rust_arena_node_release(mixed);
        assert_eq!(count.load(Ordering::SeqCst), 1);
        worklets_rust_arena_release(a);
        worklets_rust_arena_release(b);
        worklets_rust_arena_node_release(clone);
        worklets_rust_arena_node_release(parent);
        worklets_rust_arena_node_release(scalar);
    }
}
