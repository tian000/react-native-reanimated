//! Typed ordinary serialized DAG. Native edges own Arc<WorkletsRustNodeData>, foreign edges
//! preserve identity-sensitive C++ facades. No Rust-visible JSI or engine handles.
use std::{ptr, slice, sync::Arc};
#[repr(C)]
#[derive(Clone, Copy)]
pub struct WorkletsRustNodeText {
    pub data: *const u8,
    pub len: usize,
}
#[repr(C)]
#[derive(Clone, Copy)]
pub struct WorkletsRustNodeEdge {
    pub node: *const WorkletsRustNode,
    pub context: usize,
    pub drop: Option<unsafe extern "C" fn(usize)>,
}
#[repr(C)]
#[derive(Clone, Copy, Default)]
pub struct WorkletsRustNodeView {
    pub kind: u32,
    pub bits: u64,
    pub aux1: usize,
    pub aux2: usize,
    pub present: u64,
}
struct Foreign {
    context: usize,
    drop: unsafe extern "C" fn(usize),
}
impl Drop for Foreign {
    fn drop(&mut self) {
        unsafe { (self.drop)(self.context) };
    }
}
enum Edge {
    Native(Arc<WorkletsRustNodeData>),
    Foreign(Arc<Foreign>),
}
enum BigInt {
    Int64(u64),
    Decimal(Vec<u8>),
}
struct BytesMetadata {
    name: Vec<u8>,
    offset: usize,
    length: usize,
}
enum Payload {
    Undefined,
    Null,
    Boolean(bool),
    Number(u64),
    BigInt(BigInt),
    String(Vec<u8>),
    Object {
        keys: Vec<Vec<u8>>,
        children: Vec<Edge>,
    },
    Array(Vec<Edge>),
    Map(Vec<Edge>),
    Set(Vec<Edge>),
    Bytes {
        bytes: Vec<u8>,
        metadata: Option<BytesMetadata>,
    },
    RegExp {
        pattern: Vec<u8>,
        flags: Vec<u8>,
    },
    Error {
        name: Vec<u8>,
        message: Vec<u8>,
        stack: Option<Vec<u8>>,
    },
}
pub struct WorkletsRustNodeData {
    payload: Payload,
    detachable: bool,
}
impl WorkletsRustNodeData {
    fn edges(&self) -> &[Edge] {
        match &self.payload {
            Payload::Object { children, .. }
            | Payload::Array(children)
            | Payload::Map(children)
            | Payload::Set(children) => children,
            _ => &[],
        }
    }
    fn take_edges(&mut self) -> Vec<Edge> {
        match &mut self.payload {
            Payload::Object { children, .. }
            | Payload::Array(children)
            | Payload::Map(children)
            | Payload::Set(children) => std::mem::take(children),
            _ => Vec::new(),
        }
    }
    fn view(&self) -> WorkletsRustNodeView {
        let mut v = WorkletsRustNodeView {
            present: u64::MAX,
            ..Default::default()
        };
        match &self.payload {
            Payload::Undefined => v.kind = 0,
            Payload::Null => v.kind = 1,
            Payload::Boolean(b) => {
                v.kind = 2;
                v.bits = u64::from(*b);
            }
            Payload::Number(bits) => {
                v.kind = 3;
                v.bits = *bits;
            }
            Payload::BigInt(BigInt::Int64(bits)) => {
                v.kind = 4;
                v.bits = *bits;
                v.aux1 = 1;
            }
            Payload::BigInt(BigInt::Decimal(_)) => v.kind = 4,
            Payload::String(_) => v.kind = 5,
            Payload::Object { .. } => v.kind = 6,
            Payload::Array(_) => v.kind = 7,
            Payload::Map(_) => v.kind = 8,
            Payload::Set(_) => v.kind = 9,
            Payload::Bytes { metadata, .. } => {
                v.kind = 10;
                v.present = 1;
                if let Some(m) = metadata {
                    v.present |= 2;
                    v.aux1 = m.offset;
                    v.aux2 = m.length;
                }
            }
            Payload::RegExp { .. } => v.kind = 11,
            Payload::Error { stack, .. } => {
                v.kind = 12;
                v.present = if stack.is_some() { 7 } else { 3 };
            }
        }
        v
    }
    fn text(&self, index: usize) -> Result<Option<&[u8]>, ()> {
        let bytes = match (&self.payload, index) {
            (Payload::BigInt(BigInt::Decimal(text)) | Payload::String(text), 0) => {
                Some(text.as_slice())
            }
            (Payload::Object { keys, .. }, i) => {
                return keys.get(i).map(|k| Some(k.as_slice())).ok_or(());
            }
            (Payload::Bytes { bytes, .. }, 0) => Some(bytes.as_slice()),
            (Payload::Bytes { metadata, .. }, 1) => metadata.as_ref().map(|m| m.name.as_slice()),
            (Payload::RegExp { pattern, .. }, 0) => Some(pattern.as_slice()),
            (Payload::RegExp { flags, .. }, 1) => Some(flags.as_slice()),
            (Payload::Error { name, .. }, 0) => Some(name.as_slice()),
            (Payload::Error { message, .. }, 1) => Some(message.as_slice()),
            (Payload::Error { stack, .. }, 2) => stack.as_deref(),
            _ => return Err(()),
        };
        Ok(bytes)
    }
}
impl Drop for WorkletsRustNodeData {
    fn drop(&mut self) {
        // Each exclusively owned child is emptied BEFORE its destructor runs.
        // Arc::into_inner also handles concurrent/shared DAG release without the
        // try_unwrap-then-drop race that could recurse through the last shared Arc.
        let mut pending = self.take_edges();
        pending.reverse();
        while let Some(edge) = pending.pop() {
            match edge {
                Edge::Native(child) => {
                    if let Some(mut child) = Arc::into_inner(child) {
                        let edges = child.take_edges();
                        pending.extend(edges.into_iter().rev());
                    }
                }
                Edge::Foreign(child) => drop(child),
            }
        }
    }
}
// Opaque C type only: each owned pointer represents one Arc strong reference.
// Independently owned handles may have identical pointer values.
pub struct WorkletsRustNode {
    _private: [u8; 0],
}
fn handle(node: Arc<WorkletsRustNodeData>) -> *mut WorkletsRustNode {
    Arc::into_raw(node).cast_mut().cast()
}
/// # Safety
/// The caller pins an existing strong reference throughout this operation.
unsafe fn clone_arc(node: *const WorkletsRustNode) -> Arc<WorkletsRustNodeData> {
    let data = node.cast::<WorkletsRustNodeData>();
    unsafe {
        Arc::increment_strong_count(data);
        Arc::from_raw(data)
    }
}
/// # Safety
/// Typed inputs must address their declared readable/aligned arrays. Native
/// handles live for call; foreign cookie ownership transfers only on success.
/// Drop callbacks must not unwind and must satisfy foreign thread affinity.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_node_new(
    view: WorkletsRustNodeView,
    texts: *const WorkletsRustNodeText,
    text_count: usize,
    edges: *const WorkletsRustNodeEdge,
    edge_count: usize,
) -> *mut WorkletsRustNode {
    if (texts.is_null() && text_count != 0)
        || (edges.is_null() && edge_count != 0)
        || text_count > isize::MAX as usize / size_of::<WorkletsRustNodeText>()
        || edge_count > isize::MAX as usize / size_of::<WorkletsRustNodeEdge>()
    {
        return ptr::null_mut();
    }
    let texts = if text_count == 0 {
        &[]
    } else {
        unsafe { slice::from_raw_parts(texts, text_count) }
    };
    let edges = if edge_count == 0 {
        &[]
    } else {
        unsafe { slice::from_raw_parts(edges, edge_count) }
    };
    if texts
        .iter()
        .any(|t| (t.data.is_null() && t.len != 0) || t.len > isize::MAX as usize)
        || edges.iter().any(|e| {
            if e.node.is_null() {
                e.drop.is_none()
            } else {
                e.drop.is_some() || e.context != 0
            }
        })
    {
        return ptr::null_mut();
    }
    let schema = match view.kind {
        0 | 1 | 3 => text_count == 0 && edge_count == 0,
        2 => view.bits <= 1 && text_count == 0 && edge_count == 0,
        4 => {
            edge_count == 0
                && ((view.aux1 == 1 && text_count == 0) || (view.aux1 == 0 && text_count == 1))
        }
        5 => text_count == 1 && edge_count == 0,
        6 => text_count == edge_count,
        7 | 9 => text_count == 0,
        8 => text_count == 0 && edge_count % 2 == 0,
        10 => edge_count == 0 && text_count == if view.present & 2 != 0 { 2 } else { 1 },
        11 => edge_count == 0 && text_count == 2,
        12 => edge_count == 0 && text_count == 3,
        _ => false,
    };
    if !schema {
        return ptr::null_mut();
    }
    let mut texts = texts
        .iter()
        .map(|t| {
            if t.len == 0 {
                Vec::new()
            } else {
                unsafe { slice::from_raw_parts(t.data, t.len) }.to_vec()
            }
        })
        .collect::<Vec<_>>()
        .into_iter();
    // Validation is complete; no recoverable failure after cookie consumption.
    let children = edges
        .iter()
        .map(|edge| {
            if edge.node.is_null() {
                Edge::Foreign(Arc::new(Foreign {
                    context: edge.context,
                    drop: edge.drop.expect("validated"),
                }))
            } else {
                Edge::Native(unsafe { clone_arc(edge.node) })
            }
        })
        .collect::<Vec<_>>();
    let detachable = children.iter().all(|edge| match edge {
        Edge::Native(n) => n.detachable,
        Edge::Foreign(_) => false,
    });
    let payload = match view.kind {
        0 => Payload::Undefined,
        1 => Payload::Null,
        2 => Payload::Boolean(view.bits != 0),
        3 => Payload::Number(view.bits),
        4 => Payload::BigInt(if view.aux1 == 1 {
            BigInt::Int64(view.bits)
        } else {
            BigInt::Decimal(texts.next().unwrap())
        }),
        5 => Payload::String(texts.next().unwrap()),
        6 => Payload::Object {
            keys: texts.collect(),
            children,
        },
        7 => Payload::Array(children),
        8 => Payload::Map(children),
        9 => Payload::Set(children),
        10 => {
            let bytes = texts.next().unwrap();
            let metadata = if view.present & 2 != 0 {
                Some(BytesMetadata {
                    name: texts.next().unwrap(),
                    offset: view.aux1,
                    length: view.aux2,
                })
            } else {
                None
            };
            Payload::Bytes { bytes, metadata }
        }
        11 => Payload::RegExp {
            pattern: texts.next().unwrap(),
            flags: texts.next().unwrap(),
        },
        12 => Payload::Error {
            name: texts.next().unwrap(),
            message: texts.next().unwrap(),
            stack: if view.present & 4 != 0 {
                Some(texts.next().unwrap())
            } else {
                None
            },
        },
        _ => unreachable!(),
    };
    handle(Arc::new(WorkletsRustNodeData {
        payload,
        detachable,
    }))
}
/// # Safety
/// Non-null node must remain live for this call.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_node_clone(
    node: *const WorkletsRustNode,
) -> *mut WorkletsRustNode {
    if node.is_null() {
        ptr::null_mut()
    } else {
        handle(unsafe { clone_arc(node) })
    }
}
/// # Safety
/// Non-null node must be one owned live handle, released once, with no calls
/// borrowing this handle. Foreign cleanup may run on the releasing thread.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_node_release(node: *mut WorkletsRustNode) {
    if !node.is_null() {
        drop(unsafe { Arc::from_raw(node.cast::<WorkletsRustNodeData>()) });
    }
}
/// # Safety
/// Non-null node must be live during call.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_node_detachable(node: *const WorkletsRustNode) -> i32 {
    unsafe { node.cast::<WorkletsRustNodeData>().as_ref() }.is_some_and(|n| n.detachable) as i32
}
/// # Safety
/// Live node and writable aligned output; no output aliasing graph storage.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_node_view(
    node: *const WorkletsRustNode,
    out: *mut WorkletsRustNodeView,
) -> i32 {
    let Some(node) = (unsafe { node.cast::<WorkletsRustNodeData>().as_ref() }) else {
        return -1;
    };
    if out.is_null() {
        return -1;
    }
    unsafe {
        out.write(node.view());
    }
    1
}
/// # Safety
/// Non-null node must be live during call.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_node_len(node: *const WorkletsRustNode) -> usize {
    unsafe { node.cast::<WorkletsRustNodeData>().as_ref() }.map_or(0, |n| n.edges().len())
}
/// # Safety
/// Live node, writable aligned output; borrowed text must not outlive node.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_node_text(
    node: *const WorkletsRustNode,
    index: usize,
    out: *mut WorkletsRustNodeText,
) -> i32 {
    let Some(node) = (unsafe { node.cast::<WorkletsRustNodeData>().as_ref() }) else {
        return -1;
    };
    if out.is_null() {
        return -1;
    }
    match node.text(index) {
        Ok(Some(t)) => {
            unsafe {
                out.write(WorkletsRustNodeText {
                    data: t.as_ptr(),
                    len: t.len(),
                });
            }
            1
        }
        Ok(None) => 0,
        Err(()) => -1,
    }
}
/// # Safety
/// Non-null node live during call; returned non-null child is independently owned.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_node_child_node(
    node: *const WorkletsRustNode,
    index: usize,
) -> *mut WorkletsRustNode {
    let Some(node) = (unsafe { node.cast::<WorkletsRustNodeData>().as_ref() }) else {
        return ptr::null_mut();
    };
    match node.edges().get(index) {
        Some(Edge::Native(n)) => handle(Arc::clone(n)),
        _ => ptr::null_mut(),
    }
}
/// # Safety
/// Live node, writable aligned out; borrowed foreign cookie cannot outlive node.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_node_child_foreign(
    node: *const WorkletsRustNode,
    index: usize,
    out: *mut usize,
) -> i32 {
    let Some(node) = (unsafe { node.cast::<WorkletsRustNodeData>().as_ref() }) else {
        return -1;
    };
    if out.is_null() {
        return -1;
    }
    match node.edges().get(index) {
        Some(Edge::Foreign(f)) => {
            unsafe {
                out.write(f.context);
            }
            1
        }
        Some(Edge::Native(_)) => 0,
        None => -1,
    }
}

