//! In-place publication metadata for C++-owned retaining-cache engine slots.
//! No allocation, engine reference, foreign callback, or entry removal occurs
//! here. C++ owns stable chunks and all runtime-aware value destruction.
use std::{
    ffi::c_void,
    mem::{align_of, size_of},
    ptr,
    sync::atomic::{AtomicU8, AtomicUsize, Ordering},
};

pub const WORKLETS_RUST_RETAINING_STATE_BYTES: usize = 16;
pub const WORKLETS_RUST_RETAINING_SLOTS: u32 = 4;
const ALL_SLOTS: u8 = (1 << WORKLETS_RUST_RETAINING_SLOTS) - 1;

#[repr(C)]
pub struct WorkletsRustRetaining {
    reserved: AtomicU8,
    ready: AtomicU8,
    next: AtomicUsize,
}
const _: () = assert!(size_of::<WorkletsRustRetaining>() <= WORKLETS_RUST_RETAINING_STATE_BYTES);
// Supported 32/64-bit targets' C max_align_t covers pointer alignment. The
// header additionally aligns the caller's opaque buffer to max_align_t.
const _: () = assert!(align_of::<WorkletsRustRetaining>() <= align_of::<usize>());

/// # Safety
/// A non-null input spans `size` exclusively writable bytes with no live state.
/// Successful initialization establishes a fixed-address lifetime until destroy.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_retaining_init(storage: *mut c_void, size: usize) -> i32 {
    if storage.is_null()
        || size < WORKLETS_RUST_RETAINING_STATE_BYTES
        || !(storage as usize).is_multiple_of(align_of::<WorkletsRustRetaining>())
    {
        return -1;
    }
    unsafe {
        storage
            .cast::<WorkletsRustRetaining>()
            .write(WorkletsRustRetaining {
                reserved: AtomicU8::new(0),
                ready: AtomicU8::new(0),
                next: AtomicUsize::new(0),
            });
    }
    1
}

/// # Safety
/// Non-null input is initialized, uniquely owned, and has no outstanding calls.
/// C++ must finish engine cleanup and exclusively retire all linked chunks.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_retaining_destroy(storage: *mut c_void) {
    if !storage.is_null() {
        unsafe { ptr::drop_in_place(storage.cast::<WorkletsRustRetaining>()) };
    }
}

/// # Safety
/// Non-null input is a live initialized fixed-address state, pinned for the call.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_retaining_ready(storage: *const c_void) -> u8 {
    let Some(state) = (unsafe { storage.cast::<WorkletsRustRetaining>().as_ref() }) else {
        return 0;
    };
    state.ready.load(Ordering::Acquire)
}

/// # Safety
/// Non-null input is a live initialized fixed-address state, pinned for the call.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_retaining_claim(storage: *mut c_void) -> i32 {
    let Some(state) = (unsafe { storage.cast::<WorkletsRustRetaining>().as_ref() }) else {
        return -2;
    };
    let mut reserved = state.reserved.load(Ordering::Acquire);
    loop {
        let available = !reserved & ALL_SLOTS;
        if available == 0 {
            return -1;
        }
        let index = available.trailing_zeros();
        match state.reserved.compare_exchange_weak(
            reserved,
            reserved | (1 << index),
            Ordering::AcqRel,
            Ordering::Acquire,
        ) {
            Ok(_) => return index as i32,
            Err(actual) => reserved = actual,
        }
    }
}

/// # Safety
/// Live pinned state. Caller exclusively owns this unpublished reservation and
/// completes all native slot writes before publishing. A published slot cannot
/// be mutated, canceled, or removed until exclusive store destruction.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_retaining_publish(storage: *mut c_void, index: u32) -> i32 {
    let Some(state) = (unsafe { storage.cast::<WorkletsRustRetaining>().as_ref() }) else {
        return -1;
    };
    if index >= WORKLETS_RUST_RETAINING_SLOTS {
        return -1;
    }
    let bit = 1 << index;
    if state.reserved.load(Ordering::Acquire) & bit == 0
        || state.ready.load(Ordering::Acquire) & bit != 0
    {
        return -1;
    }
    state.ready.fetch_or(bit, Ordering::Release);
    1
}

/// # Safety
/// Live pinned state. Caller exclusively owns this unpublished reservation and
/// has finished destroying/resetting partial native data before cancellation.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_retaining_cancel(storage: *mut c_void, index: u32) -> i32 {
    let Some(state) = (unsafe { storage.cast::<WorkletsRustRetaining>().as_ref() }) else {
        return -1;
    };
    if index >= WORKLETS_RUST_RETAINING_SLOTS {
        return -1;
    }
    let bit = 1 << index;
    if state.ready.load(Ordering::Acquire) & bit != 0 {
        return -1;
    }
    if state.reserved.fetch_and(!bit, Ordering::AcqRel) & bit == 0 {
        return -1;
    }
    1
}

/// # Safety
/// Non-null input is a live initialized pinned state. The returned opaque
/// chunk remains owned/pinned by C++ until exclusive cache destruction.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_retaining_next(storage: *const c_void) -> usize {
    let Some(state) = (unsafe { storage.cast::<WorkletsRustRetaining>().as_ref() }) else {
        return 0;
    };
    state.next.load(Ordering::Acquire)
}

/// # Safety
/// Live pinned state and nonzero cookie for an initialized stable C++ chunk.
/// Winner keeps it alive through every reader. Losing candidates stay owned by
/// the caller and may be destroyed only outside this call. Rust never touches
/// native chunk contents or establishes any engine Send/Sync property.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_retaining_install_next(
    storage: *mut c_void,
    candidate: usize,
) -> usize {
    let state = unsafe { &*storage.cast::<WorkletsRustRetaining>() };
    match state
        .next
        .compare_exchange(0, candidate, Ordering::AcqRel, Ordering::Acquire)
    {
        Ok(_) => 0,
        Err(existing) => existing,
    }
}
