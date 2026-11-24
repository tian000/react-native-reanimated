use std::sync::{Arc, Barrier};
use std::thread;
use worklets_rust_runtime::*;

struct Network(usize);
impl Network {
    fn new() -> Self {
        Self(worklets_rust_networking_new() as usize)
    }
    fn ptr(&self) -> *mut WorkletsRustNetworking {
        self.0 as *mut WorkletsRustNetworking
    }
    fn insert(&self, socket: bool, runtime: u64) -> (u64, Record) {
        let mut id = 0;
        let record =
            unsafe { worklets_rust_networking_insert(self.ptr(), socket, runtime, &mut id) };
        (id, Record(record as usize))
    }
    fn owns(&self, socket: bool, id: u64, runtime: u64) -> bool {
        unsafe { worklets_rust_networking_owns(self.ptr(), socket, id, runtime) }
    }
    fn remove(&self, socket: bool, id: u64) {
        unsafe { worklets_rust_networking_remove(self.ptr(), socket, id) }
    }
    fn ids(&self, socket: bool, all: bool, runtime: u64) -> Vec<u64> {
        unsafe {
            let ids = worklets_rust_networking_ids(self.ptr(), socket, all, runtime);
            let result = (0..worklets_rust_network_ids_len(ids))
                .map(|i| worklets_rust_network_ids_get(ids, i))
                .collect();
            worklets_rust_network_ids_release(ids);
            result
        }
    }
}
impl Drop for Network {
    fn drop(&mut self) {
        unsafe { worklets_rust_networking_release(self.ptr()) }
    }
}
struct Record(usize);
impl Record {
    fn ptr(&self) -> *mut WorkletsRustNetworkRecord {
        self.0 as *mut WorkletsRustNetworkRecord
    }
    fn settle(&self) -> bool {
        unsafe { worklets_rust_network_record_settle(self.ptr()) }
    }
    fn settled(&self) -> bool {
        unsafe { worklets_rust_network_record_is_settled(self.ptr()) }
    }
}
impl Drop for Record {
    fn drop(&mut self) {
        unsafe { worklets_rust_network_record_release(self.ptr()) }
    }
}

#[test]
fn independent_ids_and_cross_runtime_ownership() {
    let network = Network::new();
    let (request, _r) = network.insert(false, 10);
    let (socket, _s) = network.insert(true, 20);
    assert_eq!((request, socket), (1, 1));
    assert!(network.owns(false, request, 10));
    assert!(!network.owns(false, request, 20));
    assert!(network.owns(true, socket, 20));
    network.remove(false, request);
    assert!(!network.owns(false, request, 10));
    assert!(network.owns(true, socket, 20));
}

#[test]
fn listener_record_survives_removal_and_registry_release_without_settlement() {
    let record = {
        let network = Network::new();
        let (id, record) = network.insert(false, 5);
        network.remove(false, id);
        assert!(!record.settled());
        record
    };
    assert!(!record.settled());
    assert!(record.settle());
    assert!(record.settled());
    assert!(!record.settle());
}

#[test]
fn registry_release_does_not_synthesize_completion() {
    let record = {
        let network = Network::new();
        network.insert(true, 5).1
    };
    assert!(!record.settled());
    assert!(record.settle());
}

#[test]
fn completion_abort_close_race_has_one_winner_after_removal() {
    for socket in [false, true] {
        let network = Arc::new(Network::new());
        let (id, record) = network.insert(socket, 5);
        let record = Arc::new(record);
        let barrier = Arc::new(Barrier::new(17));
        let workers: Vec<_> = (0..16)
            .map(|_| {
                let network = network.clone();
                let record = record.clone();
                let barrier = barrier.clone();
                thread::spawn(move || {
                    barrier.wait();
                    let won = record.settle();
                    if won {
                        network.remove(socket, id);
                    }
                    won as usize
                })
            })
            .collect();
        barrier.wait();
        assert_eq!(
            workers
                .into_iter()
                .map(|w| w.join().unwrap())
                .sum::<usize>(),
            1
        );
        assert!(record.settled());
        assert!(!network.owns(socket, id, 5));
    }
}

#[test]
fn abort_snapshot_reenters_removal_and_leaves_other_runtime_untouched() {
    let network = Network::new();
    let mut handles = Vec::new();
    for socket in [false, true] {
        for runtime in [5, 6, 5, 6] {
            handles.push(network.insert(socket, runtime).1);
        }
        let snapshot = network.ids(socket, false, 5);
        assert_eq!(snapshot, [1, 3]);
        for id in snapshot {
            // Models backend abort/close synchronously invoking unregister.
            network.remove(socket, id);
        }
        assert_eq!(network.ids(socket, true, 0), [2, 4]);
    }
    assert!(handles.iter().all(|record| !record.settled()));
}

#[test]
fn owned_snapshot_remains_valid_after_registry_release() {
    let ids = {
        let network = Network::new();
        let _record = network.insert(false, 8).1;
        unsafe { worklets_rust_networking_ids(network.ptr(), false, true, 0) }
    };
    unsafe {
        assert_eq!(worklets_rust_network_ids_len(ids), 1);
        assert_eq!(worklets_rust_network_ids_get(ids, 0), 1);
        worklets_rust_network_ids_release(ids);
    }
}

#[test]
fn concurrent_registration_snapshot_and_completion() {
    let network = Arc::new(Network::new());
    let workers: Vec<_> = (0..8)
        .map(|runtime| {
            let network = network.clone();
            thread::spawn(move || {
                let socket = runtime % 2 == 0;
                let mut ids = Vec::new();
                for _ in 0..300 {
                    let (id, record) = network.insert(socket, runtime);
                    assert!(network.owns(socket, id, runtime));
                    assert!(network.ids(socket, false, runtime).contains(&id));
                    assert!(record.settle());
                    network.remove(socket, id);
                    ids.push(id);
                }
                (socket, ids)
            })
        })
        .collect();
    let mut ids = [Vec::new(), Vec::new()];
    for worker in workers {
        let (socket, values) = worker.join().unwrap();
        ids[socket as usize].extend(values);
    }
    for mut values in ids {
        values.sort_unstable();
        assert_eq!(values, (1..=1200).collect::<Vec<_>>());
    }
    assert!(network.ids(false, true, 0).is_empty());
    assert!(network.ids(true, true, 0).is_empty());
}
