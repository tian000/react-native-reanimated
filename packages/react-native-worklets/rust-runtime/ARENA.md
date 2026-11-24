# Contiguous snapshot arenas

> Publication note: raw device logs, recordings and result archives referenced below are retained locally and omitted from this fork. Historical figures are reported summaries; source tests and reproduction instructions are included.

This optimization preserves the public JavaScript API and Reanimated StableApi while replacing the ordinary graph's per-node allocations with packed Rust snapshot storage. The preceding implementation and its measurements are recorded in [REWRITE.md](REWRITE.md) and [PROFILING.md](PROFILING.md); those results do not measure this arena implementation.

## Representation

Each arena owns contiguous node, edge, text-span and byte buffers. On a 64-bit target, a node record is 32 bytes and an edge is 8 bytes. Local edges contain indices, not individually allocated reference-counted nodes. Strings, property keys and binary payloads are copied into the byte buffer during capture. Typed-buffer offset/length metadata has a separate table. References to previously sealed snapshots are shared imports, deduplicated within the arena; construction never flattens or repeatedly copies child snapshots.

A native node handle contains an arena pointer and node index. Owning handles hold one arena reference; borrowed traversal carries the same descriptor without taking ownership. Escaping children acquire an arena reference without allocating a separate handle. C++ still creates a concrete Serializable facade when existing callers require its RTTI. Destination JSI values still require engine allocations and copies.

## Capture and publication

Serialization traverses JavaScript in JavaScript, calling native constructors for individual nodes. A private, optional `_withSerializableSnapshot` binding places one RAII capture scope around each public traversal. Internal recursion shares that scope. Reentrant public calls get a separate scope, sealing the previous scope's current arena first. C++ exceptions unwind the scope normally; the flag-off backend has no binding and follows the same public API.

While building, metadata reads return copies under a short mutex. Text and child traversal seal the arena before exposing borrowed data. Sealing publishes immutable buffers without copying their contents; subsequent construction rotates to a new segment. Ending or abandoning a capture also seals its current segment, so already cached or escaped children remain usable. No pointers into growable buffers escape.

A scope may therefore produce multiple segments. This is deliberate: publication, reentrancy and identity-sensitive values take precedence over forcing an entire capture into one allocation. Buffers grow geometrically, and unused capacity can remain after sealing.

## Identity and destruction

Function-bearing, retaining, native-state and subclass values preserve their existing C++ wrappers and runtime-aware cleanup. Foreign edges retain those wrappers explicitly. Before accepting an identity-sensitive node, an arena with preceding nodes seals and construction retries in a new segment. The sensitive node then seals its segment immediately. Pure cache entries must never keep unrelated function-bearing siblings alive. The capture scope releases its own sensitive-segment reference once the returned node owns it.

Nested scope entry seals ancestor storage before a nested foreign wrapper can own it. Together with local backward indices and imports of sealed snapshots, this prevents ownership cycles introduced by arena grouping. Foreign callbacks execute outside Rust metadata locks. No raw JSI handle receives Rust Send/Sync traits.

External snapshot chains and shared DAGs are released iteratively. A child that escapes intentionally retains its entire pure segment, including siblings and any imported pure snapshots. This can increase retention for workloads that keep a tiny child from a very large capture; it is a tradeoff to measure, not a leak claim. Identity-sensitive storage stays isolated.

## Validation

The frozen implementation passes all 102 Rust tests in Debug and Release, including rustdoc, and 62 JavaScript serialization/cache tests. Actual C++ adapters linked to the fresh Rust static library pass normal and UBSan runs; both backend flags pass native syntax checks. Native and common-app TypeScript checks and changed-source JavaScript lint pass. [Host evidence](results/arena/host/cargo-summary.json) and [independent ownership review](results/arena/host/arena-review.md) are preserved.

Counts below are passed / failed / skipped, using the final arena source and Bundle Mode:

