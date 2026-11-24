# Native Rust rewrite

> Publication note: raw device logs, recordings and result archives referenced below are retained locally and omitted from this fork. Historical figures are reported summaries; source tests and reproduction instructions are included.

This document records the pre-arena implementation and its frozen validation results. The subsequent [contiguous snapshot arena](ARENA.md) changes the ordinary graph representation; measurements here remain historical and do not describe that optimization.

This opt-in backend moves the native portable Worklets core into Rust while preserving the JavaScript API and Reanimated stable C++ boundary. The final implementation passes the simulator/emulator compatibility matrix below, but its measured latency and memory footprint are higher than the fresh C++ comparator. Earlier queue/bytes prototype measurements remain separate historical evidence.

## Compatibility boundary

Keep the JavaScript/TypeScript API, Babel/Bundle Mode worklet format, runtime IDs, serialization behavior, and Reanimated StableApi contract. Hermes/JSI is a C++ interface; engine calls, engine-scoped references, platform thread attachment, React Native integration, and platform networking remain narrow native bridges. Rust owns the portable state, algorithms, and lifecycle policy. A wrapper holding a foreign cookie is transitional ownership, not proof that raw JSI values are Send/Sync.

Both iOS and Android are required. Keep the backend selection off by default until the complete compatibility suite and lifecycle checks pass. Preserve the C++ backend and saved original binaries for controlled comparisons; do not overwrite the existing evidence with measurements from new code.

## Implementation and validation

| Area | Implementation status | Validation status |
| --- | --- | --- |
| Worker FIFO and immutable byte snapshots | Integrated Rust storage | Prior host/mobile baseline evidence saved |
| Ordinary scalar/container graphs | Integrated typed Rust nodes and direct Arc edges; identity-sensitive values use explicit foreign edges | Eleven Rust graph tests in Debug/Release and actual C++ facade/RTTI/weak-cache smoke passed; Final iOS/Android Debug and Release suites passed; see matrix below |
| Timers and event-loop timeout storage | Integrated Rust deadlines, waiting, ordered due batches | Nine Rust tests; actual adapter/UBSan lifetime and exception tests passed |
| Runtime IDs, readiness, weak registry and debug updates | Integrated Rust registry with guarded C++ weak-reference promotion | Eight Rust tests and C++ destruction/replay smoke passed |
| Synchronizable access and value storage | Integrated Rust access policy, atomic fixed values, dynamic snapshot slot | Five host tests passed; intermediate iOS targeted passed |
| Cross-runtime errors | Detach message/stack under target lock, reconstruct caller-owned Error | Final iOS and Android Release targeted suites pass 15/15 including Error identity/message/stack |
| UI scheduling and animation-frame batches | Integrated Rust FIFO, snapshot storage and request gates | Eight Rust tests, C++ baseline parity and exception regressions passed |
| Networking request/socket ownership | Integrated Rust IDs, owner metadata, maps and once-only settlement | Seven Rust tests; intermediate iOS default suite passed |
| Text decoding | Integrated Rust UTF-8/UTF-16/Windows-1252 decoders | Five Rust tests and 1,215,032 differential comparisons passed |
| Custom registrations, retained caches and unpacker state | Integrated Rust storage/publication/pinning/payloads | Four storage tests; intermediate iOS cache/cycle tests passed |
| Runtime task/microtask policy | Integrated Rust root-task/checkpoint state | Two policy tests; bridge exception regression passed |
| Startup/liveness/feature/version policy | Integrated Rust state transitions, liveness guards, flags and version matching | Six lifecycle tests and final mobile suites passed |
| Import/custom/host-function metadata and promise settlement | Integrated Rust records and atomic settlement flag | C++ both-flag syntax checks passed |
| Engine/platform boundary and final compatibility audit | Reviewed boundary and frozen native graph; no concrete review blocker | Both-platform Debug/Release targeted and default Worklets suites, plus Debug Reanimated core/animations passed |

The intermediate Rust backend built on Android arm64 and passed 14/14 targeted iOS Debug tests (Rust marker verified). Its default Worklets suite passed 1,071 tests with zero failures and five skips. These are intermediate integration results, not final graph-stage sign-off. Source changed while some early builds ran; final builds must use a recorded frozen source fingerprint.

