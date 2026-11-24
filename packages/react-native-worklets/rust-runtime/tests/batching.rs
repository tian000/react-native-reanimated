use std::sync::Arc;
use std::sync::atomic::{AtomicUsize, Ordering};
use std::thread;
use worklets_rust_runtime::*;

struct Owner(*mut WorkletsRustBatchQueue);
impl Owner {
    fn new() -> Self {
        Self(worklets_rust_batch_queue_new())
    }
}
impl Drop for Owner {
    fn drop(&mut self) {
        unsafe { worklets_rust_batch_queue_release(self.0) };
    }
}
struct Cookie {
    id: usize,
    drops: Arc<AtomicUsize>,
}
unsafe extern "C" fn destroy(context: usize) {
    let c = unsafe { Box::from_raw(context as *mut Cookie) };
    c.drops.fetch_add(1, Ordering::SeqCst);
}
fn item(id: usize, drops: &Arc<AtomicUsize>) -> WorkletsRustBatchItem {
    WorkletsRustBatchItem {
        context: Box::into_raw(Box::new(Cookie {
            id,
            drops: drops.clone(),
        })) as usize,
        drop: Some(destroy),
    }
}
unsafe fn drain(batch: *mut WorkletsRustBatch) -> Vec<usize> {
    assert!(!batch.is_null());
    let mut out = WorkletsRustBatchItem {
        context: 0,
        drop: None,
    };
    let mut ids = vec![];
    while unsafe { worklets_rust_batch_pop(batch, &mut out) } == 1 {
        ids.push(unsafe { (*(out.context as *const Cookie)).id });
        unsafe { (out.drop.unwrap())(out.context) };
    }
    unsafe { worklets_rust_batch_release(batch) };
    ids
}
#[test]
fn snapshot_fifo_leaves_later_pushes_for_next_frame() {
    let q = Owner::new();
    let drops = Arc::new(AtomicUsize::new(0));
    unsafe {
        assert_eq!(drain(worklets_rust_batch_queue_take(q.0)), vec![]);
        for id in 0..3 {
            assert_eq!(worklets_rust_batch_queue_push(q.0, item(id, &drops)), 1);
        }
        let batch = worklets_rust_batch_queue_take(q.0);
        worklets_rust_batch_queue_push(q.0, item(3, &drops));
        assert_eq!(drain(batch), vec![0, 1, 2]);
        assert_eq!(drain(worklets_rust_batch_queue_take(q.0)), vec![3]);
    }
    assert_eq!(drops.load(Ordering::SeqCst), 4);
}
#[test]
fn gate_coalesces_and_snapshot_does_not_reset_it() {
    let q = Owner::new();
    unsafe {
        assert_eq!(worklets_rust_batch_queue_request(q.0), 1);
        for _ in 0..10 {
            assert_eq!(worklets_rust_batch_queue_request(q.0), 0);
        }
        drain(worklets_rust_batch_queue_take(q.0));
        assert_eq!(worklets_rust_batch_queue_request(q.0), 0);
        worklets_rust_batch_queue_reset_request(q.0);
        assert_eq!(worklets_rust_batch_queue_request(q.0), 1);
    }
}
#[test]
fn concurrent_request_has_one_winner_per_reset() {
    let q = Owner::new();
    for _ in 0..4 {
        let winners = AtomicUsize::new(0);
        thread::scope(|scope| {
            for _ in 0..8 {
                let handle = q.0 as usize;
                let winners = &winners;
                scope.spawn(move || {
                    if unsafe { worklets_rust_batch_queue_request(handle as *const _) } == 1 {
                        winners.fetch_add(1, Ordering::SeqCst);
                    }
                });
            }
        });
        assert_eq!(winners.load(Ordering::SeqCst), 1);
        unsafe { worklets_rust_batch_queue_reset_request(q.0) };
    }
}
#[test]
fn queue_and_partial_batch_cleanup_are_exclusive() {
    let q = Owner::new();
    let drops = Arc::new(AtomicUsize::new(0));
    unsafe {
        for id in 0..3 {
            worklets_rust_batch_queue_push(q.0, item(id, &drops));
        }
        let batch = worklets_rust_batch_queue_take(q.0);
        worklets_rust_batch_queue_push(q.0, item(3, &drops));
        let mut out = WorkletsRustBatchItem {
            context: 0,
            drop: None,
        };
        assert_eq!(worklets_rust_batch_pop(batch, &mut out), 1);
        drop(q);
        assert_eq!(drops.load(Ordering::SeqCst), 1);
        worklets_rust_batch_release(batch);
        assert_eq!(drops.load(Ordering::SeqCst), 3);
        (out.drop.unwrap())(out.context);
    }
    assert_eq!(drops.load(Ordering::SeqCst), 4);
}
#[test]
fn invalid_records_retain_ownership_and_null_queue_consumes_valid() {
    let drops = Arc::new(AtomicUsize::new(0));
    unsafe {
        assert_eq!(
            worklets_rust_batch_queue_push(std::ptr::null(), item(0, &drops)),
            -1
        );
        let mut malformed = item(1, &drops);
        malformed.drop = None;
        assert_eq!(
            worklets_rust_batch_queue_push(std::ptr::null(), malformed),
            -1
        );
        assert_eq!(drops.load(Ordering::SeqCst), 1);
        destroy(malformed.context);
        let mut out = WorkletsRustBatchItem {
            context: 123,
            drop: None,
        };
        assert_eq!(worklets_rust_batch_pop(std::ptr::null_mut(), &mut out), -1);
        assert_eq!(out.context, 123);
        assert!(worklets_rust_batch_queue_take(std::ptr::null()).is_null());
        worklets_rust_batch_queue_release(std::ptr::null_mut());
        worklets_rust_batch_release(std::ptr::null_mut());
    }
}
struct Reentrant {
    queue: usize,
    drops: Arc<AtomicUsize>,
}
unsafe extern "C" fn reenter(context: usize) {
    let c = unsafe { Box::from_raw(context as *mut Reentrant) };
    let queue = c.queue as *const WorkletsRustBatchQueue;
    unsafe {
        worklets_rust_batch_queue_push(queue, item(42, &c.drops));
        assert_eq!(drain(worklets_rust_batch_queue_take(queue)), vec![42]);
    }
}
#[test]
fn batch_destructor_can_reenter_queue_without_lock_and_keeps_snapshot_boundary() {
    let q = Owner::new();
    let drops = Arc::new(AtomicUsize::new(0));
    let context = Box::into_raw(Box::new(Reentrant {
        queue: q.0 as usize,
        drops: drops.clone(),
    })) as usize;
    unsafe {
        worklets_rust_batch_queue_push(
            q.0,
            WorkletsRustBatchItem {
                context,
                drop: Some(reenter),
            },
        );
        let batch = worklets_rust_batch_queue_take(q.0);
        worklets_rust_batch_release(batch);
    }
    assert_eq!(drops.load(Ordering::SeqCst), 1);
}
#[test]
fn concurrent_push_take_preserves_producer_order_and_all_records() {
    let q = Owner::new();
    let drops = Arc::new(AtomicUsize::new(0));
    let done = AtomicUsize::new(0);
    let mut ids = vec![];
    thread::scope(|scope| {
        for producer in 0..4 {
            let handle = q.0 as usize;
            let drops = drops.clone();
            let done = &done;
            scope.spawn(move || {
                for index in 0..200 {
                    unsafe {
                        worklets_rust_batch_queue_push(
                            handle as *const _,
                            item(producer * 200 + index, &drops),
                        );
                    }
                }
                done.fetch_add(1, Ordering::SeqCst);
            });
        }
        while done.load(Ordering::SeqCst) < 4 {
            ids.extend(unsafe { drain(worklets_rust_batch_queue_take(q.0)) });
            thread::yield_now();
        }
    });
    ids.extend(unsafe { drain(worklets_rust_batch_queue_take(q.0)) });
    for producer in 0..4 {
        assert_eq!(
            ids.iter()
                .copied()
                .filter(|id| id / 200 == producer)
                .collect::<Vec<_>>(),
            (producer * 200..(producer + 1) * 200).collect::<Vec<_>>()
        );
    }
    assert_eq!(drops.load(Ordering::SeqCst), 800);
}

#[test]
fn rust_flag_facade_is_atomic_without_shadow_state() {
    let flag = worklets_rust_flag_new(0);
    let winners = AtomicUsize::new(0);
    thread::scope(|scope| {
        for _ in 0..16 {
            let handle = flag as usize;
            let winners = &winners;
            scope.spawn(move || {
                if unsafe { worklets_rust_flag_exchange(handle as *const _, 1) } == 0 {
                    winners.fetch_add(1, Ordering::SeqCst);
                }
            });
        }
    });
    assert_eq!(winners.load(Ordering::SeqCst), 1);
    unsafe {
        assert_eq!(worklets_rust_flag_load(flag), 1);
        worklets_rust_flag_store(flag, 0);
        assert_eq!(worklets_rust_flag_load(flag), 0);
        worklets_rust_flag_release(flag);
        assert_eq!(worklets_rust_flag_load(std::ptr::null()), -1);
        assert_eq!(worklets_rust_flag_exchange(std::ptr::null(), 1), -1);
        worklets_rust_flag_store(std::ptr::null(), 0);
        worklets_rust_flag_release(std::ptr::null_mut());
    }
}
