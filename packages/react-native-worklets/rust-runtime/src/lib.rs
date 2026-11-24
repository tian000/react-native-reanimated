//! Opt-in Rust core for Worklets scheduling, serialization and lifecycle policy.
//!
//! Rust owns native state and synchronization. C++ retains worker threads,
//! platform scopes, runtime locks, and every JSI operation. See the C headers
//! for the foreign ownership and thread-affinity contracts.
#![deny(unsafe_op_in_unsafe_fn)]

mod bytes;
mod queue;

pub use queue::*;

mod synchronizable;
pub use synchronizable::*;

mod values;
pub use values::*;

mod timers;
pub use timers::*;

mod registry;
pub use registry::*;

mod tasks;
pub use tasks::*;

mod batching;
pub use batching::*;

mod networking;
pub use networking::*;

mod text;
pub use text::*;

mod lifecycle;
pub use lifecycle::*;

mod storage;
pub use storage::*;

mod nodes;
pub use nodes::*;

mod retaining;
pub use retaining::*;
