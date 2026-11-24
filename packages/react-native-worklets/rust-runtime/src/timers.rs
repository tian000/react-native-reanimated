//! EventLoop deadline storage and waiting; foreign callbacks remain opaque.
use std::collections::VecDeque;
use std::sync::{Condvar, Mutex, MutexGuard};
use std::time::{Duration, SystemTime, UNIX_EPOCH};

#[repr(C)]
#[derive(Clone, Copy)]
pub struct WorkletsRustTimer {
    pub context: usize,
    pub drop: Option<unsafe extern "C" fn(usize)>,
}
struct OwnedTimer(WorkletsRustTimer);
impl OwnedTimer {
    fn into_raw(self) -> WorkletsRustTimer {
        let raw = self.0;
        std::mem::forget(self);
        raw
    }
}
impl Drop for OwnedTimer {
    fn drop(&mut self) {
        // SAFETY: validated exclusive foreign ownership; caller guarantees
        // destruction is legal on this thread and never unwinds through Rust.
        unsafe { (self.0.drop.unwrap())(self.0.context) };
    }
}
struct Entry {
    deadline: i64,
    timer: OwnedTimer,
}
struct State {
    stopped: bool,
    pending: VecDeque<Entry>,
}
pub struct WorkletsRustTimers {
    state: Mutex<State>,
    ready: Condvar,
}
pub struct WorkletsRustTimerBatch {
    pending: VecDeque<Entry>,
}
impl WorkletsRustTimers {
    fn lock(&self) -> MutexGuard<'_, State> {
        self.state.lock().unwrap_or_else(|e| e.into_inner())
    }
}
fn now_ms() -> i64 {
    let ms = match SystemTime::now().duration_since(UNIX_EPOCH) {
        Ok(d) => d.as_millis() as i128,
        Err(e) => -(e.duration().as_millis() as i128),
    };
    ms.clamp(i64::MIN as i128, i64::MAX as i128) as i64
}
#[unsafe(no_mangle)]
pub extern "C" fn worklets_rust_timers_new() -> *mut WorkletsRustTimers {
    Box::into_raw(Box::new(WorkletsRustTimers {
        state: Mutex::new(State {
            stopped: false,
            pending: VecDeque::new(),
        }),
        ready: Condvar::new(),
    }))
}
/// # Safety
/// Owned handle, released once with no outstanding calls; see C header.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_timers_release(timers: *mut WorkletsRustTimers) {
    if !timers.is_null() {
        drop(unsafe { Box::from_raw(timers) });
    }
}
/// # Safety
/// Live handle throughout calls/callbacks; exclusively transferred timer whose
/// non-unwinding destructor is legal on this thread. See C header.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_timers_push_at(
    timers: *const WorkletsRustTimers,
    timer: WorkletsRustTimer,
    unix_ms: i64,
) -> i32 {
    if timer.drop.is_none() {
        return -1;
    }
    let timer = OwnedTimer(timer);
    let Some(timers) = (unsafe { timers.as_ref() }) else {
        return -1;
    };
    {
        let mut state = timers.lock();
        if state.stopped {
            drop(state);
            return 0;
        }
        let index = state
            .pending
            .partition_point(|entry| entry.deadline <= unix_ms);
        state.pending.insert(
            index,
            Entry {
                deadline: unix_ms,
                timer,
            },
        );
    }
    timers.ready.notify_one();
    1
}
/// # Safety
/// Same as worklets_rust_timers_push_at.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_timers_push(
    timers: *const WorkletsRustTimers,
    timer: WorkletsRustTimer,
    delay_ms: i64,
) -> i32 {
    unsafe { worklets_rust_timers_push_at(timers, timer, now_ms().saturating_add(delay_ms)) }
}
/// # Safety
/// Handle must remain live for the full blocking wait. Returned batch is owned.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_timers_wait(
    timers: *const WorkletsRustTimers,
) -> *mut WorkletsRustTimerBatch {
    let Some(timers) = (unsafe { timers.as_ref() }) else {
        return std::ptr::null_mut();
    };
    let mut state = timers.lock();
    loop {
        if state.stopped {
            return std::ptr::null_mut();
        }
        let now = now_ms();
        let count = state.pending.partition_point(|entry| entry.deadline <= now);
        if count > 0 {
            let pending = state.pending.drain(..count).collect();
            drop(state);
            return Box::into_raw(Box::new(WorkletsRustTimerBatch { pending }));
        }
        state = if let Some(first) = state.pending.front() {
            // i128 subtraction avoids signed overflow for extreme deadlines.
            // Capped relative waits cannot overflow platform absolute timeouts.
            let ms = (first.deadline as i128 - now as i128).clamp(1, 86_400_000) as u64;
            timers
                .ready
                .wait_timeout(state, Duration::from_millis(ms))
                .unwrap_or_else(|e| e.into_inner())
                .0
        } else {
            timers.ready.wait(state).unwrap_or_else(|e| e.into_inner())
        };
    }
}
/// # Safety
/// Exclusively borrowed live batch; writable disjoint out storage. See header.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_timer_batch_pop(
    batch: *mut WorkletsRustTimerBatch,
    out: *mut WorkletsRustTimer,
) -> i32 {
    if out.is_null() {
        return -1;
    }
    let Some(batch) = (unsafe { batch.as_mut() }) else {
        return -1;
    };
    let Some(entry) = batch.pending.pop_front() else {
        return 0;
    };
    unsafe { out.write(entry.timer.into_raw()) };
    1
}
/// # Safety
/// Owned batch released once, no concurrent borrows or reentrant batch access.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_timer_batch_release(batch: *mut WorkletsRustTimerBatch) {
    if !batch.is_null() {
        drop(unsafe { Box::from_raw(batch) });
    }
}
/// # Safety
/// Live handle throughout call including reentrant foreign drop callbacks.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_timers_stop(timers: *const WorkletsRustTimers) -> usize {
    let Some(timers) = (unsafe { timers.as_ref() }) else {
        return 0;
    };
    let pending = {
        let mut state = timers.lock();
        state.stopped = true;
        std::mem::take(&mut state.pending)
    };
    timers.ready.notify_all();
    let count = pending.len();
    drop(pending);
    count
}

/// # Safety
/// Live handle throughout call; null returns -1.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_timers_running(timers: *const WorkletsRustTimers) -> i32 {
    unsafe { timers.as_ref() }.map_or(-1, |timers| i32::from(!timers.lock().stopped))
}