The frozen implementation passes all 85 Rust tests in both Debug and Release, including the complete cargo test invocation and rustdoc. Native graph destruction tests cover 50,000-node chains/shared DAGs on a 64 KiB stack and concurrent release. The actual C++ graph smoke verifies that pure child wrappers can expire while Rust nodes remain alive, while identity-sensitive descendants retain their original weak-cache identity. The complete host logs are preserved in `results/rewrite/host/`. The final frozen iOS Rust Debug app passes 14 targeted tests and the default Worklets suite (1,071 passed, zero failed, five skipped), with the Rust/Debug/Bundle Mode marker verified and no source drift. The final iOS Debug Reanimated core/animations run also passes all 294 tests. The final iOS Release default Worklets suite passes 983 tests with zero failures and 18 skips, and its targeted suite passes all 15 tests. Android Rust Debug passes all 14 targeted tests and the default Worklets suite (1,075 passed, zero failed, one skipped). Android Rust Debug Reanimated core/animations also passes all 294 tests. Android Rust Release passes all 15 targeted tests and its default Worklets suite (987 passed, zero failed, 14 skipped). Fresh C++ flag-off targeted suites pass 14/14 in Debug and 15/15 in Release on both platforms. Matched measurements are recorded below.

Expected C++ boundary: JSI property inspection and value construction; runtime-scoped engine handles and cleanup; recursive engine invocation locks; Hermes construction/profiling; React Native CallInvoker/host-object wrappers; JNI/Objective-C/platform networking; Shareable host-value initialization; JS debug formatting/traversal; compiled native ABI/feature macros. The stable C++ Serializable facade keeps its existing vtable and type tag. These boundaries are not being relabeled as Rust code.

## Value transfer and ownership

Capture still begins at the JSI boundary: C++ inspects a JavaScript value in its owning runtime. Ordinary values become immutable typed Rust nodes. Arrays, objects, maps and sets hold direct `Arc<Node>` edges for detachable ordinary children. A captured ArrayBuffer is copied once into its Rust snapshot; reconstruction still creates values in the destination JavaScript engine. This is shared native snapshot ownership, not zero-copy transfer between JavaScript heaps.

Function-bearing, retaining, native-state and subclass values require the existing C++ identity and runtime cleanup behavior. Those nodes use explicit foreign edges, and the identity-sensitive property propagates through their ancestors. Keeping those wrappers alive preserves weak serialization-cache markers and closure identity. A generic opaque cookie does not make a JSI value thread-safe.

The C++ materializer traverses borrowed immutable Rust node data while the root is pinned. Ordinary child traversal does not allocate a new handle or increment an Arc for each edge. When internal callers need an escaping Serializable child, the adapter constructs the correct concrete facade to preserve existing RTTI behavior. Rust destroys deep native graphs iteratively; foreign cleanup retains the existing runtime-aware destruction contract.

Scheduling and synchronization keep their existing semantics. Rust owns queues, deadline ordering, frame snapshots, access policy and lifecycle state; it uses mutexes, condition variables, read/write locks and atomics where appropriate. This implementation is neither globally lock-free nor a replacement JavaScript engine. C++ invokes callbacks only after queue operations return and manages the engine invocation locks.

## Exception and lifetime repairs

Cross-runtime synchronous calls detach an error message and stack while the target runtime is locked, destroy the target-owned error there, then create a real Error in the caller runtime. The fix covers all three synchronous cross-runtime entry points. Same-runtime errors retain their original behavior. Release mobile tests check Error identity, message and stack. All 15 final Release targeted tests pass on both iOS and Android, including this regression. The original Android crash logs remain preserved as historical evidence.

Event-loop task state now finishes even when a job or microtask checkpoint throws, so the next independent task starts as a root. Animation-frame extraction resets its request gate if bridge allocation fails, allowing subsequent frames to be requested. Deterministic actual-adapter tests cover both repairs, including negative controls that fail when the respective fix is removed. These common C++ bridge fixes also apply to the fresh flag-off comparator.

## Validation requirements