// Borrowed traversal never allocates a handle. All data refs are pinned by a
// live owning root handle (or ancestor) for the complete traversal.
/// # Safety
/// Non-null node must remain live throughout use of returned borrowed data.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_node_borrow(
    node: *const WorkletsRustNode,
) -> *const WorkletsRustNodeData {
    node.cast::<WorkletsRustNodeData>()
}
/// # Safety
/// Data must be pinned by a live ancestor/root; writable aligned out, no alias.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_node_data_view(
    data: *const WorkletsRustNodeData,
    out: *mut WorkletsRustNodeView,
) -> i32 {
    let Some(data) = (unsafe { data.as_ref() }) else {
        return -1;
    };
    if out.is_null() {
        return -1;
    }
    unsafe {
        out.write(data.view());
    }
    1
}
/// # Safety
/// Data must be pinned by a live ancestor/root during call.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_node_data_len(data: *const WorkletsRustNodeData) -> usize {
    unsafe { data.as_ref() }.map_or(0, |n| n.edges().len())
}
/// # Safety
/// Data must be pinned while returned text is used; out writable and aligned.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_node_data_text(
    data: *const WorkletsRustNodeData,
    index: usize,
    out: *mut WorkletsRustNodeText,
) -> i32 {
    let Some(data) = (unsafe { data.as_ref() }) else {
        return -1;
    };
    if out.is_null() {
        return -1;
    }
    match data.text(index) {
        Ok(Some(t)) => {
            unsafe {
                out.write(WorkletsRustNodeText {
                    data: t.as_ptr(),
                    len: t.len(),
                });
            }
            1
        }
        Ok(None) => 0,
        Err(()) => -1,
    }
}
/// # Safety
/// Data and returned child remain pinned by a live ancestor/root throughout use.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_node_data_child(
    data: *const WorkletsRustNodeData,
    index: usize,
) -> *const WorkletsRustNodeData {
    let Some(data) = (unsafe { data.as_ref() }) else {
        return ptr::null();
    };
    match data.edges().get(index) {
        Some(Edge::Native(n)) => Arc::as_ptr(n),
        _ => ptr::null(),
    }
}
/// # Safety
/// Data must be pinned through use of borrowed cookie. Out writable/aligned.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_node_data_foreign(
    data: *const WorkletsRustNodeData,
    index: usize,
    out: *mut usize,
) -> i32 {
    let Some(data) = (unsafe { data.as_ref() }) else {
        return -1;
    };
    if out.is_null() {
        return -1;
    }
    match data.edges().get(index) {
        Some(Edge::Foreign(f)) => {
            unsafe {
                out.write(f.context);
            }
            1
        }
        Some(Edge::Native(_)) => 0,
        None => -1,
    }
}

