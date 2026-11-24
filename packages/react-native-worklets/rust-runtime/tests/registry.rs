//! Lifecycle ABI: liveness differs from readiness, and read guards pin removal.
use std::sync::{Arc, Barrier, Mutex, mpsc};
use std::thread;
use std::time::Duration;
use worklets_rust_runtime::*;

struct Registry(usize);
impl Registry {
    fn new() -> Self {
        Self(worklets_rust_registry_new(3) as usize)
    }
    fn ptr(&self) -> *mut WorkletsRustRegistry {
        self.0 as *mut WorkletsRustRegistry
    }
    fn created(&self, id: u64) {
        unsafe { worklets_rust_registry_created(self.ptr(), id) }
    }
    fn contains(&self, id: u64) -> bool {
        unsafe {
            let guard = worklets_rust_registry_read(self.ptr());
            let found = worklets_rust_registry_contains(guard, id);
            worklets_rust_registry_read_release(guard);
            found
        }
    }
    fn ids(&self) -> Vec<u64> {
        unsafe extern "C" fn visit(out: usize, id: u64, _: usize) {
            unsafe { &mut *(out as *mut Vec<u64>) }.push(id);
        }
        let mut ids = Vec::new();
        unsafe {
            let guard = worklets_rust_registry_read(self.ptr());
            worklets_rust_registry_visit(guard, true, 0, &mut ids as *mut Vec<u64> as usize, visit);
            worklets_rust_registry_read_release(guard);
        }
        ids
    }
}
impl Drop for Registry {
    fn drop(&mut self) {
        unsafe { worklets_rust_registry_release(self.ptr()) }
    }
}
unsafe extern "C" fn noop(_: usize) {}
fn weak() -> WorkletsRustWeakRuntime {
    WorkletsRustWeakRuntime {
        context: 0,
        drop: noop,
    }
}

#[test]
fn live_unready_ready_sorted_removed_and_duplicate_created() {
    let registry = Registry::new();
    for id in [8, 3, 5] {
        registry.created(id);
    }
    assert!(registry.contains(8));
    assert!(registry.ids().is_empty());
    unsafe {
        assert!(worklets_rust_registry_ready(registry.ptr(), 8, weak()));
        assert!(worklets_rust_registry_ready(registry.ptr(), 3, weak()));
        assert!(!worklets_rust_registry_ready(registry.ptr(), 99, weak()));
    }
    registry.created(8); // Must not regress ready state.
    assert_eq!(registry.ids(), [3, 8]);
    unsafe { worklets_rust_registry_destroyed(registry.ptr(), 3) };
    assert!(!registry.contains(3));
    assert_eq!(registry.ids(), [8]);
}

#[test]
fn unique_creation_ids_under_contention() {
    let registry = Arc::new(Registry::new());
    let workers: Vec<_> = (0..8)
        .map(|_| {
            let registry = registry.clone();
            thread::spawn(move || {
                (0..1000)
                    .map(|_| unsafe { worklets_rust_registry_next_id(registry.ptr()) })
                    .collect::<Vec<_>>()
            })
        })
        .collect();
    let mut ids: Vec<_> = workers
        .into_iter()
        .flat_map(|w| w.join().unwrap())
        .collect();
    ids.sort_unstable();
    assert_eq!(ids, (3..8003).collect::<Vec<_>>());
}

#[test]
fn read_guard_blocks_removal_until_foreign_handle_destruction_finishes() {
    let registry = Arc::new(Registry::new());
    registry.created(3);
    let guard = unsafe { worklets_rust_registry_read(registry.ptr()) };
    let (begun_tx, begun_rx) = mpsc::channel();
    let (done_tx, done_rx) = mpsc::channel();
    let worker = {
        let registry = registry.clone();
        thread::spawn(move || {
            begun_tx.send(()).unwrap();
            unsafe { worklets_rust_registry_destroyed(registry.ptr(), 3) };
            done_tx.send(()).unwrap();
        })
    };
    begun_rx.recv_timeout(Duration::from_secs(5)).unwrap();
    assert!(done_rx.recv_timeout(Duration::from_millis(40)).is_err());
    assert!(unsafe { worklets_rust_registry_contains(guard, 3) });
    unsafe { worklets_rust_registry_read_release(guard) };
    done_rx.recv_timeout(Duration::from_secs(5)).unwrap();
    worker.join().unwrap();
    assert!(!registry.contains(3));
}

struct Reenter {
    registry: usize,
    drops: Arc<Mutex<Vec<u64>>>,
    id: u64,
}
unsafe extern "C" fn drop_reenter(cookie: usize) {
    let state = unsafe { Box::from_raw(cookie as *mut Reenter) };
    // Requires writer lock: deadlocks if foreign drop runs under registry lock.
    unsafe { worklets_rust_registry_created(state.registry as *const WorkletsRustRegistry, 999) };
    state.drops.lock().unwrap().push(state.id);
}
fn reentrant(
    registry: &Registry,
    drops: &Arc<Mutex<Vec<u64>>>,
    id: u64,
) -> WorkletsRustWeakRuntime {
    WorkletsRustWeakRuntime {
        context: Box::into_raw(Box::new(Reenter {
            registry: registry.0,
            drops: drops.clone(),
            id,
        })) as usize,
        drop: drop_reenter,
    }
}
#[test]
fn replacement_rejection_and_removal_drop_once_outside_lock() {
    // Bound the liveness test even if a regression deadlocks a callback.
    let (tx, rx) = mpsc::channel();
    let worker = thread::spawn(move || {
        let registry = Registry::new();
        let drops = Arc::new(Mutex::new(Vec::new()));
        registry.created(3);
        unsafe {
            assert!(worklets_rust_registry_ready(
                registry.ptr(),
                3,
                reentrant(&registry, &drops, 1)
            ));
            assert!(worklets_rust_registry_ready(
                registry.ptr(),
                3,
                reentrant(&registry, &drops, 2)
            ));
            assert!(!worklets_rust_registry_ready(
                registry.ptr(),
                4,
                reentrant(&registry, &drops, 3)
            ));
            worklets_rust_registry_destroyed(registry.ptr(), 3);
        }
        assert_eq!(*drops.lock().unwrap(), [1, 3, 2]);
        tx.send(()).unwrap();
    });
    rx.recv_timeout(Duration::from_secs(5)).unwrap();
    worker.join().unwrap();
}

