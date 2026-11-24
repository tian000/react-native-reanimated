use std::sync::atomic::{AtomicUsize, Ordering};
use std::sync::{Arc, mpsc};
use std::thread;
use std::time::Duration;
use worklets_rust_runtime::*;

struct Owner(*mut WorkletsRustTimers);
impl Owner {
    fn new() -> Self {
        Self(worklets_rust_timers_new())
    }
}
impl Drop for Owner {
    fn drop(&mut self) {
        unsafe {
            worklets_rust_timers_stop(self.0);
            worklets_rust_timers_release(self.0);
        }
    }
}
struct Cookie {
    id: usize,
    drops: Arc<AtomicUsize>,
}
unsafe extern "C" fn destroy(context: usize) {
    let cookie = unsafe { Box::from_raw(context as *mut Cookie) };
    cookie.drops.fetch_add(1, Ordering::SeqCst);
}
fn timer(id: usize, drops: &Arc<AtomicUsize>) -> WorkletsRustTimer {
    WorkletsRustTimer {
        context: Box::into_raw(Box::new(Cookie {
            id,
            drops: drops.clone(),
        })) as usize,
        drop: Some(destroy),
    }
}
unsafe fn drain(batch: *mut WorkletsRustTimerBatch) -> Vec<usize> {
    assert!(!batch.is_null());
    let mut ids = vec![];
    let mut out = WorkletsRustTimer {
        context: 0,
        drop: None,
    };
    while unsafe { worklets_rust_timer_batch_pop(batch, &mut out) } == 1 {
        ids.push(unsafe { (*(out.context as *const Cookie)).id });
        unsafe { (out.drop.unwrap())(out.context) };
    }
    unsafe { worklets_rust_timer_batch_release(batch) };
    ids
}
#[test]
fn ordered_fifo_ties_and_extracted_batch_survives_stop() {
    let q = Owner::new();
    let drops = Arc::new(AtomicUsize::new(0));
    unsafe {
        assert_eq!(worklets_rust_timers_running(q.0), 1);
        for (id, at) in [(0, 0), (1, -1), (2, 0), (3, i64::MIN)] {
            assert_eq!(worklets_rust_timers_push_at(q.0, timer(id, &drops), at), 1);
        }
        let batch = worklets_rust_timers_wait(q.0);
        assert_eq!(worklets_rust_timers_stop(q.0), 0);
        assert_eq!(worklets_rust_timers_running(q.0), 0);
        assert_eq!(drain(batch), vec![3, 1, 0, 2]);
        assert!(worklets_rust_timers_wait(q.0).is_null());
    }
    assert_eq!(drops.load(Ordering::SeqCst), 4);
}
#[test]
fn empty_wait_wakes_for_push_and_future_wait_wakes_for_earlier_timer() {
    for initially_future in [false, true] {
        let q = Owner::new();
        let drops = Arc::new(AtomicUsize::new(0));
        if initially_future {
            unsafe {
                worklets_rust_timers_push_at(q.0, timer(9, &drops), i64::MAX);
            }
        }
        thread::scope(|scope| {
            let handle = q.0 as usize;
            let (started_tx, started_rx) = mpsc::channel();
            let (done_tx, done_rx) = mpsc::channel();
            scope.spawn(move || {
                started_tx.send(()).unwrap();
                let batch = unsafe { worklets_rust_timers_wait(handle as *const _) };
                done_tx.send(unsafe { drain(batch) }).unwrap();
            });
            started_rx.recv().unwrap();
            assert!(done_rx.recv_timeout(Duration::from_millis(30)).is_err());
            unsafe {
                assert_eq!(worklets_rust_timers_push(q.0, timer(1, &drops), -1), 1);
            }
            assert_eq!(
                done_rx.recv_timeout(Duration::from_secs(3)).unwrap(),
                vec![1]
            );
        });
        unsafe {
            worklets_rust_timers_stop(q.0);
        }
        assert_eq!(
            drops.load(Ordering::SeqCst),
            if initially_future { 2 } else { 1 }
        );
    }
}
#[test]
fn stop_wakes_all_waiters_and_rejects_exactly_once() {
    let q = Owner::new();
    let drops = Arc::new(AtomicUsize::new(0));
    thread::scope(|scope| {
        let (tx, rx) = mpsc::channel();
        let (started_tx, started_rx) = mpsc::channel();
        for _ in 0..4 {
            let tx = tx.clone();
            let started_tx = started_tx.clone();
            let handle = q.0 as usize;
            scope.spawn(move || {
                started_tx.send(()).unwrap();
                assert!(unsafe { worklets_rust_timers_wait(handle as *const _) }.is_null());
                tx.send(()).unwrap();
            });
        }
        for _ in 0..4 {
            started_rx.recv_timeout(Duration::from_secs(3)).unwrap();
        }
        assert!(rx.recv_timeout(Duration::from_millis(30)).is_err());
        unsafe {
            assert_eq!(worklets_rust_timers_stop(q.0), 0);
        }
        for _ in 0..4 {
            rx.recv_timeout(Duration::from_secs(3)).unwrap();
        }
    });
    unsafe {
        assert_eq!(worklets_rust_timers_push(q.0, timer(0, &drops), 0), 0);
    }
    assert_eq!(drops.load(Ordering::SeqCst), 1);
}
#[test]
fn delay_overflow_saturates_and_negative_extreme_is_immediately_due() {
    let q = Owner::new();
    let drops = Arc::new(AtomicUsize::new(0));
    unsafe {
        assert_eq!(
            worklets_rust_timers_push(q.0, timer(0, &drops), i64::MAX),
            1
        );
        assert_eq!(
            worklets_rust_timers_push(q.0, timer(1, &drops), i64::MIN),
            1
        );
        assert_eq!(drain(worklets_rust_timers_wait(q.0)), vec![1]);
        assert_eq!(worklets_rust_timers_stop(q.0), 1);
    }
    assert_eq!(drops.load(Ordering::SeqCst), 2);
}
#[test]
fn unconsumed_batch_and_final_release_drop_once() {
    let q = worklets_rust_timers_new();
    let drops = Arc::new(AtomicUsize::new(0));
    unsafe {
        worklets_rust_timers_push_at(q, timer(0, &drops), 0);
        worklets_rust_timers_push_at(q, timer(1, &drops), i64::MAX);
        let batch = worklets_rust_timers_wait(q);
        worklets_rust_timers_release(q);
        assert_eq!(drops.load(Ordering::SeqCst), 1);
        worklets_rust_timer_batch_release(batch);
    }
    assert_eq!(drops.load(Ordering::SeqCst), 2);
}
#[test]
fn invalid_arguments_retain_malformed_but_consume_valid_timer() {
    let drops = Arc::new(AtomicUsize::new(0));
    unsafe {
        assert_eq!(
            worklets_rust_timers_push(std::ptr::null(), timer(0, &drops), 0),
            -1
        );
        let mut invalid = timer(1, &drops);
        invalid.drop = None;
        assert_eq!(worklets_rust_timers_push(std::ptr::null(), invalid, 0), -1);
        assert_eq!(drops.load(Ordering::SeqCst), 1);
        destroy(invalid.context);
        let mut out = WorkletsRustTimer {
            context: 123,
            drop: None,
        };
        assert_eq!(
            worklets_rust_timer_batch_pop(std::ptr::null_mut(), &mut out),
            -1
        );
        assert_eq!(out.context, 123);
    }
}
struct Reentrant {
    handle: usize,
    drops: Arc<AtomicUsize>,
}
unsafe extern "C" fn reenter(context: usize) {
    let c = unsafe { Box::from_raw(context as *mut Reentrant) };
    let q = c.handle as *const WorkletsRustTimers;
    unsafe {
        assert_eq!(worklets_rust_timers_stop(q), 0);
        assert_eq!(worklets_rust_timers_push(q, timer(1, &c.drops), 0), 0);
    }
}
#[test]
fn cancellation_destructors_reenter_without_lock() {
    let q = Owner::new();
    let drops = Arc::new(AtomicUsize::new(0));
    let context = Box::into_raw(Box::new(Reentrant {
        handle: q.0 as usize,
        drops: drops.clone(),
    })) as usize;
    unsafe {
        worklets_rust_timers_push_at(
            q.0,
            WorkletsRustTimer {
                context,
                drop: Some(reenter),
            },
            i64::MAX,
        );
        assert_eq!(worklets_rust_timers_stop(q.0), 1);
    }
    assert_eq!(drops.load(Ordering::SeqCst), 1);
}
#[test]
fn positive_delay_does_not_fire_early() {
    let q = Owner::new();
    let drops = Arc::new(AtomicUsize::new(0));
    let before = std::time::SystemTime::now();
    unsafe {
        worklets_rust_timers_push(q.0, timer(0, &drops), 80);
        assert_eq!(drain(worklets_rust_timers_wait(q.0)), vec![0]);
    }
    assert!(before.elapsed().unwrap() >= Duration::from_millis(79));
}

#[test]
fn push_wait_stop_race_drops_every_transferred_record_once() {
    let q = Owner::new();
    let drops = Arc::new(AtomicUsize::new(0));
    let barrier = Arc::new(std::sync::Barrier::new(6));
    thread::scope(|scope| {
        for producer in 0..4 {
            let handle = q.0 as usize;
            let drops = drops.clone();
            let barrier = barrier.clone();
            scope.spawn(move || {
                barrier.wait();
                for i in 0..200 {
                    let status = unsafe {
                        worklets_rust_timers_push(
                            handle as *const _,
                            timer(producer * 200 + i, &drops),
                            -1,
                        )
                    };
                    assert!(status == 0 || status == 1);
                }
            });
        }
        let handle = q.0 as usize;
        let ready = barrier.clone();
        scope.spawn(move || {
            ready.wait();
            loop {
                let batch = unsafe { worklets_rust_timers_wait(handle as *const _) };
                if batch.is_null() {
                    break;
                }
                unsafe {
                    drain(batch);
                }
            }
        });
        barrier.wait();
        unsafe {
            worklets_rust_timers_stop(q.0);
        }
    });
    assert_eq!(drops.load(Ordering::SeqCst), 800);
}
