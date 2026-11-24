//! Foreign ABI ownership/order/bit-preservation tests.
use std::ptr;
use std::sync::atomic::{AtomicUsize, Ordering};
use worklets_rust_runtime::*;
unsafe extern "C" fn drop_count(cookie: usize) {
    let count = unsafe { Box::from_raw(cookie as *mut std::sync::Arc<AtomicUsize>) };
    count.fetch_add(1, Ordering::SeqCst);
}
fn child(count: &std::sync::Arc<AtomicUsize>) -> WorkletsRustChild {
    WorkletsRustChild {
        context: Box::into_raw(Box::new(count.clone())) as usize,
        drop: Some(drop_count),
    }
}
#[test]
fn exact_numeric_bits_include_negative_zero_nan_and_bigint_limits() {
    for bits in [
        0,
        (-0.0_f64).to_bits(),
        f64::INFINITY.to_bits(),
        0x7ff8_1234_5678_9abc,
        i64::MIN as u64,
        i64::MAX as u64,
    ] {
        unsafe {
            let v = worklets_rust_value_new(17, bits, ptr::null(), 0, 0, ptr::null(), 0);
            assert!(!v.is_null());
            assert_eq!(worklets_rust_value_kind(v), 17);
            assert_eq!(worklets_rust_value_bits(v), bits);
            worklets_rust_value_release(v);
        }
    }
}
#[test]
fn copies_raw_text_preserves_absent_empty_nul_and_more_than_64_properties() {
    unsafe {
        let mut bytes = vec![0xff, 0, b'x'];
        let mut texts = vec![
            WorkletsRustText {
                data: bytes.as_ptr(),
                len: bytes.len()
            };
            100
        ];
        texts[1] = WorkletsRustText {
            data: ptr::null(),
            len: 0,
        };
        let v = worklets_rust_value_new(2, 0, texts.as_ptr(), texts.len(), !4, ptr::null(), 0);
        bytes.fill(1);
        let mut out = WorkletsRustText {
            data: ptr::null(),
            len: 999,
        };
        assert_eq!(worklets_rust_value_text(v, 1, &mut out), 1);
        assert_eq!(out.len, 0);
        assert_eq!(worklets_rust_value_text(v, 2, &mut out), 0);
        assert_eq!(out.len, 0);
        for i in [0, 63, 64, 99] {
            assert_eq!(worklets_rust_value_text(v, i, &mut out), 1);
            assert_eq!(
                std::slice::from_raw_parts(out.data, out.len),
                [0xff, 0, b'x']
            );
        }
        assert_eq!(worklets_rust_value_text(v, 100, &mut out), -1);
        worklets_rust_value_release(v);
    }
}
#[test]
fn child_order_identity_and_exactly_once_release() {
    let count = std::sync::Arc::new(AtomicUsize::new(0));
    unsafe {
        let children = [child(&count), child(&count), child(&count)];
        let v = worklets_rust_value_new(3, 0, ptr::null(), 0, 0, children.as_ptr(), children.len());
        assert_eq!(worklets_rust_value_len(v), 3);
        for (i, child) in children.iter().enumerate() {
            let mut out = 0;
            assert_eq!(worklets_rust_value_child(v, i, &mut out), 1);
            assert_eq!(out, child.context);
        }
        let mut out = 123;
        assert_eq!(worklets_rust_value_child(v, 3, &mut out), -1);
        assert_eq!(out, 123);
        assert_eq!(count.load(Ordering::SeqCst), 0);
        worklets_rust_value_release(v);
        assert_eq!(count.load(Ordering::SeqCst), 3);
    }
}
#[test]
fn invalid_input_retains_all_children() {
    let count = std::sync::Arc::new(AtomicUsize::new(0));
    unsafe {
        let children = [
            child(&count),
            WorkletsRustChild {
                context: 0,
                drop: None,
            },
        ];
        assert!(worklets_rust_value_new(0, 0, ptr::null(), 0, 0, children.as_ptr(), 2).is_null());
        assert_eq!(count.load(Ordering::SeqCst), 0);
        drop_count(children[0].context);
        let invalid = WorkletsRustText {
            data: ptr::null(),
            len: 1,
        };
        assert!(worklets_rust_value_new(0, 0, &invalid, 1, 1, ptr::null(), 0).is_null());
        assert!(worklets_rust_value_new(0, 0, ptr::null(), 1, 1, ptr::null(), 0).is_null());
        assert!(worklets_rust_value_new(0, 0, ptr::null(), 0, 1, ptr::null(), 1).is_null());
        worklets_rust_value_release(ptr::null_mut());
        assert_eq!(count.load(Ordering::SeqCst), 1);
    }
}
#[test]
fn destruction_can_reenter_ffi() {
    unsafe extern "C" fn reenter(_: usize) {
        unsafe {
            let inner = worklets_rust_value_new(0, 0, ptr::null(), 0, 0, ptr::null(), 0);
            worklets_rust_value_release(inner);
        }
    }
    unsafe {
        let edge = WorkletsRustChild {
            context: 0,
            drop: Some(reenter),
        };
        let v = worklets_rust_value_new(0, 0, ptr::null(), 0, 0, &edge, 1);
        worklets_rust_value_release(v);
    }
}
