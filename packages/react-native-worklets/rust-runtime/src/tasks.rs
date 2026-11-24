//! Runtime-local task policy. Callers serialize every access using the owning runtime lock.
#[derive(Default)]
pub struct WorkletsRustTasks {
    running: bool,
    checkpoint_requested: bool,
    id: u64,
}

#[unsafe(no_mangle)]
pub extern "C" fn worklets_rust_tasks_new() -> *mut WorkletsRustTasks {
    Box::into_raw(Box::new(WorkletsRustTasks::default()))
}
/// # Safety
/// Exclusive owned handle with no outstanding calls.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_tasks_release(p: *mut WorkletsRustTasks) {
    if !p.is_null() {
        drop(unsafe { Box::from_raw(p) });
    }
}
/// Begins an invocation, returning whether it is the root. Nested requests coalesce.
/// # Safety
/// Live handle under exclusive runtime access; no overlapping borrowed references.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_tasks_begin(
    p: *mut WorkletsRustTasks,
    request_checkpoint: bool,
) -> bool {
    let p = unsafe { &mut *p };
    let root = !p.running;
    p.running = true;
    if root {
        p.id = p.id.wrapping_add(1);
    }
    p.checkpoint_requested |= request_checkpoint;
    root
}
/// Event-loop root dispatch always starts a new task, preserving existing semantics.
/// # Safety
/// Same exclusive runtime access as begin.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_tasks_begin_event(p: *mut WorkletsRustTasks) {
    let p = unsafe { &mut *p };
    p.running = true;
    p.id = p.id.wrapping_add(1);
}
/// # Safety
/// Live handle under runtime access.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_tasks_checkpoint(p: *const WorkletsRustTasks) -> bool {
    unsafe { &*p }.checkpoint_requested
}
/// Completes root invocation after draining, or clears pending work after an error.
/// # Safety
/// Live handle under exclusive runtime access; only root caller finishes.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_tasks_finish(p: *mut WorkletsRustTasks) {
    let p = unsafe { &mut *p };
    p.running = false;
    p.checkpoint_requested = false;
}
/// # Safety
/// Live handle under runtime access.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_tasks_id(p: *const WorkletsRustTasks) -> u64 {
    unsafe { &*p }.id
}
