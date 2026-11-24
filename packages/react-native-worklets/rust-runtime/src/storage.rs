//! Append-only foreign ownership. Snapshots pin entries; callbacks never see
//! Rust engine values. Foreign cleanup is always outside storage locks.
use std::{
    ptr,
    sync::{Arc, Mutex},
};
struct Entry {
    cookie: usize,
    drop: unsafe extern "C" fn(usize),
}
impl Drop for Entry {
    fn drop(&mut self) {
        unsafe { (self.drop)(self.cookie) };
    }
}
pub struct WorkletsRustStorage {
    entries: Mutex<Vec<Arc<Entry>>>,
}
pub struct WorkletsRustStorageSnapshot {
    entries: Vec<Arc<Entry>>,
}
#[unsafe(no_mangle)]
pub extern "C" fn worklets_rust_storage_new() -> *mut WorkletsRustStorage {
    Box::into_raw(Box::new(WorkletsRustStorage {
        entries: Mutex::new(Vec::new()),
    }))
}
/// # Safety
/// Non-null storage must be uniquely owned, live, with no outstanding calls.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_storage_release(storage: *mut WorkletsRustStorage) {
    if !storage.is_null() {
        drop(unsafe { Box::from_raw(storage) });
    }
}
/// # Safety
/// Non-null storage must be live; drop callback must not unwind and owns cookie
/// only after acceptance. Caller must satisfy engine affinity contracts.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_storage_push(
    storage: *const WorkletsRustStorage,
    cookie: usize,
    drop: Option<unsafe extern "C" fn(usize)>,
) -> i32 {
    let (Some(storage), Some(drop)) = ((unsafe { storage.as_ref() }), drop) else {
        return -1;
    };
    storage
        .entries
        .lock()
        .unwrap()
        .push(Arc::new(Entry { cookie, drop }));
    1
}
/// # Safety
/// Live storage, writable out. Equal must not reenter, unwind or touch engine.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_storage_find(
    storage: *const WorkletsRustStorage,
    query: usize,
    equal: Option<unsafe extern "C" fn(usize, usize) -> i32>,
    out: *mut usize,
) -> i32 {
    let (Some(storage), Some(equal)) = ((unsafe { storage.as_ref() }), equal) else {
        return -1;
    };
    if out.is_null() {
        return -1;
    }
    let entries = storage.entries.lock().unwrap();
    for entry in entries.iter() {
        if unsafe { equal(entry.cookie, query) } != 0 {
            unsafe {
                out.write(entry.cookie);
            }
            return 1;
        }
    }
    0
}
/// # Safety
/// Non-null storage must be live throughout the call.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_storage_snapshot(
    storage: *const WorkletsRustStorage,
) -> *mut WorkletsRustStorageSnapshot {
    let Some(storage) = (unsafe { storage.as_ref() }) else {
        return ptr::null_mut();
    };
    let entries = storage.entries.lock().unwrap().clone();
    Box::into_raw(Box::new(WorkletsRustStorageSnapshot { entries }))
}
/// # Safety
/// Non-null snapshot must be live throughout call.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_storage_snapshot_len(
    snapshot: *const WorkletsRustStorageSnapshot,
) -> usize {
    unsafe { snapshot.as_ref() }.map_or(0, |s| s.entries.len())
}
/// # Safety
/// Live snapshot and writable out; borrow remains live until snapshot release.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_storage_snapshot_get(
    snapshot: *const WorkletsRustStorageSnapshot,
    index: usize,
    out: *mut usize,
) -> i32 {
    let Some(snapshot) = (unsafe { snapshot.as_ref() }) else {
        return -1;
    };
    if out.is_null() {
        return -1;
    }
    let Some(entry) = snapshot.entries.get(index) else {
        return -1;
    };
    unsafe {
        out.write(entry.cookie);
    }
    1
}
/// # Safety
/// Non-null snapshot must be one uniquely owned live snapshot handle.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_storage_snapshot_release(
    snapshot: *mut WorkletsRustStorageSnapshot,
) {
    if !snapshot.is_null() {
        drop(unsafe { Box::from_raw(snapshot) });
    }
}
