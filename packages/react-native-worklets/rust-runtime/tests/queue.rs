//! Exercises the exported ABI and foreign ownership, not a duplicate queue.
use std::mem::MaybeUninit;
use std::ptr;
use std::sync::atomic::{AtomicUsize, Ordering};
use std::sync::{Arc, Barrier, Mutex, mpsc};
use std::thread;
use std::time::Duration;
use worklets_rust_runtime::*;

const TIMEOUT: Duration = Duration::from_secs(10);

// Test-only ownership wrapper. The cookie represents a separately owned live
// handle; each worker receives a clone. No unsafe Send/Sync implementations.
struct Handle(usize);

impl Handle {
    fn new() -> Self {
        Self(worklets_rust_queue_new() as usize)
    }

    fn as_ptr(&self) -> *mut WorkletsRustQueue {
        self.0 as *mut WorkletsRustQueue
    }

    fn push(&self, job: WorkletsRustJob) -> i32 {
        unsafe { worklets_rust_queue_push(self.as_ptr(), job) }
    }

    fn pop(&self) -> Result<WorkletsRustJob, i32> {
        let mut output = MaybeUninit::uninit();
        let status = unsafe { worklets_rust_queue_pop(self.as_ptr(), output.as_mut_ptr()) };
        if status == 1 {
            Ok(unsafe { output.assume_init() })
        } else {
            Err(status)
        }
    }

    fn try_pop(&self) -> Result<WorkletsRustJob, i32> {
        let mut output = MaybeUninit::uninit();
        let status = unsafe { worklets_rust_queue_try_pop(self.as_ptr(), output.as_mut_ptr()) };
        if status == 1 {
            Ok(unsafe { output.assume_init() })
        } else {
            Err(status)
        }
    }

    fn abort(&self) -> usize {
        unsafe { worklets_rust_queue_abort_pending(self.as_ptr()) }
    }

    fn stop(&self) -> usize {
        unsafe { worklets_rust_queue_stop(self.as_ptr()) }
    }
}

impl Clone for Handle {
    fn clone(&self) -> Self {
        Self(unsafe { worklets_rust_queue_clone(self.as_ptr()) } as usize)
    }
}

impl Drop for Handle {
    fn drop(&mut self) {
        unsafe { worklets_rust_queue_release(self.as_ptr()) };
    }
}

struct ForeignJob {
    invoke: Option<Box<dyn FnOnce() + Send>>,
    destroy: Option<Box<dyn FnOnce() + Send>>,
}

unsafe extern "C" fn invoke_job(context: usize) {
    let job = unsafe { &mut *(context as *mut ForeignJob) };
    job.invoke.take().expect("at most one invocation")();
}

unsafe extern "C" fn drop_job(context: usize) {
    let mut job = unsafe { Box::from_raw(context as *mut ForeignJob) };
    job.destroy.take().unwrap()();
}

fn job(
    invoke: impl FnOnce() + Send + 'static,
    destroy: impl FnOnce() + Send + 'static,
) -> WorkletsRustJob {
    WorkletsRustJob {
        context: Box::into_raw(Box::new(ForeignJob {
            invoke: Some(Box::new(invoke)),
            destroy: Some(Box::new(destroy)),
        })) as usize,
        invoke: Some(invoke_job),
        drop: Some(drop_job),
    }
}

// Models the C++ owner after pop; Rust does not invoke or dispose the job.
fn run(job: WorkletsRustJob) {
    unsafe {
        job.invoke.unwrap()(job.context);
        job.drop.unwrap()(job.context);
    }
}

fn tracked_job(
    id: usize,
    invoked: &Arc<AtomicUsize>,
    dropped: &Arc<AtomicUsize>,
) -> WorkletsRustJob {
    let invoked = Arc::clone(invoked);
    let dropped = Arc::clone(dropped);
    job(
        move || {
            invoked.fetch_add(id, Ordering::SeqCst);
        },
        move || {
            dropped.fetch_add(1, Ordering::SeqCst);
        },
    )
}

