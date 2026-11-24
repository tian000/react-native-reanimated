use worklets_rust_runtime::*;
#[test]
fn nested_checkpoint_coalesces_until_root_finishes() {
    unsafe {
        let p = worklets_rust_tasks_new();
        assert!(worklets_rust_tasks_begin(p, false));
        assert_eq!(worklets_rust_tasks_id(p), 1);
        assert!(!worklets_rust_tasks_checkpoint(p));
        assert!(!worklets_rust_tasks_begin(p, true));
        assert_eq!(worklets_rust_tasks_id(p), 1);
        assert!(worklets_rust_tasks_checkpoint(p));
        assert!(!worklets_rust_tasks_begin(p, false));
        assert!(worklets_rust_tasks_checkpoint(p));
        worklets_rust_tasks_finish(p);
        assert!(!worklets_rust_tasks_checkpoint(p));
        assert!(worklets_rust_tasks_begin(p, false));
        assert_eq!(worklets_rust_tasks_id(p), 2);
        worklets_rust_tasks_finish(p);
        worklets_rust_tasks_release(p);
    }
}
#[test]
fn failed_root_clears_request_and_event_dispatch_has_distinct_id() {
    unsafe {
        let p = worklets_rust_tasks_new();
        worklets_rust_tasks_begin(p, true);
        worklets_rust_tasks_finish(p); // exception path
        worklets_rust_tasks_begin_event(p);
        assert_eq!(worklets_rust_tasks_id(p), 2);
        assert!(!worklets_rust_tasks_checkpoint(p));
        assert!(!worklets_rust_tasks_begin(p, true));
        assert_eq!(worklets_rust_tasks_id(p), 2);
        worklets_rust_tasks_finish(p);
        worklets_rust_tasks_release(p);
    }
}
