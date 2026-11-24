//! Immutable ordered serialized payloads. Foreign cookies are opaque ownership
//! tokens, never dereferenced or asserted Send/Sync engine objects.
use std::{ptr, slice};
#[repr(C)]
#[derive(Clone, Copy)]
pub struct WorkletsRustText {
    pub data: *const u8,
    pub len: usize,
}
#[repr(C)]
#[derive(Clone, Copy)]
pub struct WorkletsRustChild {
    pub context: usize,
    pub drop: Option<unsafe extern "C" fn(usize)>,
}
pub struct WorkletsRustValue {
    kind: u32,
    bits: u64,
    texts: Vec<Vec<u8>>,
    has_text: u64,
    children: Vec<WorkletsRustChild>,
}
impl Drop for WorkletsRustValue {
    fn drop(&mut self) {
        for child in &self.children {
            // Validated before ownership transfer. No locks are held.
            if let Some(drop) = child.drop {
                unsafe { drop(child.context) };
            }
        }
    }
}
// Each pointer must address its declared readable length, and outputs must be
// writable. Handles must remain alive during calls; no concurrent release.
/// # Safety
/// Non-null input/output pointers must address their declared readable/writable
/// lengths. Handles must be live and not concurrently released. Release consumes
/// one owned handle. Foreign drop callbacks must not unwind.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_value_new(
    kind: u32,
    bits: u64,
    texts: *const WorkletsRustText,
    text_count: usize,
    has_text: u64,
    children: *const WorkletsRustChild,
    child_count: usize,
) -> *mut WorkletsRustValue {
    if (texts.is_null() && text_count != 0)
        || (children.is_null() && child_count != 0)
        || text_count > isize::MAX as usize / size_of::<WorkletsRustText>()
        || child_count > isize::MAX as usize / size_of::<WorkletsRustChild>()
    {
        return ptr::null_mut();
    }
    let texts = if text_count == 0 {
        &[]
    } else {
        unsafe { slice::from_raw_parts(texts, text_count) }
    };
    let children = if child_count == 0 {
        &[]
    } else {
        unsafe { slice::from_raw_parts(children, child_count) }
    };
    if texts
        .iter()
        .any(|t| (t.data.is_null() && t.len != 0) || t.len > isize::MAX as usize)
        || children.iter().any(|c| c.drop.is_none())
    {
        return ptr::null_mut();
    }
    let owned_texts = texts
        .iter()
        .map(|t| {
            if t.len == 0 {
                Vec::new()
            } else {
                unsafe { slice::from_raw_parts(t.data, t.len) }.to_vec()
            }
        })
        .collect();
    Box::into_raw(Box::new(WorkletsRustValue {
        kind,
        bits,
        texts: owned_texts,
        has_text,
        children: children.to_vec(),
    }))
}
/// # Safety
/// Non-null input/output pointers must address their declared readable/writable
/// lengths. Handles must be live and not concurrently released. Release consumes
/// one owned handle. Foreign drop callbacks must not unwind.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_value_release(value: *mut WorkletsRustValue) {
    if !value.is_null() {
        drop(unsafe { Box::from_raw(value) });
    }
}
/// # Safety
/// Non-null input/output pointers must address their declared readable/writable
/// lengths. Handles must be live and not concurrently released. Release consumes
/// one owned handle. Foreign drop callbacks must not unwind.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_value_bits(value: *const WorkletsRustValue) -> u64 {
    unsafe { value.as_ref() }.map_or(0, |v| v.bits)
}
/// # Safety
/// Non-null input/output pointers must address their declared readable/writable
/// lengths. Handles must be live and not concurrently released. Release consumes
/// one owned handle. Foreign drop callbacks must not unwind.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_value_kind(value: *const WorkletsRustValue) -> u32 {
    unsafe { value.as_ref() }.map_or(0, |v| v.kind)
}
/// # Safety
/// Non-null input/output pointers must address their declared readable/writable
/// lengths. Handles must be live and not concurrently released. Release consumes
/// one owned handle. Foreign drop callbacks must not unwind.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_value_len(value: *const WorkletsRustValue) -> usize {
    unsafe { value.as_ref() }.map_or(0, |v| v.children.len())
}
/// # Safety
/// Non-null input/output pointers must address their declared readable/writable
/// lengths. Handles must be live and not concurrently released. Release consumes
/// one owned handle. Foreign drop callbacks must not unwind.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_value_text(
    value: *const WorkletsRustValue,
    index: usize,
    out: *mut WorkletsRustText,
) -> i32 {
    let Some(v) = (unsafe { value.as_ref() }) else {
        return -1;
    };
    if out.is_null() || index >= v.texts.len() {
        return -1;
    }
    if index < 64 && v.has_text & (1u64 << index) == 0 {
        return 0;
    }
    let t = &v.texts[index];
    unsafe {
        out.write(WorkletsRustText {
            data: t.as_ptr(),
            len: t.len(),
        });
    }
    1
}
/// # Safety
/// Non-null input/output pointers must address their declared readable/writable
/// lengths. Handles must be live and not concurrently released. Release consumes
/// one owned handle. Foreign drop callbacks must not unwind.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_value_child(
    value: *const WorkletsRustValue,
    index: usize,
    out: *mut usize,
) -> i32 {
    let Some(v) = (unsafe { value.as_ref() }) else {
        return -1;
    };
    if out.is_null() {
        return -1;
    }
    let Some(child) = v.children.get(index) else {
        return -1;
    };
    unsafe {
        out.write(child.context);
    }
    1
}