#[test]
fn fifo_and_output_untouched_without_a_job() {
    let queue = Handle::new();
    let invocations = Arc::new(Mutex::new(Vec::new()));
    let dropped = Arc::new(AtomicUsize::new(0));
    for id in 0..100 {
        let invocations = Arc::clone(&invocations);
        let dropped = Arc::clone(&dropped);
        assert_eq!(
            queue.push(job(
                move || invocations.lock().unwrap().push(id),
                move || {
                    dropped.fetch_add(1, Ordering::SeqCst);
                },
            )),
            1
        );
    }
    for _ in 0..100 {
        run(queue.try_pop().unwrap());
    }
    assert_eq!(*invocations.lock().unwrap(), (0..100).collect::<Vec<_>>());
    assert_eq!(dropped.load(Ordering::SeqCst), 100);

    let mut sentinel = WorkletsRustJob {
        context: 123,
        invoke: None,
        drop: None,
    };
    unsafe {
        assert_eq!(
            worklets_rust_queue_try_pop(queue.as_ptr(), &mut sentinel),
            0
        );
        assert_eq!(sentinel.context, 123);
        queue.stop();
        assert_eq!(
            worklets_rust_queue_try_pop(queue.as_ptr(), &mut sentinel),
            2
        );
        assert_eq!(worklets_rust_queue_pop(queue.as_ptr(), &mut sentinel), 0);
        assert_eq!(sentinel.context, 123);
        assert!(sentinel.invoke.is_none());
        assert!(sentinel.drop.is_none());
    }
}

#[test]
fn blocking_pop_wakes_and_clone_outlives_original() {
    let queue = Handle::new();
    let worker_queue = queue.clone();
    let survivor = queue.clone();
    assert_ne!(queue.0, worker_queue.0);
    let (ready_tx, ready_rx) = mpsc::channel();
    let (done_tx, done_rx) = mpsc::channel();
    let worker = thread::spawn(move || {
        ready_tx.send(()).unwrap();
        run(worker_queue.pop().unwrap());
        done_tx.send(()).unwrap();
        assert_eq!(worker_queue.pop().err(), Some(0));
    });
    ready_rx.recv_timeout(TIMEOUT).unwrap();
    assert!(done_rx.recv_timeout(Duration::from_millis(30)).is_err());
    drop(queue);
    let invoked = Arc::new(AtomicUsize::new(0));
    let dropped = Arc::new(AtomicUsize::new(0));
    assert_eq!(survivor.push(tracked_job(1, &invoked, &dropped)), 1);
    done_rx.recv_timeout(TIMEOUT).unwrap();
    survivor.stop();
    worker.join().unwrap();
    assert_eq!(invoked.load(Ordering::SeqCst), 1);
    assert_eq!(dropped.load(Ordering::SeqCst), 1);
}

#[test]
fn stop_wakes_all_waiters_and_is_idempotent() {
    let queue = Handle::new();
    let barrier = Arc::new(Barrier::new(5));
    let (done_tx, done_rx) = mpsc::channel();
    let workers: Vec<_> = (0..4)
        .map(|_| {
            let queue = queue.clone();
            let barrier = Arc::clone(&barrier);
            let done_tx = done_tx.clone();
            thread::spawn(move || {
                barrier.wait();
                done_tx.send(queue.pop().err()).unwrap();
            })
        })
        .collect();
    barrier.wait();
    assert!(done_rx.recv_timeout(Duration::from_millis(30)).is_err());
    assert_eq!(queue.stop(), 0);
    assert_eq!(queue.stop(), 0);
    for _ in 0..4 {
        assert_eq!(done_rx.recv_timeout(TIMEOUT).unwrap(), Some(0));
    }
    for worker in workers {
        worker.join().unwrap();
    }
}

