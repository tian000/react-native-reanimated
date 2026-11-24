use std::sync::mpsc;
use std::time::Duration;
use worklets_rust_runtime::*;
#[test]
fn liveness_read_guard_delays_death_until_released() {
    unsafe {
        let p = worklets_rust_liveness_new();
        let guard = worklets_rust_liveness_read(p);
        assert!(!worklets_rust_liveness_is_dead(guard));
        let address = p as usize;
        let (tx, rx) = mpsc::channel();
        let worker = std::thread::spawn(move || {
            tx.send(false).unwrap();
            worklets_rust_liveness_set_dead(address as *const WorkletsRustLiveness);
            tx.send(true).unwrap();
        });
        assert!(!rx.recv_timeout(Duration::from_secs(2)).unwrap());
        assert!(rx.recv_timeout(Duration::from_millis(30)).is_err());
        worklets_rust_liveness_read_release(guard);
        assert!(rx.recv_timeout(Duration::from_secs(2)).unwrap());
        worker.join().unwrap();
        let guard = worklets_rust_liveness_read(p);
        assert!(worklets_rust_liveness_is_dead(guard));
        worklets_rust_liveness_read_release(guard);
        worklets_rust_liveness_set_dead(p);
        worklets_rust_liveness_release(p);
    }
}
#[test]
fn dynamic_flags_preserve_raw_names_and_concurrent_isolation() {
    let workers: Vec<_> = (0..8)
        .map(|i| {
            std::thread::spawn(move || {
                let name = format!("rewrite-test-{i}\0suffix");
                unsafe {
                    assert_eq!(worklets_rust_feature_get(name.as_ptr(), name.len()), 0);
                    for value in [true, false, true] {
                        assert_eq!(
                            worklets_rust_feature_set(name.as_ptr(), name.len(), value),
                            0
                        );
                        assert_eq!(
                            worklets_rust_feature_get(name.as_ptr(), name.len()),
                            i32::from(value)
                        );
                    }
                }
            })
        })
        .collect();
    for worker in workers {
        worker.join().unwrap();
    }
    unsafe {
        assert_eq!(worklets_rust_feature_get(std::ptr::null(), 1), -1);
    }
}

#[test]
fn version_compatibility_keeps_leading_zero_and_prerelease_rules() {
    for (a, b, expected) in [
        ("1.2.3", "1.2.99", true),
        ("01.2.3", "1.2.3", false),
        ("1.2.3-rc.1", "1.2.4-rc.1", false),
        ("1.2.3-rc.1", "1.2.3-rc.1", true),
        ("1.2.3\n", "1.2.3", false),
        ("", "", true),
        ("1.02.3", "1.2.3", false),
        ("1.2.3.4", "1.2.9.4", false),
    ] {
        unsafe {
            assert_eq!(
                worklets_rust_versions_match(a.as_ptr(), a.len(), b.as_ptr(), b.len()),
                i32::from(expected)
            );
        }
    }
}

#[test]
fn startup_transitions_preserve_aot_and_invalidation_ordering() {
    unsafe {
        let p = worklets_rust_initializer_new();
        assert_eq!(worklets_rust_initializer_begin(p), 0);
        assert_eq!(worklets_rust_initializer_begin(p), -1);
        assert_eq!(worklets_rust_initializer_finalize(p), 1);
        assert_eq!(worklets_rust_initializer_finalize(p), -1);
        assert!(!worklets_rust_initializer_invalidate(p));
        worklets_rust_initializer_release(p);
        let p = worklets_rust_initializer_new();
        assert_eq!(worklets_rust_initializer_finalize(p), 0);
        assert_eq!(worklets_rust_initializer_begin(p), -1);
        worklets_rust_initializer_release(p);
        let p = worklets_rust_initializer_new();
        worklets_rust_initializer_begin(p);
        assert!(worklets_rust_initializer_invalidate(p));
        assert!(!worklets_rust_initializer_invalidate(p));
        assert_eq!(worklets_rust_initializer_finalize(p), -1);
        worklets_rust_initializer_release(p);
    }
}
#[test]
fn startup_validation_preserves_exception_priority() {
    for enabled in [false, true] {
        for attached in [false, true] {
            for started in [false, true] {
                assert_eq!(
                    worklets_rust_startup_validate_aot(enabled, attached, started),
                    if !enabled {
                        1
                    } else if attached {
                        2
                    } else if started {
                        3
                    } else {
                        0
                    }
                );
                for config in [false, true] {
                    assert_eq!(
                        worklets_rust_startup_validate_attach(attached, started, config),
                        if attached {
                            1
                        } else if started && config {
                            2
                        } else if !started && !config {
                            3
                        } else {
                            0
                        }
                    );
                }
            }
        }
    }
}
#[test]
fn concurrent_finalize_has_exactly_one_winner() {
    unsafe {
        let p = worklets_rust_initializer_new();
        let address = p as usize;
        let workers: Vec<_> = (0..8)
            .map(|_| {
                std::thread::spawn(move || {
                    worklets_rust_initializer_finalize(address as *const WorkletsRustInitializer)
                })
            })
            .collect();
        let results: Vec<_> = workers.into_iter().map(|w| w.join().unwrap()).collect();
        assert_eq!(results.iter().filter(|&&r| r == 0).count(), 1);
        assert_eq!(results.iter().filter(|&&r| r == -1).count(), 7);
        worklets_rust_initializer_release(p);
    }
}