// Capture arenas use indices while building, never addresses into growable
// buffers. Once sealed, references into the buffers remain valid until the last
// independently owned arena reference is released.
use std::{
    collections::HashMap,
    sync::{Mutex, OnceLock},
};

#[repr(C)]
#[derive(Clone, Copy, Debug)]
pub struct WorkletsRustArenaNode {
    pub arena: *mut WorkletsRustArena,
    pub index: usize,
}
impl WorkletsRustArenaNode {
    fn null() -> Self {
        Self {
            arena: ptr::null_mut(),
            index: 0,
        }
    }
}
#[repr(C)]
#[derive(Clone, Copy)]
pub struct WorkletsRustArenaEdge {
    pub node: WorkletsRustArenaNode,
    pub context: usize,
    pub drop: Option<unsafe extern "C" fn(usize)>,
}
#[derive(Clone, Copy)]
struct ArenaRange {
    start: u32,
    len: u32,
}
impl ArenaRange {
    fn at(self, index: usize) -> Option<usize> {
        (index < self.len as usize).then(|| self.start as usize + index)
    }
}
#[derive(Clone, Copy)]
struct ArenaText {
    start: usize,
    len: usize,
}
// Validated schemas have either texts or edges; objects have equal counts.
// Keep one count without narrowing any accepted range. This private record
// never crosses FFI; repr(C) fixes its field order without packed accesses.
// Only typed byte buffers use the separate offset/length metadata table.
#[repr(C)]
struct ArenaRecord {
    bits: u64,
    text_start: u32,
    edge_start: u32,
    count: u32,
    kind: u8,
    present: u8,
    detachable: bool,
}
impl ArenaRecord {
    fn texts(&self) -> ArenaRange {
        ArenaRange {
            start: self.text_start,
            len: if matches!(self.kind, 4..=6 | 10..=12) {
                self.count
            } else {
                0
            },
        }
    }
    fn edges(&self) -> ArenaRange {
        ArenaRange {
            start: self.edge_start,
            len: if matches!(self.kind, 6..=9) {
                self.count
            } else {
                0
            },
        }
    }
}
const _: () = assert!(size_of::<ArenaRecord>() == 24);
const _: () = assert!(size_of::<ArenaEdge>() == 8);
const LOCAL_ARENA: u32 = u32::MAX;
const FOREIGN_ARENA: u32 = u32::MAX - 1;
#[derive(Clone, Copy)]
struct ArenaEdge {
    target: u32,
    index: u32,
}
#[derive(Default)]
struct ArenaBuffers {
    nodes: Vec<ArenaRecord>,
    edges: Vec<ArenaEdge>,
    texts: Vec<ArenaText>,
    bytes: Vec<u8>,
    byte_metadata: Vec<(usize, usize)>,
    imports: Vec<Arc<WorkletsRustArena>>,
    import_indices: HashMap<usize, u32>,
    foreign: Vec<Foreign>,
}
pub struct WorkletsRustArena {
    building: Mutex<Option<ArenaBuffers>>,
    frozen: OnceLock<ArenaBuffers>,
}
// These are real, permanently live owner objects, never fabricated pointers.
// Their addresses tag scalar/empty descriptors; mutexes/buffers are NEVER used.
// An immediate owns no Arc reference, and index carries the exact payload bits.
// usize conversion is checked: 32-bit targets fall back for wider payloads.
const IMMEDIATE_KINDS: [u32; 7] = [0, 1, 2, 3, 4, 6, 7];
static IMMEDIATE_OWNERS: [WorkletsRustArena; 7] = [const {
    WorkletsRustArena {
        building: Mutex::new(None),
        frozen: OnceLock::new(),
    }
}; 7];
fn immediate_kind(arena: *mut WorkletsRustArena) -> Option<u32> {
    // Inspect addresses only; never manufacture a pointer or dereference a tag.
    // Ordinary arenas take one range-check branch instead of seven tag probes.
    let offset = arena.addr().wrapping_sub(IMMEDIATE_OWNERS.as_ptr().addr());
    (offset < size_of_val(&IMMEDIATE_OWNERS) && offset % size_of::<WorkletsRustArena>() == 0)
        .then(|| IMMEDIATE_KINDS[offset / size_of::<WorkletsRustArena>()])
}
fn immediate_view(node: WorkletsRustArenaNode) -> Option<WorkletsRustNodeView> {
    let kind = immediate_kind(node.arena)?;
    if ((kind <= 1 || kind == 6 || kind == 7) && node.index != 0) || (kind == 2 && node.index > 1) {
        return None;
    }
    Some(WorkletsRustNodeView {
        kind,
        bits: node.index as u64,
        aux1: usize::from(kind == 4),
        aux2: 0,
        present: u64::MAX,
    })
}
/// Allocation-free scalars and canonical empty ordinary objects/arrays. The
/// caller must establish zero texts/edges for empties. Unsupported kinds,
/// noncanonical empty metadata or payloads wider than usize return 0; invalid
/// boolean/out returns -1. Out changes ONLY on success.
/// # Safety
/// Out is writable/aligned for one descriptor.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_arena_node_immediate(
    view: WorkletsRustNodeView,
    out: *mut WorkletsRustArenaNode,
) -> i32 {
    if out.is_null() || (view.kind == 2 && view.bits > 1) {
        return -1;
    }
    let owner = match view.kind {
        0..=3 => view.kind as usize,
        4 if view.aux1 == 1 => 4,
        6 | 7 if view.bits == 0 && view.aux1 == 0 && view.aux2 == 0 && view.present == u64::MAX => {
            view.kind as usize - 1
        }
        _ => return 0,
    };
    let bits = if view.kind <= 1 { 0 } else { view.bits };
    let Ok(index) = usize::try_from(bits) else {
        return 0;
    };
    unsafe {
        out.write(WorkletsRustArenaNode {
            arena: ptr::from_ref(&IMMEDIATE_OWNERS[owner]).cast_mut(),
            index,
        });
    }
    1
}
impl WorkletsRustArena {
    fn seal(&self) -> &ArenaBuffers {
        if self.frozen.get().is_none() {
            let mut building = self.building.lock().unwrap_or_else(|e| e.into_inner());
            if let Some(buffers) = building.take() {
                // The lock serializes the one publication. Frozen buffers never
                // mutate, and no callback executes during publication.
                assert!(self.frozen.set(buffers.freeze()).is_ok());
            }
        }
        self.frozen.get().expect("sealed arena")
    }
    fn read<T>(&self, action: impl FnOnce(&ArenaBuffers) -> T) -> T {
        if let Some(buffers) = self.frozen.get() {
            return action(buffers);
        }
        let building = self.building.lock().unwrap_or_else(|e| e.into_inner());
        action(
            building
                .as_ref()
                .unwrap_or_else(|| self.frozen.get().expect("sealed arena")),
        )
    }
    fn take_imports(&mut self) -> Vec<Arc<Self>> {
        let buffers = if let Some(buffers) = self.frozen.get_mut() {
            buffers
        } else {
            self.building
                .get_mut()
                .unwrap_or_else(|e| e.into_inner())
                .as_mut()
                .expect("live builder")
        };
        std::mem::take(&mut buffers.imports)
    }
}
impl Drop for WorkletsRustArena {
    fn drop(&mut self) {
        // Independent snapshots may form deep shared DAGs too. A concurrent
        // Arc::into_inner winner empties imports before destroying each arena.
        // No lock guard exists while any foreign callback is dropped.
        let mut pending = self.take_imports();
        while let Some(child) = pending.pop() {
            if let Some(mut child) = Arc::into_inner(child) {
                pending.extend(child.take_imports());
            }
        }
    }
}
// Avoid touching nearly twice the payload size just to discard spare capacity
// later. Small buffers keep Vec's growth; larger node/edge buffers grow by 25%,
// bytes by 12.5%, rounded to their quantum. The extra geometric growth requests
// trade allocation frequency for lower retained slack, never per-node growth.
fn reserve_packed<T>(
    buffer: &mut Vec<T>,
    additional: usize,
    threshold: usize,
    quantum: usize,
    growth_divisor: usize,
) {
    if additional <= buffer.capacity() - buffer.len() {
        return;
    }
    if buffer.capacity() < threshold {
        buffer.reserve(additional);
        return;
    }
    let required = buffer
        .len()
        .checked_add(additional)
        .expect("validated size");
    let limit = isize::MAX as usize / size_of::<T>();
    let grown = buffer
        .capacity()
        .saturating_add((buffer.capacity() / growth_divisor).max(quantum));
    let target = required.max(grown.min(limit));
    let rounded = target
        .checked_add(quantum - 1)
        .map(|n| (n / quantum) * quantum)
        .unwrap_or(target)
        .min(limit);
    buffer.reserve_exact(rounded - buffer.len());
}
impl ArenaBuffers {
    fn freeze(mut self) -> Self {
        // Only integer address keys and indices: releasing the build-only hash
        // table cannot invoke foreign callbacks while the mutation lock is held.
        self.import_indices = HashMap::new();
        self
    }
    fn view(&self, index: usize) -> Option<WorkletsRustNodeView> {
        let node = self.nodes.get(index)?;
        let mut view = WorkletsRustNodeView {
            kind: u32::from(node.kind),
            present: u64::MAX,
            ..Default::default()
        };
        match node.kind {
            2 | 3 => view.bits = node.bits,
            4 => {
                if node.present != 0 {
                    view.aux1 = 1;
                    view.bits = node.bits;
                }
            }
            10 => {
                view.present = u64::from(node.present);
                if node.present & 2 != 0 {
                    (view.aux1, view.aux2) = self.byte_metadata[node.bits as usize];
                }
            }
            12 => view.present = u64::from(node.present),
            _ => {}
        }
        Some(view)
    }
    fn edge(&self, index: usize, child: usize) -> Option<ArenaEdge> {
        self.nodes
            .get(index)?
            .edges()
            .at(child)
            .map(|i| self.edges[i])
    }
    fn native_child(
        &self,
        arena: *mut WorkletsRustArena,
        edge: ArenaEdge,
    ) -> Option<WorkletsRustArenaNode> {
        let arena = match edge.target {
            FOREIGN_ARENA => return None,
            LOCAL_ARENA => arena,
            i => Arc::as_ptr(&self.imports[i as usize]).cast_mut(),
        };
        Some(WorkletsRustArenaNode {
            arena,
            index: edge.index as usize,
        })
    }
    fn text(&self, index: usize, field: usize) -> Result<Option<&[u8]>, ()> {
        let node = self.nodes.get(index).ok_or(())?;
        if (node.kind == 10 && field == 1 && node.present & 2 == 0)
            || (node.kind == 12 && field == 2 && node.present & 4 == 0)
        {
            return Ok(None);
        }
        let text = self
            .texts
            .get(node.texts().at(field).ok_or(())?)
            .ok_or(())?;
        Ok(Some(&self.bytes[text.start..text.start + text.len]))
    }
}
fn valid_node_schema(view: WorkletsRustNodeView, texts: usize, edges: usize) -> bool {
    match view.kind {
        0 | 1 | 3 => texts == 0 && edges == 0,
        2 => view.bits <= 1 && texts == 0 && edges == 0,
        4 => edges == 0 && ((view.aux1 == 1 && texts == 0) || (view.aux1 == 0 && texts == 1)),
        5 => texts == 1 && edges == 0,
        6 => texts == edges,
        7 | 9 => texts == 0,
        8 => texts == 0 && edges % 2 == 0,
        10 => edges == 0 && texts == if view.present & 2 != 0 { 2 } else { 1 },
        11 => edges == 0 && texts == 2,
        12 => edges == 0 && texts == 3,
        _ => false,
    }
}
/// # Safety
/// Pointer addresses the declared readable/aligned elements for the borrow.
unsafe fn arena_input<'a, T>(data: *const T, len: usize) -> Option<&'a [T]> {
    if len == 0 {
        Some(&[])
    } else if data.is_null() || len > isize::MAX as usize / size_of::<T>() {
        None
    } else {
        Some(unsafe { slice::from_raw_parts(data, len) })
    }
}
/// Creates one independently owned arena reference.
#[unsafe(no_mangle)]
pub extern "C" fn worklets_rust_arena_new() -> *mut WorkletsRustArena {
    Arc::into_raw(Arc::new(WorkletsRustArena {
        building: Mutex::new(Some(ArenaBuffers::default())),
        frozen: OnceLock::new(),
    }))
    .cast_mut()
}
/// # Safety
/// Non-null arena is pinned by an owned reference throughout the call.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_arena_clone(
    arena: *mut WorkletsRustArena,
) -> *mut WorkletsRustArena {
    if !arena.is_null() && immediate_kind(arena).is_none() {
        unsafe { Arc::increment_strong_count(arena) };
    }
    arena
}
/// # Safety
/// Consumes one owned arena reference, not a borrowed descriptor's reference.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_arena_release(arena: *mut WorkletsRustArena) {
    if !arena.is_null() && immediate_kind(arena).is_none() {
        drop(unsafe { Arc::from_raw(arena) });
    }
}
/// # Safety
/// Non-null arena remains pinned for the call.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_arena_seal(arena: *mut WorkletsRustArena) -> i32 {
    if immediate_kind(arena).is_some() {
        return 1;
    }
    let Some(arena) = (unsafe { arena.as_ref() }) else {
        return -1;
    };
    arena.seal();
    1
}
/// # Safety
/// Inputs obey the header's typed readable/aligned/lifetime contracts. Native
/// descriptors borrow existing refs; foreign drops must not unwind. Out is
/// writable/aligned and must not alias inputs or arena-owned storage.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_arena_append(
    arena: *mut WorkletsRustArena,
    view: WorkletsRustNodeView,
    texts: *const WorkletsRustNodeText,
    text_count: usize,
    edges: *const WorkletsRustArenaEdge,
    edge_count: usize,
    out: *mut WorkletsRustArenaNode,
) -> i32 {
    if immediate_kind(arena).is_some() {
        return 0;
    }
    let Some(target) = (unsafe { arena.as_ref() }) else {
        return -1;
    };
    if out.is_null() || !valid_node_schema(view, text_count, edge_count) {
        return -1;
    }
    let Some(texts) = (unsafe { arena_input(texts, text_count) }) else {
        return -1;
    };
    let Some(edges) = (unsafe { arena_input(edges, edge_count) }) else {
        return -1;
    };
    if texts
        .iter()
        .any(|text| (text.data.is_null() && text.len != 0) || text.len > isize::MAX as usize)
        || edges.iter().any(|edge| {
            if edge.node.arena.is_null() {
                edge.drop.is_none()
            } else {
                edge.context != 0 || edge.drop.is_some()
            }
        })
    {
        return -1;
    }
    // No imported arena lock is taken while holding the target mutation lock.
    // Requiring immutable imports prevents cross-arena cycles and lock inversion.
    for edge in edges {
        if immediate_kind(edge.node.arena).is_some() {
            if immediate_view(edge.node).is_none() {
                return -1;
            }
        } else if !edge.node.arena.is_null() && edge.node.arena != arena {
            let imported = unsafe { &*edge.node.arena };
            if imported
                .frozen
                .get()
                .is_none_or(|data| edge.node.index >= data.nodes.len())
            {
                return -1;
            }
        }
    }
    let mut building = target.building.lock().unwrap_or_else(|e| e.into_inner());
    let Some(buffers) = building.as_mut() else {
        return 0;
    };
    if edges
        .iter()
        .any(|edge| edge.node.arena == arena && edge.node.index >= buffers.nodes.len())
    {
        return -1;
    }
    // Rotate BEFORE accepting a wrapper that may already own a pending node in
    // this segment. An empty arena cannot have an existing valid node wrapper.
    let foreign = edges
        .iter()
        .filter(|edge| edge.node.arena.is_null())
        .count();
    let sensitive = edges.iter().any(|edge| {
        if edge.node.arena.is_null() {
            true
        } else if immediate_kind(edge.node.arena).is_some() {
            false
        } else if edge.node.arena == arena {
            !buffers.nodes[edge.node.index].detachable
        } else {
            !unsafe { &*edge.node.arena }
                .frozen
                .get()
                .expect("validated sealed import")
                .nodes[edge.node.index]
                .detachable
        }
    });
    let immediate_count = edges
        .iter()
        .filter(|edge| immediate_kind(edge.node.arena).is_some())
        .count();
    let over_limit = buffers
        .nodes
        .len()
        .checked_add(immediate_count)
        .is_none_or(|n| n >= u32::MAX as usize)
        || buffers
            .texts
            .len()
            .checked_add(text_count)
            .is_none_or(|n| n > u32::MAX as usize)
        || buffers
            .edges
            .len()
            .checked_add(edge_count)
            .is_none_or(|n| n > u32::MAX as usize)
        || buffers
            .foreign
            .len()
            .checked_add(foreign)
            .is_none_or(|n| n > u32::MAX as usize)
        || buffers
            .imports
            .len()
            .checked_add(edge_count)
            .is_none_or(|n| n >= FOREIGN_ARENA as usize);
    if text_count > u32::MAX as usize || edge_count > u32::MAX as usize {
        return -1;
    }
    let bytes_to_copy = texts.iter().enumerate().try_fold(0usize, |sum, (i, text)| {
        sum.checked_add(if view.kind == 12 && i == 2 && view.present & 4 == 0 {
            0
        } else {
            text.len
        })
    });
    let Some(byte_len) = bytes_to_copy
        .and_then(|n| buffers.bytes.len().checked_add(n))
        .filter(|n| *n <= isize::MAX as usize)
    else {
        return -1;
    };
    if over_limit || (sensitive && !buffers.nodes.is_empty()) {
        let buffers = building.take().expect("pending arena");
        assert!(target.frozen.set(buffers.freeze()).is_ok());
        return 0;
    }
    // All recoverable validation precedes any foreign-cookie transfer. Reserve
    // once per table using amortized growth, then write directly to final tables.
    reserve_packed(&mut buffers.nodes, 1 + immediate_count, 64, 32, 4);
    reserve_packed(&mut buffers.edges, edge_count, 64, 32, 4);
    buffers.texts.reserve(text_count);
    let additional_bytes = byte_len - buffers.bytes.len();
    reserve_packed(&mut buffers.bytes, additional_bytes, 1024, 1024, 8);
    buffers.foreign.reserve(foreign);
    let text_start = buffers.texts.len() as u32;
    for (i, text) in texts.iter().enumerate() {
        let len = if view.kind == 12 && i == 2 && view.present & 4 == 0 {
            0
        } else {
            text.len
        };
        buffers.texts.push(ArenaText {
            start: buffers.bytes.len(),
            len,
        });
        if len != 0 {
            buffers
                .bytes
                .extend_from_slice(unsafe { slice::from_raw_parts(text.data, len) });
        }
    }
    let edge_start = buffers.edges.len() as u32;
    let mut detachable = true;
    for edge in edges {
        let stored = if edge.node.arena.is_null() {
            detachable = false;
            let index = buffers.foreign.len() as u32;
            buffers.foreign.push(Foreign {
                context: edge.context,
                drop: edge.drop.expect("validated"),
            });
            ArenaEdge {
                target: FOREIGN_ARENA,
                index,
            }
        } else if let Some(view) = immediate_view(edge.node) {
            // Copy scalar/empty payloads into the packed local records.
            // No marker enters the Arc import table or pins another snapshot.
            let index = buffers.nodes.len() as u32;
            buffers.nodes.push(ArenaRecord {
                bits: view.bits,
                text_start: 0,
                edge_start: 0,
                count: 0,
                kind: view.kind as u8,
                present: u8::from(view.kind == 4),
                detachable: true,
            });
            ArenaEdge {
                target: LOCAL_ARENA,
                index,
            }
        } else if edge.node.arena == arena {
            detachable &= buffers.nodes[edge.node.index].detachable;
            ArenaEdge {
                target: LOCAL_ARENA,
                index: edge.node.index as u32,
            }
        } else {
            let imported = unsafe { &*edge.node.arena }
                .frozen
                .get()
                .expect("validated sealed import");
            detachable &= imported.nodes[edge.node.index].detachable;
            let index = *buffers
                .import_indices
                .entry(edge.node.arena as usize)
                .or_insert_with(|| {
                    let index = buffers.imports.len() as u32;
                    unsafe { Arc::increment_strong_count(edge.node.arena) };
                    buffers
                        .imports
                        .push(unsafe { Arc::from_raw(edge.node.arena) });
                    index
                });
            ArenaEdge {
                target: index,
                index: edge.node.index as u32,
            }
        };
        buffers.edges.push(stored);
    }
    let mut bits = view.bits;
    if view.kind == 10 && view.present & 2 != 0 {
        bits = buffers.byte_metadata.len() as u64;
        buffers.byte_metadata.push((view.aux1, view.aux2));
    }
    let index = buffers.nodes.len();
    buffers.nodes.push(ArenaRecord {
        bits,
        text_start,
        edge_start,
        count: text_count.max(edge_count) as u32,
        kind: view.kind as u8,
        present: match view.kind {
            4 => u8::from(view.aux1 == 1),
            10 => 1 | (view.present as u8 & 2),
            12 => 3 | (view.present as u8 & 4),
            _ => 0,
        },
        detachable,
    });
    // Identity-sensitive records must NEVER share a segment with pure siblings:
    // a cached pure node would otherwise retain an unrelated weak-identity box.
    // This includes imported sensitive descendants, not just direct cookies.
    if !detachable {
        let buffers = building.take().expect("pending sensitive arena");
        assert!(target.frozen.set(buffers.freeze()).is_ok());
    }
    // Returning an owned descriptor adds only a strong count, never a box.
    unsafe {
        Arc::increment_strong_count(arena);
        out.write(WorkletsRustArenaNode { arena, index });
    }
    1
}
/// # Safety
/// Node descriptor is pinned by an existing owned arena reference.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_arena_node_clone(
    node: WorkletsRustArenaNode,
) -> WorkletsRustArenaNode {
    if immediate_kind(node.arena).is_some() {
        return if immediate_view(node).is_some() {
            node
        } else {
            WorkletsRustArenaNode::null()
        };
    }
    let Some(arena) = (unsafe { node.arena.as_ref() }) else {
        return WorkletsRustArenaNode::null();
    };
    if !arena.read(|data| node.index < data.nodes.len()) {
        return WorkletsRustArenaNode::null();
    }
    unsafe {
        Arc::increment_strong_count(node.arena);
    }
    node
}
/// # Safety
/// Consumes exactly one owned descriptor reference; never a borrowed result.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_arena_node_release(node: WorkletsRustArenaNode) {
    unsafe {
        worklets_rust_arena_release(node.arena);
    }
}
/// # Safety
/// Node pinned throughout call; out writable/aligned, no arena/input aliasing.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_arena_node_view(
    node: WorkletsRustArenaNode,
    out: *mut WorkletsRustNodeView,
) -> i32 {
    if immediate_kind(node.arena).is_some() {
        if out.is_null() {
            return -1;
        }
        let Some(view) = immediate_view(node) else {
            return -1;
        };
        unsafe {
            out.write(view);
        }
        return 1;
    }
    let Some(arena) = (unsafe { node.arena.as_ref() }) else {
        return -1;
    };
    if out.is_null() {
        return -1;
    }
    let Some(view) = arena.read(|data| data.view(node.index)) else {
        return -1;
    };
    unsafe {
        out.write(view);
    }
    1
}
/// # Safety
/// Node pinned throughout call.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_arena_node_len(node: WorkletsRustArenaNode) -> usize {
    if immediate_kind(node.arena).is_some() {
        return 0;
    }
    let Some(arena) = (unsafe { node.arena.as_ref() }) else {
        return 0;
    };
    arena.read(|data| {
        data.nodes
            .get(node.index)
            .map_or(0, |node| node.edges().len as usize)
    })
}
/// # Safety
/// Node pinned throughout call.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_arena_node_detachable(node: WorkletsRustArenaNode) -> i32 {
    if immediate_kind(node.arena).is_some() {
        return i32::from(immediate_view(node).is_some());
    }
    let Some(arena) = (unsafe { node.arena.as_ref() }) else {
        return 0;
    };
    arena.read(|data| {
        data.nodes
            .get(node.index)
            .is_some_and(|node| node.detachable) as i32
    })
}
/// # Safety
/// Node pinned while returned bytes are used; out writable/aligned/nonaliasing.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_arena_node_text(
    node: WorkletsRustArenaNode,
    index: usize,
    out: *mut WorkletsRustNodeText,
) -> i32 {
    if immediate_kind(node.arena).is_some() {
        return -1;
    }
    let Some(arena) = (unsafe { node.arena.as_ref() }) else {
        return -1;
    };
    if out.is_null() {
        return -1;
    }
    match arena.seal().text(node.index, index) {
        Ok(Some(bytes)) => {
            unsafe {
                out.write(WorkletsRustNodeText {
                    data: bytes.as_ptr(),
                    len: bytes.len(),
                });
            }
            1
        }
        Ok(None) => 0,
        Err(()) => -1,
    }
}
/// # Safety
/// Pin the source node/ancestor throughout use of the borrowed result. Out must
/// be writable/aligned and not alias inputs or arena storage.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_arena_node_borrow_child(
    node: WorkletsRustArenaNode,
    index: usize,
    out: *mut WorkletsRustArenaNode,
) -> i32 {
    if immediate_kind(node.arena).is_some() {
        return -1;
    }
    let Some(arena) = (unsafe { node.arena.as_ref() }) else {
        return -1;
    };
    if out.is_null() {
        return -1;
    }
    let data = arena.seal();
    let Some(edge) = data.edge(node.index, index) else {
        return -1;
    };
    let Some(child) = data.native_child(node.arena, edge) else {
        return 0;
    };
    unsafe {
        out.write(child);
    }
    1
}
/// # Safety
/// Source pinned for call; successful output owns one independent reference.
/// Out writable/aligned and does not alias inputs/arena storage.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_arena_node_child(
    node: WorkletsRustArenaNode,
    index: usize,
    out: *mut WorkletsRustArenaNode,
) -> i32 {
    if out.is_null() {
        return -1;
    }
    let mut child = WorkletsRustArenaNode::null();
    let result = unsafe { worklets_rust_arena_node_borrow_child(node, index, &mut child) };
    if result == 1 {
        unsafe {
            Arc::increment_strong_count(child.arena);
            out.write(child);
        }
    }
    result
}
/// # Safety
/// Node/ancestor pinned through use of borrowed cookie; out writable/aligned,
/// not aliasing inputs/arena storage. Foreign callback execution stays in C++.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_arena_node_foreign(
    node: WorkletsRustArenaNode,
    index: usize,
    out: *mut usize,
) -> i32 {
    if immediate_kind(node.arena).is_some() {
        return -1;
    }
    let Some(arena) = (unsafe { node.arena.as_ref() }) else {
        return -1;
    };
    if out.is_null() {
        return -1;
    }
    let data = arena.seal();
    let Some(edge) = data.edge(node.index, index) else {
        return -1;
    };
    if edge.target != FOREIGN_ARENA {
        return 0;
    }
    unsafe {
        out.write(data.foreign[edge.index as usize].context);
    }
    1
}

