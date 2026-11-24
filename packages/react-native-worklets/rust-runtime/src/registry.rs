//! Runtime lifecycle metadata only. Foreign cookies never contain Rust-visible JSI.
use std::collections::BTreeMap;
use std::sync::atomic::{AtomicU64, Ordering};
use std::sync::{RwLock, RwLockReadGuard};

#[repr(C)]
pub struct WorkletsRustWeakRuntime {
    pub context: usize,
    pub drop: unsafe extern "C" fn(usize),
}
impl Drop for WorkletsRustWeakRuntime {
    fn drop(&mut self) {
        unsafe { (self.drop)(self.context) };
    }
}

struct ModuleUpdate {
    code: Vec<u8>,
    source: Vec<u8>,
}

pub struct WorkletsRustRegistryUpdates<'a> {
    updates: RwLockReadGuard<'a, Vec<ModuleUpdate>>,
}

pub struct WorkletsRustRegistry {
    next_id: AtomicU64,
    updates: RwLock<Vec<ModuleUpdate>>,
    // None is live but not ready; Some owns only a foreign weak reference.
    entries: RwLock<BTreeMap<u64, Option<WorkletsRustWeakRuntime>>>,
}
pub struct WorkletsRustRegistryRead<'a> {
    entries: RwLockReadGuard<'a, BTreeMap<u64, Option<WorkletsRustWeakRuntime>>>,
}

#[unsafe(no_mangle)]
pub extern "C" fn worklets_rust_registry_new(first_id: u64) -> *mut WorkletsRustRegistry {
    Box::into_raw(Box::new(WorkletsRustRegistry {
        next_id: AtomicU64::new(first_id),
        updates: RwLock::new(Vec::new()),
        entries: RwLock::new(BTreeMap::new()),
    }))
}

/// # Safety
/// Every pointer must be live. Release requires exclusive ownership and no guards.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_registry_release(registry: *mut WorkletsRustRegistry) {
    if !registry.is_null() {
        drop(unsafe { Box::from_raw(registry) });
    }
}
/// # Safety
/// `registry` must remain live for this call.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_registry_next_id(
    registry: *const WorkletsRustRegistry,
) -> u64 {
    unsafe { &*registry }
        .next_id
        .fetch_add(1, Ordering::Relaxed)
}
/// # Safety
/// `registry` must remain live for this call. No read guard on this thread.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_registry_created(
    registry: *const WorkletsRustRegistry,
    id: u64,
) {
    unsafe { &*registry }
        .entries
        .write()
        .unwrap()
        .entry(id)
        .or_insert(None);
}
/// # Safety
/// Live registry; no read guard on this thread. Consumes `weak` in all cases.
/// Drop callbacks must not unwind and may reenter the registry.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_registry_ready(
    registry: *const WorkletsRustRegistry,
    id: u64,
    weak: WorkletsRustWeakRuntime,
) -> bool {
    let mut replacement = Some(weak);
    let found = {
        let mut entries = unsafe { &*registry }.entries.write().unwrap();
        if let Some(entry) = entries.get_mut(&id) {
            std::mem::swap(entry, &mut replacement);
            true
        } else {
            false
        }
    };
    drop(replacement); // Never run foreign destructors while holding the writer lock.
    found
}
/// # Safety
/// Live registry; no read guard on this thread.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_registry_destroyed(
    registry: *const WorkletsRustRegistry,
    id: u64,
) {
    let removed = unsafe { &*registry }.entries.write().unwrap().remove(&id);
    drop(removed);
}
/// # Safety
/// Registry must outlive the returned guard, which must be released on this thread.
/// Guard callbacks must not acquire a registry writer or recursively read-lock it.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_registry_read<'a>(
    registry: *const WorkletsRustRegistry,
) -> *mut WorkletsRustRegistryRead<'a> {
    let registry = unsafe { &*registry };
    Box::into_raw(Box::new(WorkletsRustRegistryRead {
        entries: registry.entries.read().unwrap(),
    }))
}
/// # Safety
/// Live, same-thread, uniquely owned read guard.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_registry_read_release(
    read: *mut WorkletsRustRegistryRead<'_>,
) {
    drop(unsafe { Box::from_raw(read) });
}
/// # Safety
/// `read` must be a live guard on this thread.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_registry_contains(
    read: *const WorkletsRustRegistryRead<'_>,
    id: u64,
) -> bool {
    unsafe { &*read }.entries.contains_key(&id)
}
/// # Safety
/// Live guard. Callback must not unwind, release strong runtime owners, or reenter
/// registry locking. It may only promote a foreign weak cookie into caller storage.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_registry_visit(
    read: *const WorkletsRustRegistryRead<'_>,
    all: bool,
    id: u64,
    context: usize,
    visit: unsafe extern "C" fn(usize, u64, usize),
) {
    let entries = &unsafe { &*read }.entries;
    if all {
        for (&id, weak) in entries.iter() {
            if let Some(weak) = weak {
                unsafe { visit(context, id, weak.context) };
            }
        }
    } else if let Some(Some(weak)) = entries.get(&id) {
        unsafe { visit(context, id, weak.context) };
    }
}

/// # Safety
/// Live registry; input ranges must be readable (non-null even when empty).
/// Caller serializes append and replay with its runtime-ready mutex. No update
/// read guard on this thread. Bytes are copied, never interpreted as UTF-8.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_registry_append_update(
    registry: *const WorkletsRustRegistry,
    code: *const u8,
    code_len: usize,
    source: *const u8,
    source_len: usize,
) {
    let update = ModuleUpdate {
        code: unsafe { std::slice::from_raw_parts(code, code_len) }.to_vec(),
        source: unsafe { std::slice::from_raw_parts(source, source_len) }.to_vec(),
    };
    unsafe { &*registry }.updates.write().unwrap().push(update);
}
/// # Safety
/// Registry outlives same-thread view. This independent lock does not block
/// runtime removal or JSI-handle destruction. No recursive update locking.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_registry_updates<'a>(
    registry: *const WorkletsRustRegistry,
) -> *mut WorkletsRustRegistryUpdates<'a> {
    Box::into_raw(Box::new(WorkletsRustRegistryUpdates {
        updates: unsafe { &*registry }.updates.read().unwrap(),
    }))
}
/// # Safety
/// Exclusive live same-thread view, exactly once.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_registry_updates_release(
    updates: *mut WorkletsRustRegistryUpdates<'_>,
) {
    drop(unsafe { Box::from_raw(updates) });
}
/// # Safety
/// Live view on this thread.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_registry_updates_len(
    updates: *const WorkletsRustRegistryUpdates<'_>,
) -> usize {
    unsafe { &*updates }.updates.len()
}
/// # Safety
/// Live view; index < len; len output writable. Returned immutable bytes live
/// until view release, including during foreign module evaluation.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_registry_update_bytes(
    updates: *const WorkletsRustRegistryUpdates<'_>,
    index: usize,
    source: bool,
    len: *mut usize,
) -> *const u8 {
    let update = &unsafe { &*updates }.updates[index];
    let bytes = if source { &update.source } else { &update.code };
    unsafe { *len = bytes.len() };
    bytes.as_ptr()
}