#[test]
fn abort_stop_and_rejection_drop_exactly_once_on_caller() {
    let queue = Handle::new();
    let invoked = Arc::new(AtomicUsize::new(0));
    let dropped = Arc::new(AtomicUsize::new(0));
    let drop_threads = Arc::new(Mutex::new(Vec::new()));
    let submit = || {
        let invoked = Arc::clone(&invoked);
        let dropped = Arc::clone(&dropped);
        let drop_threads = Arc::clone(&drop_threads);
        queue.push(job(
            move || {
                invoked.fetch_add(1, Ordering::SeqCst);
            },
            move || {
                dropped.fetch_add(1, Ordering::SeqCst);
                drop_threads.lock().unwrap().push(thread::current().id());
            },
        ))
    };
    for _ in 0..4 {
        assert_eq!(submit(), 1);
    }
    let claimed = queue.pop().unwrap();
    assert_eq!(queue.abort(), 3);
    assert_eq!(queue.abort(), 0);
    assert_eq!(dropped.load(Ordering::SeqCst), 3);
    assert_eq!(submit(), 1); // abort leaves queue open.
    assert_eq!(queue.stop(), 1);
    assert_eq!(submit(), 0); // stopped push still consumes and drops.
    assert_eq!(queue.stop(), 0);
    run(claimed); // stop cannot cancel a job already owned by the worker.
    assert_eq!(invoked.load(Ordering::SeqCst), 1);
    assert_eq!(dropped.load(Ordering::SeqCst), 6);
    assert!(
        drop_threads
            .lock()
            .unwrap()
            .iter()
            .all(|id| *id == thread::current().id())
    );
}

#[test]
fn final_release_drops_pending_jobs_only_after_last_handle() {
    let first = Handle::new();
    let last = first.clone();
    let invoked = Arc::new(AtomicUsize::new(0));
    let dropped = Arc::new(AtomicUsize::new(0));
    for _ in 0..10 {
        first.push(tracked_job(1, &invoked, &dropped));
    }
    drop(first);
    assert_eq!(dropped.load(Ordering::SeqCst), 0);
    drop(last);
    assert_eq!(dropped.load(Ordering::SeqCst), 10);
    assert_eq!(invoked.load(Ordering::SeqCst), 0);
}

#[test]
fn invoked_job_can_reenter_push() {
    let queue = Handle::new();
    let reentrant = queue.clone();
    let invoked = Arc::new(AtomicUsize::new(0));
    let dropped = Arc::new(AtomicUsize::new(0));
    let nested = tracked_job(1, &invoked, &dropped);
    queue.push(job(move || assert_eq!(reentrant.push(nested), 1), || {}));
    run(queue.pop().unwrap());
    run(queue.pop().unwrap());
    assert_eq!(invoked.load(Ordering::SeqCst), 1);
    assert_eq!(dropped.load(Ordering::SeqCst), 1);
}

#[test]
fn cancellation_destructor_can_push_without_lock_and_new_job_survives_abort() {
    let queue = Handle::new();
    let worker_queue = queue.clone();
    let invoked = Arc::new(AtomicUsize::new(0));
    let dropped = Arc::new(AtomicUsize::new(0));
    let nested = tracked_job(1, &invoked, &dropped);
    let reentrant = queue.clone();
    queue.push(job(
        || panic!("cancelled job must not be invoked"),
        move || assert_eq!(reentrant.push(nested), 1),
    ));
    let (done_tx, done_rx) = mpsc::channel();
    let worker = thread::spawn(move || {
        assert_eq!(worker_queue.abort(), 1);
        done_tx.send(()).unwrap();
    });
    done_rx.recv_timeout(TIMEOUT).unwrap();
    worker.join().unwrap();
    run(queue.pop().unwrap());
    assert_eq!(invoked.load(Ordering::SeqCst), 1);
    assert_eq!(dropped.load(Ordering::SeqCst), 1);
}