/// Copied traversal metadata; all pointer-bearing fields remain borrowed.
#[repr(C)]
#[derive(Clone, Copy)]
pub struct WorkletsRustArenaChildView {
    pub node: WorkletsRustArenaNode,
    pub view: WorkletsRustNodeView,
    pub child_count: usize,
    pub foreign_context: usize,
}
/// Returns 1 for native, 0 for foreign, -1 for invalid. Invalid leaves out unchanged.
/// # Safety
/// Parent/ancestor must remain pinned throughout use of the result. Output must
/// be writable/aligned and not alias any input/arena storage. No ownership transfer.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_arena_node_borrow_child_view(
    node: WorkletsRustArenaNode,
    index: usize,
    out: *mut WorkletsRustArenaChildView,
) -> i32 {
    if out.is_null() || immediate_kind(node.arena).is_some() {
        return -1;
    }
    let Some(arena) = (unsafe { node.arena.as_ref() }) else {
        return -1;
    };
    let data = arena.seal();
    let Some(edge) = data.edge(node.index, index) else {
        return -1;
    };
    let (result, status) = if edge.target == FOREIGN_ARENA {
        (
            WorkletsRustArenaChildView {
                node: WorkletsRustArenaNode {
                    arena: ptr::null_mut(),
                    index: 0,
                },
                view: WorkletsRustNodeView::default(),
                child_count: 0,
                foreign_context: data.foreign[edge.index as usize].context,
            },
            0,
        )
    } else {
        let child = data.native_child(node.arena, edge).expect("native edge");
        let child_data = if edge.target == LOCAL_ARENA {
            data
        } else {
            // Imports are sealed before publication; parent transitively pins them.
            let Some(frozen) = (unsafe { &*child.arena }).frozen.get() else {
                return -1;
            };
            frozen
        };
        let Some(view) = child_data.view(child.index) else {
            return -1;
        };
        let count = child_data.nodes[child.index].edges().len as usize;
        (
            WorkletsRustArenaChildView {
                node: child,
                view,
                child_count: count,
                foreign_context: 0,
            },
            1,
        )
    };
    unsafe {
        out.write(result);
    }
    status
}
