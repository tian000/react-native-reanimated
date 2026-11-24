use std::collections::VecDeque;
use std::sync::{Arc, Condvar, Mutex, MutexGuard};

pub const WORKLETS_RUST_QUEUE_INVALID: i32 = -1;
pub const WORKLETS_RUST_QUEUE_STOPPED: i32 = 0;
pub const WORKLETS_RUST_QUEUE_JOB: i32 = 1;
pub const WORKLETS_RUST_QUEUE_TRY_EMPTY: i32 = 0;
pub const WORKLETS_RUST_QUEUE_TRY_STOPPED: i32 = 2;

pub type WorkletsRustJobCallback = unsafe extern "C" fn(usize);

/// Foreign-owned callback record. Copying this record does not clone ownership.
///
/// `context` is an opaque integer cookie, never dereferenced by Rust. In
/// particular, this type makes no assertion about Send/Sync for JSI objects.
/// Submitting through the unsafe C ABI requires the caller to uphold the
/// callback transfer and destruction contract in worklets_rust_queue.h.
#[repr(C)]
#[derive(Clone, Copy)]
pub struct WorkletsRustJob {
    pub context: usize,
    pub invoke: Option<WorkletsRustJobCallback>,
    pub drop: Option<WorkletsRustJobCallback>,
}

// Only a validated, exclusively transferred foreign job enters this wrapper.
struct OwnedJob(WorkletsRustJob);

impl OwnedJob {
    fn into_raw(self) -> WorkletsRustJob {
        let job = self.0;
        std::mem::forget(self);
        job
    }
}

impl Drop for OwnedJob {
    fn drop(&mut self) {
        // SAFETY: push validates the callback; its caller transfers exclusive
        // ownership and guarantees destruction is legal on the current thread.
        unsafe { (self.0.drop.unwrap())(self.0.context) };
    }
}

struct State {
    stopped: bool,
    pending: VecDeque<OwnedJob>,
}

struct Queue {
    state: Mutex<State>,
    ready: Condvar,
}

impl Queue {
    fn lock(&self) -> MutexGuard<'_, State> {
        // No foreign code runs while locked. Recovering poison also prevents a
        // Rust lock error from unwinding across the C ABI.
        self.state.lock().unwrap_or_else(|error| error.into_inner())
    }

    fn pop(&self, blocking: bool) -> Result<OwnedJob, i32> {
        let mut state = self.lock();
        loop {
            if state.stopped {
                return Err(WORKLETS_RUST_QUEUE_TRY_STOPPED);
            }
            if let Some(job) = state.pending.pop_front() {
                return Ok(job);
            }
            if !blocking {
                return Err(WORKLETS_RUST_QUEUE_TRY_EMPTY);
            }
            state = self
                .ready
                .wait(state)
                .unwrap_or_else(|error| error.into_inner());
        }
    }

    fn cancel(&self, stop: bool) -> usize {
        let pending = {
            let mut state = self.lock();
            state.stopped |= stop;
            std::mem::take(&mut state.pending)
        };
        if stop {
            self.ready.notify_all();
        }
        let count = pending.len();
        // Destructors may reenter push/abort/stop. They must never run under the
        // mutex. A job already popped remains owned by the caller.
        drop(pending);
        count
    }
}

/// Separately allocated owned handle. Clones share queue state through Arc.
pub struct WorkletsRustQueue {
    queue: Arc<Queue>,
}

/// Creates an open FIFO, unbounded like AsyncQueueImpl's std::queue.
#[unsafe(no_mangle)]
pub extern "C" fn worklets_rust_queue_new() -> *mut WorkletsRustQueue {
    Box::into_raw(Box::new(WorkletsRustQueue {
        queue: Arc::new(Queue {
            state: Mutex::new(State {
                stopped: false,
                pending: VecDeque::new(),
            }),
            ready: Condvar::new(),
        }),
    }))
}

/// Creates a separately owned handle, without copying jobs. Null yields null.
///
/// # Safety
/// Non-null `queue` must remain a live handle throughout this call.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_queue_clone(
    queue: *const WorkletsRustQueue,
) -> *mut WorkletsRustQueue {
    let Some(queue) = (unsafe { queue.as_ref() }) else {
        return std::ptr::null_mut();
    };
    Box::into_raw(Box::new(WorkletsRustQueue {
        queue: Arc::clone(&queue.queue),
    }))
}

