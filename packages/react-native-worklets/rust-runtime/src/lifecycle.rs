//! RN-runtime liveness guard and process-wide dynamic feature flags.
use std::collections::HashMap;
use std::sync::{OnceLock, RwLock, RwLockReadGuard};

pub struct WorkletsRustLiveness {
    dead: RwLock<bool>,
}
pub struct WorkletsRustLivenessRead<'a> {
    guard: RwLockReadGuard<'a, bool>,
}
#[unsafe(no_mangle)]
pub extern "C" fn worklets_rust_liveness_new() -> *mut WorkletsRustLiveness {
    Box::into_raw(Box::new(WorkletsRustLiveness {
        dead: RwLock::new(false),
    }))
}
/// # Safety
/// Exclusive owned handle, no guards/waiters/operations.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_liveness_release(p: *mut WorkletsRustLiveness) {
    if !p.is_null() {
        drop(unsafe { Box::from_raw(p) });
    }
}
/// # Safety
/// Live handle; this thread must not hold a read guard.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_liveness_set_dead(p: *const WorkletsRustLiveness) {
    *unsafe { &*p }.dead.write().unwrap() = true;
}
/// # Safety
/// Handle must outlive returned guard. Release guard on same thread; no recursive lock.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_liveness_read<'a>(
    p: *const WorkletsRustLiveness,
) -> *mut WorkletsRustLivenessRead<'a> {
    Box::into_raw(Box::new(WorkletsRustLivenessRead {
        guard: unsafe { &*p }.dead.read().unwrap(),
    }))
}
/// # Safety
/// Live read guard, accessed only on its acquiring thread.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_liveness_is_dead(
    p: *const WorkletsRustLivenessRead<'_>,
) -> bool {
    *unsafe { &*p }.guard
}
/// # Safety
/// Exclusive owned guard, released on acquiring thread before parent handle.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_liveness_read_release(p: *mut WorkletsRustLivenessRead<'_>) {
    if !p.is_null() {
        drop(unsafe { Box::from_raw(p) });
    }
}
static FLAGS: OnceLock<RwLock<HashMap<Vec<u8>, bool>>> = OnceLock::new();
fn flags() -> &'static RwLock<HashMap<Vec<u8>, bool>> {
    FLAGS.get_or_init(Default::default)
}
unsafe fn name<'a>(data: *const u8, len: usize) -> Option<&'a [u8]> {
    if len > isize::MAX as usize || (data.is_null() && len != 0) {
        return None;
    }
    Some(if len == 0 {
        &[]
    } else {
        unsafe { std::slice::from_raw_parts(data, len) }
    })
}
/// # Safety
/// data/len names readable bytes; null only for empty. -1 invalid, 0 false, 1 true.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_feature_get(data: *const u8, len: usize) -> i32 {
    let Some(name) = (unsafe { name(data, len) }) else {
        return -1;
    };
    i32::from(*flags().read().unwrap().get(name).unwrap_or(&false))
}
/// # Safety
/// data/len readable for call. Returns 0 success, -1 invalid.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_feature_set(
    data: *const u8,
    len: usize,
    value: bool,
) -> i32 {
    let Some(name) = (unsafe { name(data, len) }) else {
        return -1;
    };
    flags().write().unwrap().insert(name.to_vec(), value);
    0
}

fn release_parts(value: &[u8]) -> Option<(&[u8], &[u8])> {
    let mut parts = value.split(|b| *b == b'.');
    let (major, minor, patch) = (parts.next()?, parts.next()?, parts.next()?);
    if parts.next().is_some()
        || [major, minor, patch]
            .iter()
            .any(|v| v.is_empty() || !v.iter().all(u8::is_ascii_digit))
    {
        return None;
    }
    Some((major, minor))
}
/// Stable release versions compare textual major/minor; prereleases require exact match.
/// # Safety
/// Both data/len pairs must be readable for call, null only for empty.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_versions_match(
    a: *const u8,
    a_len: usize,
    b: *const u8,
    b_len: usize,
) -> i32 {
    let (Some(a), Some(b)) = ((unsafe { name(a, a_len) }), (unsafe { name(b, b_len) })) else {
        return -1;
    };
    i32::from(match (release_parts(a), release_parts(b)) {
        (Some(a), Some(b)) => a == b,
        _ => a == b,
    })
}

#[derive(Clone, Copy, PartialEq)]
enum Stage {
    Created,
    AotBegun,
    Finalized,
    Invalidated,
}
pub struct WorkletsRustInitializer {
    stage: std::sync::Mutex<Stage>,
}
#[unsafe(no_mangle)]
pub extern "C" fn worklets_rust_initializer_new() -> *mut WorkletsRustInitializer {
    Box::into_raw(Box::new(WorkletsRustInitializer {
        stage: std::sync::Mutex::new(Stage::Created),
    }))
}
/// # Safety
/// Exclusive owned live handle with no operations/waiters.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_initializer_release(p: *mut WorkletsRustInitializer) {
    if !p.is_null() {
        drop(unsafe { Box::from_raw(p) });
    }
}
/// # Safety
/// Live handle. Returns 0 begun, -1 invalid stage.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_initializer_begin(p: *const WorkletsRustInitializer) -> i32 {
    let mut stage = unsafe { &*p }.stage.lock().unwrap();
    if *stage != Stage::Created {
        return -1;
    }
    *stage = Stage::AotBegun;
    0
}
/// # Safety
/// Live handle. Returns 0 finalize prepared proxy, 1 finalize AOT proxy, -1 invalid.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_initializer_finalize(
    p: *const WorkletsRustInitializer,
) -> i32 {
    let mut stage = unsafe { &*p }.stage.lock().unwrap();
    let aot = match *stage {
        Stage::Created => 0,
        Stage::AotBegun => 1,
        _ => return -1,
    };
    *stage = Stage::Finalized;
    aot
}
/// # Safety
/// Live handle. Returns whether caller must await AOT before awaiting preparation.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_initializer_invalidate(
    p: *const WorkletsRustInitializer,
) -> bool {
    let mut stage = unsafe { &*p }.stage.lock().unwrap();
    let aot = *stage == Stage::AotBegun;
    *stage = Stage::Invalidated;
    aot
}
/// Validation codes preserve original exception priority: enabled, attached, started.
#[unsafe(no_mangle)]
pub extern "C" fn worklets_rust_startup_validate_aot(
    enabled: bool,
    attached: bool,
    started: bool,
) -> i32 {
    if !enabled {
        1
    } else if attached {
        2
    } else if started {
        3
    } else {
        0
    }
}
#[unsafe(no_mangle)]
pub extern "C" fn worklets_rust_startup_validate_attach(
    attached: bool,
    started: bool,
    has_config: bool,
) -> i32 {
    if attached {
        1
    } else if started && has_config {
        2
    } else if !started && !has_config {
        3
    } else {
        0
    }
}