| Check | iOS arena Rust | Android arena Rust |
| --- | --- | --- |
| Debug targeted | 17 / 0 / 0 | 17 / 0 / 0 |
| Debug default Worklets | 1,074 / 0 / 5 | 1,078 / 0 / 1 |
| Debug Reanimated core/animations | 294 / 0 / 0 | 294 / 0 / 0 |
| Release targeted | 18 / 0 / 0 | 18 / 0 / 0 |
| Release default Worklets | 986 / 0 / 18 | 990 / 0 / 14 |
| Fresh C++ Debug targeted | 17 / 0 / 0 | 17 / 0 / 0 |
| Fresh C++ Release targeted | 18 / 0 / 0 | 18 / 0 / 0 |

Backend/dev/bundle markers were checked. All three embedded Release bundles match within each platform's fresh C++/Rust pair, and the 238-file final source fingerprint showed no drift during validation. These are iOS 18.2 simulator and Android API 35 arm64 emulator results; physical-device and Legacy Eval validation are not established by this matrix.

New regressions cover reentrant publication, cached children after a throwing capture, sensitive lifetime isolation, escaped children, deep local/external DAGs, exact foreign ownership, and allocation growth by buffers rather than nodes. Mobile comparisons use fresh C++ and Rust builds with matching updated JavaScript bundles. Older saved binaries remain historical evidence.

## Host allocation evidence

An instrumented Rust allocator compares the packed representation with the retained per-node Arc implementation for the same 2,048-value workloads and parent. The comparator has already removed the original extra boxed handles, so it is not the original pre-optimization mobile binary. Counts include allocation/reallocation requests; retained bytes are requested sizes still live at the measurement boundary, not allocator size classes, process RSS or total transient bytes. Both Debug and Release produce the same results.

| Workload | Arena allocation requests | Per-node Arc requests | Arena retained bytes | Per-node Arc retained bytes |
| --- | ---: | ---: | ---: | ---: |
| Scalars | 14 | 2,051 | 147,992 | 229,472 |
| Short strings | 35 | 6,147 | 188,952 | 235,616 |
| Three-property objects | 49 | 12,291 | 346,648 | 493,760 |

Repeated clone, borrowed-child traversal and escaping-child operations allocate zero bytes after sealing. The arena case intentionally retains its unused seed scalar with the segment; the per-node comparator can free that scalar independently.

Tiny captures have a different cost: on this Darwin host a standalone scalar arena makes three allocation requests and retains 664 requested bytes (456-byte arena state, Arc header, initial node buffer and lazy OS mutex allocation). This is substantially more than one per-node scalar. Canonical undefined placeholders share an isolated arena. The large-capture savings must be weighed against tiny captures and escaped-child retention in end-to-end measurements.

## End-to-end measurements

The arena is functionally validated, but it does not beat the fresh C++ comparator in these measurements. All ten median-latency cases are slower on both platforms. The large synthetic Rust allocation savings above are not an end-to-end speed or process-memory result.

Each latency session has six fresh launches in C++, Rust, Rust, C++, C++, Rust order, ten cases per launch and 50 samples per case. Values below are the median of three launch p50s. Sync samples average ten operations; async samples measure one completed call. Memory uses separate six-launch sessions with five-second baseline/settling delays, natural GC, and medians from the final two seconds of complete sampling intervals. No builds, Metro or second emulator/simulator ran during measurement. Both devices and reporting servers were shut down afterward.

The raw manifests, all 240 records/12,000 workload samples across four sessions, percentile calculations and memory medians were independently checked. Memory-session latency is validation only. Three launches per backend are descriptive evidence, not a statistical significance or equivalence test. Seven of ten Android p50 launch ranges overlap; none of the iOS ranges overlap. Android tails are mixed, and the sample p95 is only the third-slowest of 50 samples; no robust tail-win claim is made.

### Latency against fresh C++

Times are microseconds per operation. Positive deltas mean arena Rust is slower.

