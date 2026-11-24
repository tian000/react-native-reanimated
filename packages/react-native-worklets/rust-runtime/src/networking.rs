//! Engine-independent request/socket ownership and exactly-once settlement.
use std::collections::BTreeMap;
use std::sync::atomic::{AtomicBool, AtomicU64, Ordering};
use std::sync::{Arc, Mutex};

struct Record {
    runtime_id: u64,
    settled: AtomicBool,
}
struct Table {
    next_id: AtomicU64,
    records: Mutex<BTreeMap<u64, Arc<Record>>>,
}
impl Table {
    fn new() -> Self {
        Self {
            next_id: AtomicU64::new(1),
            records: Mutex::new(BTreeMap::new()),
        }
    }
}
pub struct WorkletsRustNetworking {
    requests: Table,
    sockets: Table,
}
pub struct WorkletsRustNetworkRecord(Arc<Record>);
pub struct WorkletsRustNetworkIds(Vec<u64>);
impl WorkletsRustNetworking {
    fn table(&self, socket: bool) -> &Table {
        if socket {
            &self.sockets
        } else {
            &self.requests
        }
    }
}
#[unsafe(no_mangle)]
pub extern "C" fn worklets_rust_networking_new() -> *mut WorkletsRustNetworking {
    Box::into_raw(Box::new(WorkletsRustNetworking {
        requests: Table::new(),
        sockets: Table::new(),
    }))
}
/// # Safety
/// Exclusive live handle, no concurrent calls. Outstanding record handles may survive.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_networking_release(network: *mut WorkletsRustNetworking) {
    if !network.is_null() {
        drop(unsafe { Box::from_raw(network) });
    }
}
/// # Safety
/// Live network and writable `id`. Returns a separately owned record handle.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_networking_insert(
    network: *const WorkletsRustNetworking,
    socket: bool,
    runtime_id: u64,
    id: *mut u64,
) -> *mut WorkletsRustNetworkRecord {
    let table = unsafe { &*network }.table(socket);
    let next = table.next_id.fetch_add(1, Ordering::SeqCst);
    let record = Arc::new(Record {
        runtime_id,
        settled: AtomicBool::new(false),
    });
    let handle = Box::new(WorkletsRustNetworkRecord(record.clone()));
    table.records.lock().unwrap().insert(next, record);
    unsafe { *id = next };
    Box::into_raw(handle)
}
/// # Safety
/// Live network. Removal does not settle listener-held records.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_networking_remove(
    network: *const WorkletsRustNetworking,
    socket: bool,
    id: u64,
) {
    unsafe { &*network }
        .table(socket)
        .records
        .lock()
        .unwrap()
        .remove(&id);
}
/// # Safety
/// Live network; ownership check is a point-in-time snapshot, just like abort ID lists.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_networking_owns(
    network: *const WorkletsRustNetworking,
    socket: bool,
    id: u64,
    runtime_id: u64,
) -> bool {
    unsafe { &*network }
        .table(socket)
        .records
        .lock()
        .unwrap()
        .get(&id)
        .is_some_and(|record| record.runtime_id == runtime_id)
}
/// # Safety
/// Live network. Returned immutable snapshot is independently owned. No callbacks/locks escape.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_networking_ids(
    network: *const WorkletsRustNetworking,
    socket: bool,
    all: bool,
    runtime_id: u64,
) -> *mut WorkletsRustNetworkIds {
    let ids = unsafe { &*network }
        .table(socket)
        .records
        .lock()
        .unwrap()
        .iter()
        .filter_map(|(&id, record)| (all || record.runtime_id == runtime_id).then_some(id))
        .collect();
    Box::into_raw(Box::new(WorkletsRustNetworkIds(ids)))
}
/// # Safety
/// Live snapshot.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_network_ids_len(
    ids: *const WorkletsRustNetworkIds,
) -> usize {
    unsafe { &*ids }.0.len()
}
/// # Safety
/// Live snapshot, index strictly less than its length.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_network_ids_get(
    ids: *const WorkletsRustNetworkIds,
    index: usize,
) -> u64 {
    unsafe { &*ids }.0[index]
}
/// # Safety
/// Exclusive snapshot ownership, exactly once.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_network_ids_release(ids: *mut WorkletsRustNetworkIds) {
    if !ids.is_null() {
        drop(unsafe { Box::from_raw(ids) });
    }
}
/// # Safety
/// Exclusive record handle ownership, exactly once. Other threads must finish calls first.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_network_record_release(
    record: *mut WorkletsRustNetworkRecord,
) {
    if !record.is_null() {
        drop(unsafe { Box::from_raw(record) });
    }
}
/// # Safety
/// Live record; true exactly once across concurrent callers, even after registry removal/release.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_network_record_settle(
    record: *const WorkletsRustNetworkRecord,
) -> bool {
    !unsafe { &*record }.0.settled.swap(true, Ordering::SeqCst)
}
/// # Safety
/// Live record.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_network_record_is_settled(
    record: *const WorkletsRustNetworkRecord,
) -> bool {
    unsafe { &*record }.0.settled.load(Ordering::SeqCst)
}
