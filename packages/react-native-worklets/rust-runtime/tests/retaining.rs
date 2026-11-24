use std::{
    alloc::{GlobalAlloc, Layout, System},
    cell::Cell,
    ffi::c_void,
    mem::{MaybeUninit, size_of},
    ptr,
    sync::{
        Arc, Barrier,
        atomic::{AtomicUsize, Ordering},
    },
    thread,
};
use worklets_rust_runtime::*;

thread_local! { static ALLOCATIONS: Cell<Option<usize>> = const { Cell::new(None) }; }
struct Allocator;
fn record() {
    ALLOCATIONS.with(|count| {
        if let Some(n) = count.get() {
            count.set(Some(n + 1));
        }
    });
}
unsafe impl GlobalAlloc for Allocator {
    unsafe fn alloc(&self, layout: Layout) -> *mut u8 {
        record();
        unsafe { System.alloc(layout) }
    }
    unsafe fn alloc_zeroed(&self, layout: Layout) -> *mut u8 {
        record();
        unsafe { System.alloc_zeroed(layout) }
    }
    unsafe fn realloc(&self, p: *mut u8, layout: Layout, n: usize) -> *mut u8 {
        record();
        unsafe { System.realloc(p, layout, n) }
    }
    unsafe fn dealloc(&self, p: *mut u8, layout: Layout) {
        unsafe { System.dealloc(p, layout) }
    }
}
#[global_allocator]
static ALLOCATOR: Allocator = Allocator;

// C++ uses max_align_t. This host test's 16-byte aligned, 16-byte storage also
// contains the real atomic type, so sharing it needs no unsafe Send/Sync impl.
#[repr(C, align(16))]
struct Storage {
    state: MaybeUninit<WorkletsRustRetaining>,
    padding:
        [MaybeUninit<u8>; WORKLETS_RUST_RETAINING_STATE_BYTES - size_of::<WorkletsRustRetaining>()],
}
impl Storage {
    fn new() -> Box<Self> {
        let mut storage = Box::new(Self {
            state: MaybeUninit::uninit(),
            padding: [MaybeUninit::uninit();
                WORKLETS_RUST_RETAINING_STATE_BYTES - size_of::<WorkletsRustRetaining>()],
        });
        assert_eq!(
            unsafe {
                worklets_rust_retaining_init(ptr::from_mut(&mut *storage).cast(), size_of::<Self>())
            },
            1
        );
        storage
    }
    fn pointer(&self) -> *mut c_void {
        ptr::from_ref(self).cast_mut().cast()
    }
}
impl Drop for Storage {
    fn drop(&mut self) {
        unsafe { worklets_rust_retaining_destroy(ptr::from_mut(self).cast()) };
    }
}

#[test]
fn inline_claim_publication_cancellation_and_full_chunk() {
    let state = Storage::new();
    unsafe {
        assert_eq!(worklets_rust_retaining_ready(state.pointer()), 0);
        assert_eq!(worklets_rust_retaining_claim(state.pointer()), 0);
        assert_eq!(worklets_rust_retaining_ready(state.pointer()), 0);
        assert_eq!(worklets_rust_retaining_cancel(state.pointer(), 0), 1);
        assert_eq!(worklets_rust_retaining_cancel(state.pointer(), 0), -1);
        for index in 0..4 {
            assert_eq!(worklets_rust_retaining_claim(state.pointer()), index);
            assert_eq!(
                worklets_rust_retaining_publish(state.pointer(), index as u32),
                1
            );
            assert_eq!(
                worklets_rust_retaining_publish(state.pointer(), index as u32),
                -1
            );
            assert_eq!(
                worklets_rust_retaining_cancel(state.pointer(), index as u32),
                -1
            );
        }
        assert_eq!(worklets_rust_retaining_ready(state.pointer()), 15);
        assert_eq!(worklets_rust_retaining_claim(state.pointer()), -1);
    }
}

#[test]
fn invalid_inputs_do_not_initialize_or_publish() {
    #[repr(align(16))]
    struct Bytes([u8; 64]);
    let mut bytes = Bytes([0x5a; 64]);
    unsafe {
        assert_eq!(worklets_rust_retaining_init(ptr::null_mut(), 16), -1);
        assert_eq!(
            worklets_rust_retaining_init(bytes.0.as_mut_ptr().cast(), 15),
            -1
        );
        assert_eq!(
            worklets_rust_retaining_init(bytes.0.as_mut_ptr().add(1).cast(), 16),
            -1
        );
        assert_eq!(bytes.0, [0x5a; 64]);
        assert_eq!(worklets_rust_retaining_claim(ptr::null_mut()), -2);
        worklets_rust_retaining_destroy(ptr::null_mut());
    }
    let state = Storage::new();
    unsafe {
        assert_eq!(worklets_rust_retaining_publish(state.pointer(), 0), -1);
        assert_eq!(worklets_rust_retaining_publish(state.pointer(), 4), -1);
        assert_eq!(
            worklets_rust_retaining_cancel(state.pointer(), u32::MAX),
            -1
        );
        assert_eq!(worklets_rust_retaining_ready(state.pointer()), 0);
    }
}