#[test]
fn stop_destructor_can_reenter_stop_and_push_rejection() {
    let queue = Handle::new();
    let worker_queue = queue.clone();
    let invoked = Arc::new(AtomicUsize::new(0));
    let dropped = Arc::new(AtomicUsize::new(0));
    let nested = tracked_job(1, &invoked, &dropped);
    let reentrant = queue.clone();
    queue.push(job(
        || panic!("cancelled job must not be invoked"),
        move || {
            assert_eq!(reentrant.stop(), 0);
            assert_eq!(reentrant.abort(), 0);
            assert_eq!(reentrant.push(nested), 0);
        },
    ));
    let (done_tx, done_rx) = mpsc::channel();
    let worker = thread::spawn(move || done_tx.send(worker_queue.stop()).unwrap());
    assert_eq!(done_rx.recv_timeout(TIMEOUT).unwrap(), 1);
    worker.join().unwrap();
    assert_eq!(invoked.load(Ordering::SeqCst), 0);
    assert_eq!(dropped.load(Ordering::SeqCst), 1);
}

#[test]
fn rejected_job_destructor_can_reenter_queue() {
    let queue = Handle::new();
    queue.stop();
    let reentrant = queue.clone();
    let (done_tx, done_rx) = mpsc::channel();
    let worker = thread::spawn(move || {
        assert_eq!(
            queue.push(job(|| {}, move || assert_eq!(reentrant.stop(), 0))),
            0
        );
        done_tx.send(()).unwrap();
    });
    done_rx.recv_timeout(TIMEOUT).unwrap();
    worker.join().unwrap();
}

#[test]
fn concurrent_producers_preserve_each_producers_fifo() {
    const PRODUCERS: usize = 6;
    const PER_PRODUCER: usize = 1_000;
    let queue = Handle::new();
    let worker_queue = queue.clone();
    let observed = Arc::new(Mutex::new(vec![Vec::new(); PRODUCERS]));
    let dropped = Arc::new(AtomicUsize::new(0));
    let barrier = Arc::new(Barrier::new(PRODUCERS + 1));
    let (done_tx, done_rx) = mpsc::channel();
    let worker = thread::spawn(move || {
        for _ in 0..PRODUCERS * PER_PRODUCER {
            run(worker_queue.pop().unwrap());
        }
        done_tx.send(()).unwrap();
    });
    let producers: Vec<_> = (0..PRODUCERS)
        .map(|producer| {
            let queue = queue.clone();
            let observed = Arc::clone(&observed);
            let dropped = Arc::clone(&dropped);
            let barrier = Arc::clone(&barrier);
            thread::spawn(move || {
                barrier.wait();
                for sequence in 0..PER_PRODUCER {
                    let observed = Arc::clone(&observed);
                    let dropped = Arc::clone(&dropped);
                    assert_eq!(
                        queue.push(job(
                            move || observed.lock().unwrap()[producer].push(sequence),
                            move || {
                                dropped.fetch_add(1, Ordering::SeqCst);
                            },
                        )),
                        1
                    );
                }
            })
        })
        .collect();
    barrier.wait();
    for producer in producers {
        producer.join().unwrap();
    }
    done_rx.recv_timeout(TIMEOUT).unwrap();
    worker.join().unwrap();
    for sequence in observed.lock().unwrap().iter() {
        assert_eq!(*sequence, (0..PER_PRODUCER).collect::<Vec<_>>());
    }
    assert_eq!(dropped.load(Ordering::SeqCst), PRODUCERS * PER_PRODUCER);
}