| Case | iOS C++ | iOS arena | Delta | Android C++ | Android arena | Delta |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| sync noop (reused) | 7.15 | 8.86 | +24.0% | 7.58 | 9.89 | +30.5% |
| sync arguments-roundtrip (fresh) | 286.61 | 328.46 | +14.6% | 388.45 | 472.63 | +21.7% |
| sync arguments-roundtrip (reused) | 167.32 | 190.18 | +13.7% | 206.83 | 240.65 | +16.3% |
| sync closure-roundtrip (fresh) | 302.57 | 332.60 | +9.9% | 340.49 | 385.22 | +13.1% |
| sync closure-roundtrip (reused) | 24.95 | 29.60 | +18.7% | 24.79 | 29.06 | +17.2% |
| async noop (reused) | 25.42 | 29.71 | +16.9% | 107.13 | 112.21 | +4.7% |
| async arguments-roundtrip (fresh) | 313.50 | 357.67 | +14.1% | 469.04 | 477.21 | +1.7% |
| async arguments-roundtrip (reused) | 191.46 | 213.87 | +11.7% | 293.33 | 314.83 | +7.3% |
| async closure-roundtrip (fresh) | 313.08 | 345.75 | +10.4% | 421.75 | 454.54 | +7.8% |
| async closure-roundtrip (reused) | 41.25 | 48.58 | +17.8% | 128.21 | 132.42 | +3.3% |

### Settled process memory

These are whole-process measurements, not allocation counts or evidence of a leak. RSS and PSS are different metrics and should not be compared across platforms.

| Metric | C++ MiB | Arena MiB | Delta MiB | Delta |
| --- | ---: | ---: | ---: | ---: |
| iOS RSS | 311.48 | 359.08 | +47.59 | +15.3% |
| Android PSS | 261.29 | 277.75 | +16.46 | +6.3% |
| Android RSS | 367.71 | 384.15 | +16.44 | +4.5% |
| Android native heap allocated | 164.12 | 209.30 | +45.17 | +27.5% |

Median baseline RSS on iOS differs by only 0.66 MiB; baseline Android PSS differs by 0.71 MiB. The higher settled memory therefore is not explained solely by the baseline footprint. Tiny-arena fixed overhead, buffer capacity and whole-segment retention are concrete tradeoffs to investigate; this measurement does not attribute the entire gap to any one of them.

The pre-arena historical Rust run had 340.56 MiB settled iOS RSS and 297.36 MiB Android PSS; this run has 359.08 MiB and 277.75 MiB respectively. That is a mixed historical direction, with different JavaScript bundles and collection times, not a controlled isolation of the representation change. The fresh matched C++ comparisons above are the primary results.

The iOS main executable is 12,188,400 bytes versus C++ 11,664,944 (+523,456 bytes). Android arm64 `libworklets.so` is 2,653,160 versus 1,479,784 (+1,173,376 bytes); APK size is 44,535,876 versus 43,362,500 bytes. Executable/library/APK size is not RSS, PSS or download size.

## Evidence and status

The backend remains opt-in and off by default. All changes are uncommitted in the isolated worktree. This implements the requested representation and preserves the tested public behavior; further work is needed to meet the performance goal. The next profiling targets are standalone small captures, segment retention, and capture/metadata locking, rather than assuming fewer allocator calls guarantee lower latency.

Complete raw samples, logs, manifests, source fingerprints and independent audit JSON are preserved in [results/arena](results/arena), including [iOS latency](results/arena/ios-latency-final/independent-audit.json), [Android latency](results/arena/android-latency-final/independent-audit.json), [iOS memory](results/arena/ios-memory-final/independent-audit.json) and [Android memory](results/arena/android-memory-final/independent-audit.json). Original collection artifacts and immutable apps/APKs remain under `/tmp/worklets-optimization-validation/`; preceding prototype/rewrite/profiling artifacts were not overwritten. The local agent-messaging transport failed after iOS collection, so the parent verified cleanup and completed Android collection directly with the same collector and validated pair.
