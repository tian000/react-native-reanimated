//! Immutable, engine-independent byte storage for the opt-in prototype.
//!
//! FFI borrows never outlive their input handles. The C++ adapter owns one
//! handle for the entire lifetime of every borrowed slice. These bytes contain
//! no JSI values, callbacks, or runtime pointers.
use std::ptr;
use std::sync::Arc;

pub struct WorkletsRustBytes {
    data: Arc<[u8]>,
}

/// Copies a source snapshot. Null is permitted only for an empty input.
///
/// # Safety
/// For nonzero `len`, `data` must reference `len` readable bytes for this call.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_bytes_new(
    data: *const u8,
    len: usize,
) -> *mut WorkletsRustBytes {
    if len > isize::MAX as usize || (data.is_null() && len != 0) {
        return ptr::null_mut();
    }
    let slice = if len == 0 {
        &[]
    } else {
        unsafe { std::slice::from_raw_parts(data, len) }
    };
    Box::into_raw(Box::new(WorkletsRustBytes {
        data: Arc::from(slice),
    }))
}

/// Creates a separately owned handle without copying payload bytes.
///
/// # Safety
/// `bytes` must be a live handle and cannot be released during this call.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_bytes_clone(
    bytes: *const WorkletsRustBytes,
) -> *mut WorkletsRustBytes {
    let Some(bytes) = (unsafe { bytes.as_ref() }) else {
        return ptr::null_mut();
    };
    Box::into_raw(Box::new(WorkletsRustBytes {
        data: Arc::clone(&bytes.data),
    }))
}

/// # Safety
/// A non-null `bytes` must be a live owned handle, released exactly once.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_bytes_release(bytes: *mut WorkletsRustBytes) {
    if !bytes.is_null() {
        drop(unsafe { Box::from_raw(bytes) });
    }
}

/// Borrows the immutable data until this handle is released.
///
/// # Safety
/// `bytes` must be live throughout use of the returned pointer. The caller
/// must not mutate the data. For empty storage, the pointer is not dereferenced.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_bytes_data(bytes: *const WorkletsRustBytes) -> *const u8 {
    unsafe { bytes.as_ref() }.map_or(ptr::null(), |bytes| bytes.data.as_ptr())
}

/// # Safety
/// A non-null `bytes` must be live for this call.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_bytes_len(bytes: *const WorkletsRustBytes) -> usize {
    unsafe { bytes.as_ref() }.map_or(0, |bytes| bytes.data.len())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn snapshot_does_not_alias_source_and_clone_survives_original() {
        let mut source = vec![0, 255, 12, 0];
        unsafe {
            let first = worklets_rust_bytes_new(source.as_ptr(), source.len());
            let second = worklets_rust_bytes_clone(first);
            assert_eq!(
                worklets_rust_bytes_data(first),
                worklets_rust_bytes_data(second)
            );
            source.fill(42);
            worklets_rust_bytes_release(first);
            let actual = std::slice::from_raw_parts(
                worklets_rust_bytes_data(second),
                worklets_rust_bytes_len(second),
            );
            assert_eq!(actual, &[0, 255, 12, 0]);
            worklets_rust_bytes_release(second);
        }
    }

    #[test]
    fn empty_and_invalid_inputs() {
        unsafe {
            let empty = worklets_rust_bytes_new(ptr::null(), 0);
            assert!(!empty.is_null());
            assert_eq!(worklets_rust_bytes_len(empty), 0);
            worklets_rust_bytes_release(empty);
            assert!(worklets_rust_bytes_new(ptr::null(), 1).is_null());
            worklets_rust_bytes_release(ptr::null_mut());
        }
    }

    #[test]
    fn immutable_storage_can_be_read_concurrently() {
        let value = Arc::new(WorkletsRustBytes {
            data: Arc::from(&b"snapshot"[..]),
        });
        let other = Arc::clone(&value);
        std::thread::spawn(move || assert_eq!(&*other.data, b"snapshot"))
            .join()
            .unwrap();
        assert_eq!(&*value.data, b"snapshot");
    }
}