#[test]
fn concurrent_push_pop_abort_and_stop_have_exactly_one_drop_per_job() {
    const PRODUCERS: usize = 4;
    const JOBS: usize = 1_000;
    let queue = Handle::new();
    let drops: Arc<Vec<AtomicUsize>> =
        Arc::new((0..PRODUCERS * JOBS).map(|_| AtomicUsize::new(0)).collect());
    let invokes: Arc<Vec<AtomicUsize>> =
        Arc::new((0..PRODUCERS * JOBS).map(|_| AtomicUsize::new(0)).collect());
    let barrier = Arc::new(Barrier::new(PRODUCERS + 2));
    let (done_tx, done_rx) = mpsc::channel();
    let worker_queue = queue.clone();
    let worker = thread::spawn(move || {
        while let Ok(job) = worker_queue.pop() {
            run(job);
        }
        done_tx.send(()).unwrap();
    });
    let canceller_queue = queue.clone();
    let canceller_barrier = Arc::clone(&barrier);
    let canceller = thread::spawn(move || {
        canceller_barrier.wait();
        for _ in 0..100 {
            canceller_queue.abort();
            thread::yield_now();
        }
        canceller_queue.stop();
    });
    let producers: Vec<_> = (0..PRODUCERS)
        .map(|producer| {
            let queue = queue.clone();
            let barrier = Arc::clone(&barrier);
            let drops = Arc::clone(&drops);
            let invokes = Arc::clone(&invokes);
            thread::spawn(move || {
                barrier.wait();
                for offset in 0..JOBS {
                    let id = producer * JOBS + offset;
                    let drops = Arc::clone(&drops);
                    let invokes = Arc::clone(&invokes);
                    let status = queue.push(job(
                        move || {
                            invokes[id].fetch_add(1, Ordering::SeqCst);
                        },
                        move || {
                            drops[id].fetch_add(1, Ordering::SeqCst);
                        },
                    ));
                    assert!(status == 0 || status == 1);
                }
            })
        })
        .collect();
    barrier.wait();
    for producer in producers {
        producer.join().unwrap();
    }
    canceller.join().unwrap();
    done_rx.recv_timeout(TIMEOUT).unwrap();
    worker.join().unwrap();
    drop(queue);
    assert!(drops.iter().all(|count| count.load(Ordering::SeqCst) == 1));
    assert!(
        invokes
            .iter()
            .all(|count| count.load(Ordering::SeqCst) <= 1)
    );
}

#[test]
fn invalid_arguments_have_documented_ownership_and_no_output_side_effects() {
    let queue = Handle::new();
    let invoked = Arc::new(AtomicUsize::new(0));
    let dropped = Arc::new(AtomicUsize::new(0));
    unsafe {
        // A valid job is consumed even if the queue argument is invalid.
        assert_eq!(
            worklets_rust_queue_push(ptr::null(), tracked_job(1, &invoked, &dropped)),
            -1
        );
        assert_eq!(dropped.load(Ordering::SeqCst), 1);
        // An invalid callback pair does not transfer ownership.
        let original = tracked_job(1, &invoked, &dropped);
        let invalid = WorkletsRustJob {
            invoke: None,
            ..original
        };
        assert_eq!(queue.push(invalid), -1);
        assert_eq!(dropped.load(Ordering::SeqCst), 1);
        original.drop.unwrap()(original.context);
        assert_eq!(dropped.load(Ordering::SeqCst), 2);
        assert_eq!(worklets_rust_queue_pop(queue.as_ptr(), ptr::null_mut()), -1);
        assert_eq!(worklets_rust_queue_pop(ptr::null(), ptr::null_mut()), -1);
        assert_eq!(
            worklets_rust_queue_try_pop(ptr::null(), ptr::null_mut()),
            -1
        );
        assert!(worklets_rust_queue_clone(ptr::null()).is_null());
        assert_eq!(worklets_rust_queue_stop(ptr::null()), 0);
        assert_eq!(worklets_rust_queue_abort_pending(ptr::null()), 0);
        worklets_rust_queue_release(ptr::null_mut());
    }
    assert_eq!(invoked.load(Ordering::SeqCst), 0);
}
