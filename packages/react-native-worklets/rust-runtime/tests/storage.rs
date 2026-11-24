use std::ptr;
use std::sync::{
    Arc,
    atomic::{AtomicUsize, Ordering},
};
use worklets_rust_runtime::*;
struct Cookie {
    key: usize,
    drops: Arc<AtomicUsize>,
}
unsafe extern "C" fn drop_cookie(cookie: usize) {
    let entry = unsafe { Box::from_raw(cookie as *mut Cookie) };
    entry.drops.fetch_add(1, Ordering::SeqCst);
}
unsafe extern "C" fn equal(cookie: usize, key: usize) -> i32 {
    (unsafe { &*(cookie as *const Cookie) }.key == key) as i32
}
fn make_cookie(key: usize, drops: &Arc<AtomicUsize>) -> usize {
    Box::into_raw(Box::new(Cookie {
        key,
        drops: drops.clone(),
    })) as usize
}
#[test]
fn snapshots_pin_order_and_cleanup_after_store_release() {
    let drops = Arc::new(AtomicUsize::new(0));
    unsafe {
        let store = worklets_rust_storage_new();
        let a = make_cookie(1, &drops);
        let b = make_cookie(2, &drops);
        assert_eq!(worklets_rust_storage_push(store, a, Some(drop_cookie)), 1);
        let first = worklets_rust_storage_snapshot(store);
        assert_eq!(worklets_rust_storage_push(store, b, Some(drop_cookie)), 1);
        let second = worklets_rust_storage_snapshot(store);
        assert_eq!(worklets_rust_storage_snapshot_len(first), 1);
        assert_eq!(worklets_rust_storage_snapshot_len(second), 2);
        let mut out = 999;
        assert_eq!(
            worklets_rust_storage_find(store, 2, Some(equal), &mut out),
            1
        );
        assert_eq!(out, b);
        assert_eq!(
            worklets_rust_storage_find(store, 3, Some(equal), &mut out),
            0
        );
        assert_eq!(out, b);
        worklets_rust_storage_release(store);
        assert_eq!(drops.load(Ordering::SeqCst), 0);
        assert_eq!(worklets_rust_storage_snapshot_get(second, 0, &mut out), 1);
        assert_eq!(out, a);
        assert_eq!(worklets_rust_storage_snapshot_get(second, 1, &mut out), 1);
        assert_eq!(out, b);
        assert_eq!(worklets_rust_storage_snapshot_get(second, 2, &mut out), -1);
        assert_eq!(out, b);
        worklets_rust_storage_snapshot_release(second);
        assert_eq!(drops.load(Ordering::SeqCst), 1);
        worklets_rust_storage_snapshot_release(first);
        assert_eq!(drops.load(Ordering::SeqCst), 2);
    }
}
#[test]
fn invalid_push_retains_cookie_and_invalid_outputs_unchanged() {
    let drops = Arc::new(AtomicUsize::new(0));
    unsafe {
        let cookie = make_cookie(0, &drops);
        let store = worklets_rust_storage_new();
        assert_eq!(
            worklets_rust_storage_push(ptr::null(), cookie, Some(drop_cookie)),
            -1
        );
        assert_eq!(worklets_rust_storage_push(store, cookie, None), -1);
        assert_eq!(drops.load(Ordering::SeqCst), 0);
        drop_cookie(cookie);
        let mut out = 123;
        assert_eq!(worklets_rust_storage_find(store, 0, None, &mut out), -1);
        assert_eq!(out, 123);
        assert_eq!(
            worklets_rust_storage_find(store, 0, Some(equal), ptr::null_mut()),
            -1
        );
        assert!(worklets_rust_storage_snapshot(ptr::null()).is_null());
        worklets_rust_storage_snapshot_release(ptr::null_mut());
        worklets_rust_storage_release(store);
        worklets_rust_storage_release(ptr::null_mut());
    }
}
#[test]
fn concurrent_append_snapshot_and_lookup() {
    let drops = Arc::new(AtomicUsize::new(0));
    unsafe {
        let store = worklets_rust_storage_new() as usize;
        std::thread::scope(|scope| {
            for producer in 0..4 {
                let drops = drops.clone();
                scope.spawn(move || {
                    let store = store as *const WorkletsRustStorage;
                    for n in 0..100 {
                        let key = producer * 100 + n;
                        let cookie = make_cookie(key, &drops);
                        assert_eq!(
                            worklets_rust_storage_push(store, cookie, Some(drop_cookie)),
                            1
                        );
                        let mut found = 0;
                        assert_eq!(
                            worklets_rust_storage_find(store, key, Some(equal), &mut found),
                            1
                        );
                        assert_eq!(cookie, found);
                        let snap = worklets_rust_storage_snapshot(store);
                        assert!(worklets_rust_storage_snapshot_len(snap) > 0);
                        worklets_rust_storage_snapshot_release(snap);
                    }
                });
            }
        });
        worklets_rust_storage_release(store as *mut WorkletsRustStorage);
        assert_eq!(drops.load(Ordering::SeqCst), 400);
    }
}
#[test]
fn last_snapshot_drop_can_reenter_store_outside_lock() {
    struct Reenter {
        store: usize,
        calls: Arc<AtomicUsize>,
    }
    unsafe extern "C" fn drop_reenter(cookie: usize) {
        let cookie = unsafe { Box::from_raw(cookie as *mut Reenter) };
        let snapshot =
            unsafe { worklets_rust_storage_snapshot(cookie.store as *const WorkletsRustStorage) };
        unsafe { worklets_rust_storage_snapshot_release(snapshot) };
        cookie.calls.fetch_add(1, Ordering::SeqCst);
    }
    unsafe {
        let target = worklets_rust_storage_new();
        let source = worklets_rust_storage_new();
        let calls = Arc::new(AtomicUsize::new(0));
        let cookie = Box::into_raw(Box::new(Reenter {
            store: target as usize,
            calls: calls.clone(),
        })) as usize;
        assert_eq!(
            worklets_rust_storage_push(source, cookie, Some(drop_reenter)),
            1
        );
        let snap = worklets_rust_storage_snapshot(source);
        worklets_rust_storage_release(source);
        assert_eq!(calls.load(Ordering::SeqCst), 0);
        worklets_rust_storage_snapshot_release(snap);
        assert_eq!(calls.load(Ordering::SeqCst), 1);
        worklets_rust_storage_release(target);
    }
}