#[test]
fn concurrent_claims_are_unique_and_acquire_sees_published_payloads() {
    let state = Arc::new(Storage::new());
    let payloads = Arc::new(std::array::from_fn::<_, 4, _>(|_| AtomicUsize::new(0)));
    let start = Arc::new(Barrier::new(17));
    let threads: Vec<_> = (0..16)
        .map(|_| {
            let (state, payloads, start) = (state.clone(), payloads.clone(), start.clone());
            thread::spawn(move || {
                start.wait();
                let index = unsafe { worklets_rust_retaining_claim(state.pointer()) };
                if index >= 0 {
                    payloads[index as usize].store(index as usize + 100, Ordering::Relaxed);
                    assert_eq!(
                        unsafe { worklets_rust_retaining_publish(state.pointer(), index as u32) },
                        1
                    );
                }
                index
            })
        })
        .collect();
    start.wait();
    while unsafe { worklets_rust_retaining_ready(state.pointer()) } != 15 {
        thread::yield_now();
    }
    for (index, value) in payloads.iter().enumerate() {
        assert_eq!(value.load(Ordering::Relaxed), index + 100);
    }
    let mut winners: Vec<_> = threads
        .into_iter()
        .map(|t| t.join().unwrap())
        .filter(|i| *i >= 0)
        .collect();
    winners.sort_unstable();
    assert_eq!(winners, [0, 1, 2, 3]);
}

#[test]
fn overflow_link_publishes_exactly_one_stable_cookie() {
    let state = Arc::new(Storage::new());
    let chunks = Arc::new(std::array::from_fn::<_, 16, _>(|i| AtomicUsize::new(i + 1)));
    let start = Arc::new(Barrier::new(17));
    let threads: Vec<_> = (0..16)
        .map(|i| {
            let (state, chunks, start) = (state.clone(), chunks.clone(), start.clone());
            thread::spawn(move || {
                let cookie = ptr::from_ref(&chunks[i]) as usize;
                start.wait();
                let previous =
                    unsafe { worklets_rust_retaining_install_next(state.pointer(), cookie) };
                (cookie, previous)
            })
        })
        .collect();
    start.wait();
    let results: Vec<_> = threads.into_iter().map(|t| t.join().unwrap()).collect();
    let winners: Vec<_> = results
        .iter()
        .filter(|(_, previous)| *previous == 0)
        .collect();
    assert_eq!(winners.len(), 1);
    let winning_cookie = winners[0].0;
    assert_eq!(
        unsafe { worklets_rust_retaining_next(state.pointer()) },
        winning_cookie
    );
    for (_, existing) in results {
        assert!(existing == 0 || existing == winning_cookie);
    }
}

#[test]
fn canceled_slot_can_be_reused_without_publishing_partial_data() {
    let state = Storage::new();
    unsafe {
        for _ in 0..1000 {
            let index = worklets_rust_retaining_claim(state.pointer());
            assert_eq!(index, 0);
            assert_eq!(worklets_rust_retaining_ready(state.pointer()), 0);
            assert_eq!(
                worklets_rust_retaining_cancel(state.pointer(), index as u32),
                1
            );
        }
        assert_eq!(worklets_rust_retaining_claim(state.pointer()), 0);
        assert_eq!(worklets_rust_retaining_publish(state.pointer(), 0), 1);
        assert_eq!(worklets_rust_retaining_ready(state.pointer()), 1);
    }
}

#[test]
fn whole_in_place_lifecycle_and_first_slot_require_no_rust_allocations() {
    let mut raw = MaybeUninit::<Storage>::uninit();
    ALLOCATIONS.with(|count| assert!(count.replace(Some(0)).is_none()));
    unsafe {
        let p = raw.as_mut_ptr().cast();
        assert_eq!(worklets_rust_retaining_init(p, size_of::<Storage>()), 1);
        for _ in 0..100 {
            assert_eq!(worklets_rust_retaining_claim(p), 0);
            assert_eq!(worklets_rust_retaining_cancel(p, 0), 1);
        }
        assert_eq!(worklets_rust_retaining_claim(p), 0);
        assert_eq!(worklets_rust_retaining_publish(p, 0), 1);
        for _ in 0..100 {
            assert_eq!(worklets_rust_retaining_ready(p), 1);
            assert_eq!(worklets_rust_retaining_next(p), 0);
        }
        worklets_rust_retaining_destroy(p);
        assert_eq!(worklets_rust_retaining_init(p, size_of::<Storage>()), 1);
        assert_eq!(worklets_rust_retaining_ready(p), 0);
        worklets_rust_retaining_destroy(p);
    }
    let count = ALLOCATIONS.with(|count| count.replace(None).unwrap());
    assert_eq!(count, 0);
}