#[test]
fn concurrent_ready_lookup_remove_liveness() {
    let registry = Arc::new(Registry::new());
    let barrier = Arc::new(Barrier::new(5));
    let threads: Vec<_> = (0..4)
        .map(|worker| {
            let registry = registry.clone();
            let barrier = barrier.clone();
            thread::spawn(move || {
                barrier.wait();
                for n in 0..500 {
                    let id = 3 + worker * 500 + n;
                    registry.created(id);
                    unsafe {
                        assert!(worklets_rust_registry_ready(registry.ptr(), id, weak()));
                    }
                    assert!(registry.contains(id));
                    let ids = registry.ids();
                    assert!(ids.windows(2).all(|pair| pair[0] < pair[1]));
                    unsafe { worklets_rust_registry_destroyed(registry.ptr(), id) };
                }
            })
        })
        .collect();
    barrier.wait();
    for worker in threads {
        worker.join().unwrap();
    }
    assert!(registry.ids().is_empty());
}

#[test]
fn release_cleans_pending_weak_records_exactly_once() {
    unsafe extern "C" fn drop_counter(cookie: usize) {
        drop(unsafe { Box::from_raw(cookie as *mut Arc<()>) });
    }
    let count = Arc::new(());
    {
        let registry = Registry::new();
        for id in 3..13 {
            registry.created(id);
            unsafe {
                assert!(worklets_rust_registry_ready(
                    registry.ptr(),
                    id,
                    WorkletsRustWeakRuntime {
                        context: Box::into_raw(Box::new(count.clone())) as usize,
                        drop: drop_counter,
                    }
                ));
            }
        }
        assert_eq!(Arc::strong_count(&count), 11);
    }
    assert_eq!(Arc::strong_count(&count), 1);
}

unsafe fn append(registry: &Registry, code: &[u8], source: &[u8]) {
    unsafe {
        worklets_rust_registry_append_update(
            registry.ptr(),
            code.as_ptr(),
            code.len(),
            source.as_ptr(),
            source.len(),
        )
    }
}
unsafe fn update_bytes(
    view: *const WorkletsRustRegistryUpdates<'_>,
    index: usize,
    source: bool,
) -> Vec<u8> {
    let mut len = 0;
    let ptr = unsafe { worklets_rust_registry_update_bytes(view, index, source, &mut len) };
    unsafe { std::slice::from_raw_parts(ptr, len) }.to_vec()
}

#[test]
fn debug_replay_preserves_order_and_arbitrary_bytes_without_pinning_runtime_removal() {
    let registry = Registry::new();
    registry.created(3);
    unsafe {
        append(&registry, b"first\0\xff", b"source1");
        append(&registry, b"second", b"");
        let view = worklets_rust_registry_updates(registry.ptr());
        assert_eq!(worklets_rust_registry_updates_len(view), 2);
        assert_eq!(update_bytes(view, 0, false), b"first\0\xff");
        assert_eq!(update_bytes(view, 0, true), b"source1");
        assert_eq!(update_bytes(view, 1, false), b"second");
        assert_eq!(update_bytes(view, 1, true), b"");
        // Evaluation may release a last runtime owner. Updates have an independent lock.
        worklets_rust_registry_destroyed(registry.ptr(), 3);
        assert!(!registry.contains(3));
        worklets_rust_registry_updates_release(view);
    }
}

#[test]
fn replay_view_keeps_buffers_stable_and_blocks_append_until_release() {
    let registry = Arc::new(Registry::new());
    unsafe { append(&registry, b"retained", b"source") };
    let view = unsafe { worklets_rust_registry_updates(registry.ptr()) };
    let (started_tx, started_rx) = mpsc::channel();
    let (done_tx, done_rx) = mpsc::channel();
    let worker = {
        let registry = registry.clone();
        thread::spawn(move || {
            started_tx.send(()).unwrap();
            unsafe { append(&registry, b"new", b"next") };
            done_tx.send(()).unwrap();
        })
    };
    started_rx.recv_timeout(Duration::from_secs(5)).unwrap();
    assert!(done_rx.recv_timeout(Duration::from_millis(40)).is_err());
    unsafe {
        assert_eq!(update_bytes(view, 0, false), b"retained");
        worklets_rust_registry_updates_release(view);
    }
    done_rx.recv_timeout(Duration::from_secs(5)).unwrap();
    worker.join().unwrap();
    unsafe {
        let view = worklets_rust_registry_updates(registry.ptr());
        assert_eq!(worklets_rust_registry_updates_len(view), 2);
        assert_eq!(update_bytes(view, 1, false), b"new");
        worklets_rust_registry_updates_release(view);
    }
}
