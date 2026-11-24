//! Snapshot callback batches and frame-request coalescing, without engine data.
use std::collections::VecDeque;
use std::sync::Mutex;
use std::sync::atomic::{AtomicBool, Ordering};

#[repr(C)]
#[derive(Clone, Copy)]
pub struct WorkletsRustBatchItem {
    pub context: usize,
    pub drop: Option<unsafe extern "C" fn(usize)>,
}
struct OwnedItem(WorkletsRustBatchItem);
impl OwnedItem {
    fn into_raw(self) -> WorkletsRustBatchItem {
        let raw = self.0;
        std::mem::forget(self);
        raw
    }
}
impl Drop for OwnedItem {
    fn drop(&mut self) {
        // SAFETY: validated callback with exclusive transferred ownership. Its
        // caller guarantees non-unwinding destruction is legal on this thread.
        unsafe { (self.0.drop.unwrap())(self.0.context) };
    }
}
pub struct WorkletsRustBatchQueue {
    pending: Mutex<VecDeque<OwnedItem>>,
    requested: AtomicBool,
}
pub struct WorkletsRustBatch {
    pending: VecDeque<OwnedItem>,
}
#[unsafe(no_mangle)]
pub extern "C" fn worklets_rust_batch_queue_new() -> *mut WorkletsRustBatchQueue {
    Box::into_raw(Box::new(WorkletsRustBatchQueue {
        pending: Mutex::new(VecDeque::new()),
        requested: AtomicBool::new(false),
    }))
}
/// # Safety
/// Owned handle, no outstanding calls or callback reentry through this handle.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_batch_queue_release(queue: *mut WorkletsRustBatchQueue) {
    if !queue.is_null() {
        drop(unsafe { Box::from_raw(queue) });
    }
}
/// # Safety
/// Handle live for entire call/callbacks; item exclusively transferred, drop
/// legal on current thread and must not unwind. See C header.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_batch_queue_push(
    queue: *const WorkletsRustBatchQueue,
    item: WorkletsRustBatchItem,
) -> i32 {
    if item.drop.is_none() {
        return -1;
    }
    let item = OwnedItem(item);
    let Some(queue) = (unsafe { queue.as_ref() }) else {
        return -1;
    };
    queue
        .pending
        .lock()
        .unwrap_or_else(|e| e.into_inner())
        .push_back(item);
    1
}
/// # Safety
/// Live handle throughout call. Return value exclusively owned by caller.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_batch_queue_take(
    queue: *const WorkletsRustBatchQueue,
) -> *mut WorkletsRustBatch {
    let Some(queue) = (unsafe { queue.as_ref() }) else {
        return std::ptr::null_mut();
    };
    let pending = {
        let mut pending = queue.pending.lock().unwrap_or_else(|e| e.into_inner());
        std::mem::take(&mut *pending)
    };
    Box::into_raw(Box::new(WorkletsRustBatch { pending }))
}
/// # Safety
/// Live handle throughout call.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_batch_queue_request(
    queue: *const WorkletsRustBatchQueue,
) -> i32 {
    let Some(queue) = (unsafe { queue.as_ref() }) else {
        return -1;
    };
    i32::from(!queue.requested.swap(true, Ordering::SeqCst))
}
/// # Safety
/// Live handle throughout call.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_batch_queue_reset_request(
    queue: *const WorkletsRustBatchQueue,
) {
    if let Some(queue) = unsafe { queue.as_ref() } {
        queue.requested.store(false, Ordering::SeqCst);
    }
}
/// # Safety
/// Exclusive live batch borrow; aligned/disjoint writable output. See header.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_batch_pop(
    batch: *mut WorkletsRustBatch,
    out: *mut WorkletsRustBatchItem,
) -> i32 {
    if out.is_null() {
        return -1;
    }
    let Some(batch) = (unsafe { batch.as_mut() }) else {
        return -1;
    };
    let Some(item) = batch.pending.pop_front() else {
        return 0;
    };
    unsafe { out.write(item.into_raw()) };
    1
}
/// # Safety
/// Owned batch, no active borrows or reentrant access through released handle.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_batch_release(batch: *mut WorkletsRustBatch) {
    if !batch.is_null() {
        drop(unsafe { Box::from_raw(batch) });
    }
}

/// Opaque gate storage for C++ scheduling facades. No C++ shadow bool exists.
pub struct WorkletsRustFlag(AtomicBool);
#[unsafe(no_mangle)]
pub extern "C" fn worklets_rust_flag_new(initial: i32) -> *mut WorkletsRustFlag {
    Box::into_raw(Box::new(WorkletsRustFlag(AtomicBool::new(initial != 0))))
}
/// # Safety
/// Owned handle released once with no outstanding calls.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_flag_release(flag: *mut WorkletsRustFlag) {
    if !flag.is_null() {
        drop(unsafe { Box::from_raw(flag) });
    }
}
/// # Safety
/// Non-null flag must be live throughout the call. Null returns -1.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_flag_load(flag: *const WorkletsRustFlag) -> i32 {
    unsafe { flag.as_ref() }.map_or(-1, |f| i32::from(f.0.load(Ordering::SeqCst)))
}
/// # Safety
/// Non-null flag must be live throughout the call. Null is ignored.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_flag_store(flag: *const WorkletsRustFlag, value: i32) {
    if let Some(f) = unsafe { flag.as_ref() } {
        f.0.store(value != 0, Ordering::SeqCst);
    }
}
/// # Safety
/// Non-null flag must be live throughout the call. Null returns -1.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_flag_exchange(
    flag: *const WorkletsRustFlag,
    value: i32,
) -> i32 {
    unsafe { flag.as_ref() }.map_or(-1, |f| i32::from(f.0.swap(value != 0, Ordering::SeqCst)))
}