/// Releases one handle; this does not stop other live handles.
///
/// # Safety
/// Non-null `queue` must be owned and released exactly once. No call may still
/// borrow this particular handle. Final release drops all pending jobs on the
/// releasing thread, without holding the queue mutex.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_queue_release(queue: *mut WorkletsRustQueue) {
    if !queue.is_null() {
        drop(unsafe { Box::from_raw(queue) });
    }
}

/// Transfers a valid job, including on rejection. See the header for statuses.
///
/// # Safety
/// A non-null handle must remain live for the whole call, including callbacks.
/// Both callbacks must describe one exclusively owned foreign job whose drop
/// is legal on any producer, cancellation, or final-release thread. Callbacks
/// used by Rust must never unwind or throw across the ABI. Invalid callback
/// records are not consumed. Rust never calls `invoke`.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_queue_push(
    queue: *const WorkletsRustQueue,
    job: WorkletsRustJob,
) -> i32 {
    if job.invoke.is_none() || job.drop.is_none() {
        return WORKLETS_RUST_QUEUE_INVALID;
    }
    let job = OwnedJob(job);
    let Some(handle) = (unsafe { queue.as_ref() }) else {
        return WORKLETS_RUST_QUEUE_INVALID;
    };
    {
        let mut state = handle.queue.lock();
        if state.stopped {
            // Explicit unlock before the rejected job's destructor runs.
            drop(state);
            return WORKLETS_RUST_QUEUE_STOPPED;
        }
        state.pending.push_back(job);
    }
    handle.queue.ready.notify_one();
    WORKLETS_RUST_QUEUE_JOB
}

unsafe fn pop(queue: *const WorkletsRustQueue, out: *mut WorkletsRustJob, blocking: bool) -> i32 {
    let Some(handle) = (unsafe { queue.as_ref() }) else {
        return WORKLETS_RUST_QUEUE_INVALID;
    };
    if out.is_null() {
        return WORKLETS_RUST_QUEUE_INVALID;
    }
    match handle.queue.pop(blocking) {
        Ok(job) => {
            // SAFETY: caller supplies writable, nonoverlapping output storage.
            unsafe { out.write(job.into_raw()) };
            WORKLETS_RUST_QUEUE_JOB
        }
        Err(WORKLETS_RUST_QUEUE_TRY_STOPPED) if blocking => WORKLETS_RUST_QUEUE_STOPPED,
        Err(status) => status,
    }
}

/// Blocks until an owned job is returned (1) or the queue stops (0).
///
/// # Safety
/// The handle must remain live for the entire wait. Non-null `out` must be
/// aligned, writable storage, disjoint from this queue and other concurrent
/// outputs. On success caller must invoke at most once and drop exactly once,
/// respecting the callback's C++ worker-thread and runtime-lock requirements.
/// On any other result `out` is untouched. Null arguments return -1.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_queue_pop(
    queue: *const WorkletsRustQueue,
    out: *mut WorkletsRustJob,
) -> i32 {
    unsafe { pop(queue, out, true) }
}

/// Nonblocking pop: 1 job, 0 empty/open, 2 stopped, -1 invalid.
///
/// # Safety
/// Same handle, output, and ownership requirements as worklets_rust_queue_pop.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_queue_try_pop(
    queue: *const WorkletsRustQueue,
    out: *mut WorkletsRustJob,
) -> i32 {
    unsafe { pop(queue, out, false) }
}

/// Drops pending jobs on the caller; leaves the queue open. Null returns zero.
///
/// # Safety
/// A non-null handle must remain live throughout the call and its callbacks.
/// Callbacks must satisfy the destruction contract supplied at push.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_queue_abort_pending(
    queue: *const WorkletsRustQueue,
) -> usize {
    unsafe { queue.as_ref() }.map_or(0, |handle| handle.queue.cancel(false))
}

/// Stops accepting/popping, wakes all waiters, and drops pending jobs.
///
/// # Safety
/// Same requirements as worklets_rust_queue_abort_pending. This does not wait
/// for already-popped jobs or concurrent cancellation callbacks to finish.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_queue_stop(queue: *const WorkletsRustQueue) -> usize {
    unsafe { queue.as_ref() }.map_or(0, |handle| handle.queue.cancel(true))
}