- Every native portable responsibility is assigned to Rust or explicitly justified as engine/platform bridge code; no claim of a full rewrite while portable subsystems remain unmigrated.
- Flag-on and flag-off builds pass on iOS and Android. Run the existing Worklets suites, targeted lifecycle/error tests, Bundle Mode, and Reanimated integration; document any unavailable physical-device coverage.
- Rust tests exercise ownership, concurrent access, rejection, shutdown, reentrancy, and malformed ABI input. Test C++ bridge lifetime and exception paths against real adapters.
- No exceptions unwind across the C ABI; runtime-bound values are destroyed under the proper runtime lifetime/lock. Callback destruction occurs outside Rust storage locks.
- Rerun comparable Release latency, memory, and binary-size measurements after correctness. Beating C++ is a target, not an assumed outcome. Profile before selecting allocation or copying optimizations.

All source edits remain uncommitted in the isolated worktree. The native portable-core implementation and the validation matrix below are complete for this iteration. The backend remains opt-in and off by default; physical-device validation and performance optimization remain outstanding. This is not a production-readiness certification.

## Final validation matrix

Counts are passed / failed / skipped. All builds use the pinned checkout, the frozen final native graph and Bundle Mode. Backend markers were checked, source fingerprints showed no drift, and the C++/Rust Release test bytecode matches within each platform.

| Check | iOS Rust | Android Rust |
| --- | --- | --- |
| Debug targeted | 14 / 0 / 0 | 14 / 0 / 0 |
| Debug default Worklets | 1,071 / 0 / 5 | 1,075 / 0 / 1 |
| Debug Reanimated core and animations | 294 / 0 / 0 | 294 / 0 / 0 |
| Release targeted | 15 / 0 / 0 | 15 / 0 / 0 |
| Release default Worklets | 983 / 0 / 18 | 987 / 0 / 14 |
| Fresh C++ Debug targeted | 14 / 0 / 0 | 14 / 0 / 0 |
| Fresh C++ Release targeted | 15 / 0 / 0 | 15 / 0 / 0 |

The Release-only error test passes for both backends on both platforms. Debug does not run that probe. Default suites retain their existing configuration-dependent skips; these are not full nightly `--full` runs. Reanimated coverage here is core/animations, not every Reanimated suite. Physical devices, other supported React Native versions and Legacy Eval mode were not validated in this final matrix. Clippy remains unverified because the approved host driver was killed before producing lint results; this is not a clean lint claim.

## Final performance and memory

These results describe the completed native graph implementation, not the earlier queue/bytes prototype. Each platform used six fresh Release launches in C++, Rust, Rust, C++, C++, Rust order. Each launch produced ten workloads with 50 samples each; tables use the median of three per-launch p50 values. Sync samples average ten operations; async samples contain one operation. Three launches per backend do not establish statistical significance or physical-device behavior.

| Measurement | iOS simulator | Android emulator |
| --- | --- | --- |
| Latency | Nine cases 14.8–19.7% slower; reused async closure 0.45% faster | All ten cases 5.0–35.5% slower |
| Settled whole-process memory | RSS 314.3 → 340.6 MiB; +26.2 MiB (+8.35%) | PSS 260.4 → 297.4 MiB; +37.0 MiB (+14.21%) |
| Native binary | Main executable +496,208 bytes (+4.25%) | `libworklets.so` +1,151,968 bytes (+77.85%) |

Memory was measured in six additional launches per platform, separately from latency. Baseline and settle phases each last five seconds; reported values use complete sampling intervals within their final two seconds, then the median across three launches. iOS RSS is sampled every 200 ms; Android dumpsys PSS every 250 ms. Natural GC is unchanged. These are whole-process retained footprints, not live-object sizes, allocation counts or leak evidence. Workload peaks are sparsely sampled and exploratory. Native executable/library growth is not download size or RSS growth.

The implementation passes the compatibility coverage above but **does not yet demonstrate a performance benefit**. The next optimization work should profile capture/materialization allocations, node layout and FFI call costs against this frozen baseline, then repeat the matched measurements. Those are investigation targets, not proven causes of the regressions.

Raw samples, phase markers, metadata, hashes, collection scripts and summaries are preserved in [results/rewrite](results/rewrite/). [comparison.json](results/rewrite/comparison.json) contains all ten per-platform latency comparisons and launch ranges. Original prototype results remain unchanged in their existing result directories.
