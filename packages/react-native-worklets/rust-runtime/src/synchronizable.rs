//! Synchronizable access policy and payload storage. No engine handles are inspected.
use std::ptr;
use std::sync::atomic::{AtomicU64, Ordering};
use std::sync::{Arc, Condvar, Mutex};
use std::thread::{self, ThreadId};

#[derive(Default)]
struct Access {
    readers: usize,
    dirty_writers: usize,
    writer: bool,
    owner: Option<ThreadId>,
}

#[derive(Default)]
pub struct WorkletsRustAccess {
    state: Mutex<Access>,
    changed: Condvar,
}

#[unsafe(no_mangle)]
pub extern "C" fn worklets_rust_access_new() -> *mut WorkletsRustAccess {
    Box::into_raw(Box::new(WorkletsRustAccess::default()))
}

/// # Safety
/// Non-null handle must be exclusively owned, with no outstanding operations or waiters.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_access_release(p: *mut WorkletsRustAccess) {
    if !p.is_null() {
        drop(unsafe { Box::from_raw(p) });
    }
}

/// Modes: 0 blocking reader, 1 dirty writer, 2 blocking writer, 3 imperative lock.
/// Imperative locking is idempotent for its owner, matching the existing API.
/// # Safety
/// Handle must remain live through all matched enter/leave operations.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_access_enter(
    p: *const WorkletsRustAccess,
    mode: u32,
) -> i32 {
    let Some(p) = (unsafe { p.as_ref() }) else {
        return -1;
    };
    if mode > 3 {
        return -1;
    }
    let me = thread::current().id();
    let mut s = p.state.lock().unwrap();
    while s.writer
        || s.owner.is_some_and(|owner| owner != me)
        || (mode != 1 && s.dirty_writers != 0)
        || (mode != 0 && s.readers != 0)
    {
        s = p.changed.wait(s).unwrap();
    }
    match mode {
        0 => s.readers += 1,
        1 => s.dirty_writers += 1,
        2 => s.writer = true,
        _ => s.owner = Some(me),
    }
    0
}

/// # Safety
/// Live handle; modes 0–2 require a matching enter. Mode 3 ignores non-owner unlocks.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_access_leave(
    p: *const WorkletsRustAccess,
    mode: u32,
) -> i32 {
    let Some(p) = (unsafe { p.as_ref() }) else {
        return -1;
    };
    let mut s = p.state.lock().unwrap();
    match mode {
        0 if s.readers > 0 => s.readers -= 1,
        1 if s.dirty_writers > 0 => s.dirty_writers -= 1,
        2 if s.writer => s.writer = false,
        3 => {
            if s.owner != Some(thread::current().id()) {
                return 0;
            }
            s.owner = None;
        }
        _ => return -1,
    }
    p.changed.notify_all();
    0
}

pub struct WorkletsRustFixed {
    kind: u32,
    bits: AtomicU64,
}

/// kind 0: IEEE754 double bits; kind 1: boolean (0/1).
#[unsafe(no_mangle)]
pub extern "C" fn worklets_rust_fixed_new(kind: u32, bits: u64) -> *mut WorkletsRustFixed {
    if kind > 1 || (kind == 1 && bits > 1) {
        return ptr::null_mut();
    }
    Box::into_raw(Box::new(WorkletsRustFixed {
        kind,
        bits: AtomicU64::new(bits),
    }))
}

/// # Safety
/// Non-null handle must be exclusively owned with no outstanding operations.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_fixed_release(p: *mut WorkletsRustFixed) {
    if !p.is_null() {
        drop(unsafe { Box::from_raw(p) });
    }
}

/// # Safety
/// Handle must be live; out_kind/out_bits valid, writable, and nonoverlapping.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_fixed_load(
    p: *const WorkletsRustFixed,
    out_kind: *mut u32,
    out_bits: *mut u64,
) -> i32 {
    let Some(p) = (unsafe { p.as_ref() }) else {
        return -1;
    };
    if out_kind.is_null() || out_bits.is_null() {
        return -1;
    }
    unsafe {
        out_kind.write(p.kind);
        out_bits.write(p.bits.load(Ordering::Relaxed));
    }
    0
}

/// Returns 1 on stored, 0 on type mismatch, -1 invalid.
/// # Safety
/// Handle must be live for this operation.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_fixed_store(
    p: *const WorkletsRustFixed,
    kind: u32,
    bits: u64,
) -> i32 {
    let Some(p) = (unsafe { p.as_ref() }) else {
        return -1;
    };
    if kind > 1 || (kind == 1 && bits > 1) {
        return -1;
    }
    if p.kind != kind {
        return 0;
    }
    p.bits.store(bits, Ordering::Relaxed);
    1
}

type CloneCookie = extern "C" fn(usize, usize);
type DropCookie = extern "C" fn(usize);
struct ForeignValue {
    context: usize,
    clone_cookie: CloneCookie,
    drop_cookie: DropCookie,
}
impl Drop for ForeignValue {
    fn drop(&mut self) {
        (self.drop_cookie)(self.context);
    }
}
pub struct WorkletsRustDynamic {
    value: Mutex<Arc<ForeignValue>>,
}

/// Valid callbacks transfer ownership of context. Invalid callbacks retain ownership.
/// Foreign values must support concurrent retain/release and own no unprotected runtime handles.
#[unsafe(no_mangle)]
pub extern "C" fn worklets_rust_dynamic_new(
    context: usize,
    clone_cookie: Option<CloneCookie>,
    drop_cookie: Option<DropCookie>,
) -> *mut WorkletsRustDynamic {
    let (Some(clone_cookie), Some(drop_cookie)) = (clone_cookie, drop_cookie) else {
        return ptr::null_mut();
    };
    Box::into_raw(Box::new(WorkletsRustDynamic {
        value: Mutex::new(Arc::new(ForeignValue {
            context,
            clone_cookie,
            drop_cookie,
        })),
    }))
}

/// # Safety
/// Non-null handle must be exclusively owned with no outstanding operations.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_dynamic_release(p: *mut WorkletsRustDynamic) {
    if !p.is_null() {
        drop(unsafe { Box::from_raw(p) });
    }
}

/// Retains into caller-provided storage without allocating a foreign wrapper.
/// Retain runs outside the Rust mutex.
/// # Safety
/// Live handle, writable output. Callbacks must not throw/unwind across FFI.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_dynamic_load(
    p: *const WorkletsRustDynamic,
    out: usize,
) -> i32 {
    let Some(p) = (unsafe { p.as_ref() }) else {
        return -1;
    };
    if out == 0 {
        return -1;
    }
    let value = Arc::clone(&p.value.lock().unwrap());
    (value.clone_cookie)(value.context, out);
    0
}

/// Transfers the cookie using this slot's original callbacks; replaced value drops outside lock.
/// # Safety
/// Live handle; context must be an owned compatible cookie. Invalid handle retains ownership.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_dynamic_store(
    p: *const WorkletsRustDynamic,
    context: usize,
) -> i32 {
    let Some(p) = (unsafe { p.as_ref() }) else {
        return -1;
    };
    let old = {
        let mut value = p.value.lock().unwrap();
        let new = Arc::new(ForeignValue {
            context,
            clone_cookie: value.clone_cookie,
            drop_cookie: value.drop_cookie,
        });
        std::mem::replace(&mut *value, new)
    };
    drop(old);
    0
}
