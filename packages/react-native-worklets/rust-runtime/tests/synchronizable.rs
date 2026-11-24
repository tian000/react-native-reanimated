use std::sync::atomic::{AtomicUsize, Ordering};
use std::sync::{Arc, mpsc};
use std::time::Duration;
use worklets_rust_runtime::*;

#[test]
fn fixed_values_preserve_bits_and_reject_type_changes() {
    unsafe {
        for bits in [0, 1 << 63, f64::INFINITY.to_bits(), 0x7ff8000000000042] {
            let p = worklets_rust_fixed_new(0, bits);
            assert_eq!(worklets_rust_fixed_store(p, 1, 1), 0);
            let (mut kind, mut result) = (9, 0);
            assert_eq!(worklets_rust_fixed_load(p, &mut kind, &mut result), 0);
            assert_eq!((kind, result), (0, bits));
            worklets_rust_fixed_release(p);
        }
        let p = worklets_rust_fixed_new(1, 0);
        assert_eq!(worklets_rust_fixed_store(p, 1, 1), 1);
        assert_eq!(worklets_rust_fixed_store(p, 1, 2), -1);
        worklets_rust_fixed_release(p);
    }
}

#[test]
fn readers_overlap_but_exclude_writers() {
    unsafe {
        let p = worklets_rust_access_new();
        worklets_rust_access_enter(p, 0);
        let address = p as usize;
        let (tx, rx) = mpsc::channel();
        let worker = std::thread::spawn(move || {
            let p = address as *const WorkletsRustAccess;
            worklets_rust_access_enter(p, 0);
            tx.send(0).unwrap();
            worklets_rust_access_leave(p, 0);
            tx.send(1).unwrap();
            worklets_rust_access_enter(p, 2);
            tx.send(2).unwrap();
            worklets_rust_access_leave(p, 2);
        });
        assert_eq!(rx.recv_timeout(Duration::from_secs(2)).unwrap(), 0);
        assert_eq!(rx.recv_timeout(Duration::from_secs(2)).unwrap(), 1);
        assert!(rx.recv_timeout(Duration::from_millis(30)).is_err());
        worklets_rust_access_leave(p, 0);
        assert_eq!(rx.recv_timeout(Duration::from_secs(2)).unwrap(), 2);
        worker.join().unwrap();
        worklets_rust_access_release(p);
    }
}

#[test]
fn imperative_owner_can_operate_and_wrong_thread_cannot_unlock() {
    unsafe {
        let p = worklets_rust_access_new();
        worklets_rust_access_enter(p, 3);
        worklets_rust_access_enter(p, 3); // Existing lock is idempotent, not counted.
        worklets_rust_access_enter(p, 2);
        worklets_rust_access_leave(p, 2);
        let address = p as usize;
        let (tx, rx) = mpsc::channel();
        let worker = std::thread::spawn(move || {
            let p = address as *const WorkletsRustAccess;
            worklets_rust_access_leave(p, 3);
            tx.send(0).unwrap();
            worklets_rust_access_enter(p, 0);
            tx.send(1).unwrap();
            worklets_rust_access_leave(p, 0);
        });
        assert_eq!(rx.recv_timeout(Duration::from_secs(2)).unwrap(), 0);
        assert!(rx.recv_timeout(Duration::from_millis(30)).is_err());
        worklets_rust_access_leave(p, 3);
        assert_eq!(rx.recv_timeout(Duration::from_secs(2)).unwrap(), 1);
        worker.join().unwrap();
        worklets_rust_access_release(p);
    }
}

struct Value {
    number: usize,
    drops: Arc<AtomicUsize>,
}
impl Drop for Value {
    fn drop(&mut self) {
        self.drops.fetch_add(1, Ordering::SeqCst);
    }
}
extern "C" fn retain(cookie: usize, output: usize) {
    unsafe {
        (output as *mut Arc<Value>).write((&*(cookie as *const Arc<Value>)).clone());
    }
}
extern "C" fn release(cookie: usize) {
    unsafe {
        drop(Box::from_raw(cookie as *mut Arc<Value>));
    }
}
fn cookie(number: usize, drops: &Arc<AtomicUsize>) -> usize {
    Box::into_raw(Box::new(Arc::new(Value {
        number,
        drops: drops.clone(),
    }))) as usize
}

#[test]
fn dynamic_load_owns_snapshot_across_replacement_and_final_release() {
    let drops = Arc::new(AtomicUsize::new(0));
    unsafe {
        let p = worklets_rust_dynamic_new(cookie(1, &drops), Some(retain), Some(release));
        let mut storage = std::mem::MaybeUninit::<Arc<Value>>::uninit();
        assert_eq!(
            worklets_rust_dynamic_load(p, storage.as_mut_ptr() as usize),
            0
        );
        assert_eq!(worklets_rust_dynamic_store(p, cookie(2, &drops)), 0);
        let held = storage.assume_init();
        assert_eq!(held.number, 1);
        assert_eq!(drops.load(Ordering::SeqCst), 0);
        worklets_rust_dynamic_release(p);
        assert_eq!(drops.load(Ordering::SeqCst), 1);
        drop(held);
        assert_eq!(drops.load(Ordering::SeqCst), 2);
    }
}

#[test]
fn dynamic_concurrent_readers_and_writer_release_every_value_once() {
    let drops = Arc::new(AtomicUsize::new(0));
    unsafe {
        let p = worklets_rust_dynamic_new(cookie(0, &drops), Some(retain), Some(release));
        let address = p as usize;
        let readers: Vec<_> = (0..4)
            .map(|_| {
                std::thread::spawn(move || {
                    for _ in 0..1000 {
                        let mut storage = std::mem::MaybeUninit::<Arc<Value>>::uninit();
                        assert_eq!(
                            worklets_rust_dynamic_load(
                                address as *const WorkletsRustDynamic,
                                storage.as_mut_ptr() as usize
                            ),
                            0
                        );
                        let held = storage.assume_init();
                        assert!(held.number <= 1000);
                        drop(held);
                    }
                })
            })
            .collect();
        for n in 1..=1000 {
            worklets_rust_dynamic_store(p, cookie(n, &drops));
        }
        for reader in readers {
            reader.join().unwrap();
        }
        worklets_rust_dynamic_release(p);
    }
    assert_eq!(drops.load(Ordering::SeqCst), 1001);
}
