# Rust versus C++ native profiling

> Publication note: raw device logs, recordings and result archives referenced below are retained locally and omitted from this fork. Historical figures are reported summaries; source tests and reproduction instructions are included.

The current Rust implementation adds measurable graph-construction and allocation cost. The strongest next optimization target is the serialized-value representation and its construction path. The profiles do not establish the queue, registry, or synchronization policy as the main bottleneck, and they do not support a 10× end-to-end speedup claim.

No implementation was changed for this investigation. Raw workload names retain their historical prototype label; artifact hashes identify the final native-graph rewrite. Profiling used the saved, validated Release apps/APKs and their matching bytecode. A check against all 468 files in the final Android source fingerprint found zero drift. Profiler timings are not replacements for the uninstrumented latency measurements in [REWRITE.md](REWRITE.md).

## iOS CPU profiles

Four Time Profiler captures ran in C++, Rust, Rust, C++ order, at 1 ms sampling intervals. Each launch completed the existing two benchmark tests and all ten workloads. Samples are restricted to the driver workload-to-settle interval using the trace start time and sample timestamps. That interval includes fixture preparation, warmup, validation and logging, as well as public API calls. It is broader than the benchmark timers.

Values are mean sampled CPU weight in milliseconds, with the two-run range. A weight is not a measured function-call duration. Multiple threads can make CPU weight exceed elapsed time.

| Sampled metric | C++ | Rust |
| --- | ---: | ---: |
| Total CPU weight | 693.5 (683–704) | 794.5 (777–812) |
| Capture/construction, inclusive | 137 (134–140) | 177 (169–185) |
| Reconstruction, inclusive | 87 (81–93) | 94.5 (90–99) |
| Allocator/free leaf samples | 33.5 (33–34) | 53 (49–57) |
| App-binary leaf samples | 20 (17–23) | 64.5 (58–71) |
| Hermes leaf samples | 569 (558–580) | 552.5 (531–574) |
| Lock-related leaf samples | 24 (22–26) | 44.5 (41–48) |
| Named reference-count leaf samples | 3 (2–4) | 3 (2–4) |

These categories are not an additive decomposition. Inclusive buckets overlap, and symbol-based leaf classifications can overlap too. Capture/construction and allocator activity are higher in both Rust runs. Reconstruction and Hermes ranges overlap; a lower percentage of samples in Hermes does not mean Hermes became faster.

`RustNode::make` appears above allocator/free leaves in 16 and 21 samples. Its inclusive weight is 41 and 51 ms. `worklets_rust_node_new` has 22 and 31 ms inclusive weight but only 2 ms self weight in each run. Calling the inclusive weight “FFI overhead” would incorrectly include allocation and other callee work. `worklets_rust_node_data_view` has only 3 and 4 self samples in this workload.

The additional lock samples mostly appear under runtime decorators, Hermes SerialExecutor and unresolved recursive-mutex owners. Rust queue push accounts for only 1 and 2 samples. No selected lock-leaf stack explicitly names registry/liveness or Synchronizable. This is not proof those paths have zero cost. Running-thread samples do not measure blocked time, lock wait duration or contention.

## iOS allocation profiles

Four separate Allocations captures also ran in C++, Rust, Rust, C++ order. They used the same saved binaries and workloads. The exported Allocations List contains objects still live at trace end; the analysis explicitly requires `live=true`, filters birth timestamps to the workload phase, and excludes pre-existing snapshot entries and VM regions.

| Workload-created native heap allocations still live at trace end | C++ mean (range) | Rust mean (range) |
| --- | ---: | ---: |
| Allocation count | 812,291.5 (811,874–812,709) | 1,450,855.5 (1,450,850–1,450,861) |
| Allocated bytes | 135,659,160 (135,548,960–135,769,360) | 163,443,320 (163,441,824–163,444,816) |

Rust adds a mean **638,564 live allocations (+78.6%) and 27,784,160 bytes (+20.5%, about 26.5 MiB)** in this selected population. This is consistent with the earlier RSS increase, but allocated bytes are not resident memory and the instrumentation changes execution.

In each Rust run, Instruments attributes exactly **991,879 selected live allocations / 95,548,240 bytes** to `worklets_rust_node_new`. This is about 68% of the selected allocation count and 58% of its bytes. It is a gross attribution, not the net Rust-minus-C++ increase. The dominant size classes attributed to that caller include 426,816 allocations of 16 bytes and 331,905 of 96 bytes. The complete size histogram repeats exactly across both Rust captures.

Source inspection explains credible mechanisms: each ordinary node uses an `Arc` allocation and a separate boxed handle; strings, keys and child vectors have their own storage. A host layout diagnostic on the unchanged Rust module reports an 80-byte node-data structure and 96 bytes including the two-word Arc header, even though scalar payloads carry far less data. The histogram does not identify every 96-byte allocation as that type, nor every 16-byte allocation as a handle. Those assignments require more targeted instrumentation.

The C++ bridge also stages keys, child owners and edge descriptors before Rust copies them into its representation. The CPU stacks show allocation work in this construction path. The live-object export misses most short-lived staging allocations, so it cannot quantify their transient allocation count.

For broader context, the whole-trace Statistics table records about 1.936 million heap allocations for C++ and 3.997 million for Rust: roughly 2.06×. These totals include the initial snapshot and all recording phases; they are not workload-only totals. They must not be added to the filtered live-object counts. In both Rust traces, the Statistics persistent aggregate exceeds the exported live list by 30 objects / 2,240 bytes; the C++ aggregates match. The reported phase-filtered results use the audited list, without reconciling that small exporter discrepancy by inventing events.

Hermes array-buffer and weak-map-chunk allocation counts/bytes repeat across backends in the selected population. C++ has substantially more unresolved numeric responsible-caller labels than Rust, so exact caller-by-caller subtraction is limited. Natural GC is unchanged, no collection is forced, and retained allocations are not a leak diagnosis.

## Android CPU profiles

Four successful CPU captures used the unchanged Release APKs in C++, Rust, Rust, C++ order. The task-owned API 35 userdebug emulator supported normal adb-root debugging and simpleperf `task-clock:u` at 500 Hz with DWARF unwinding. No application, manifest, SELinux or kernel performance-policy changes were made. Each launch passed both benchmark tests, emitted ten workload records and recorded all four phase markers.

Android analysis covers the entire 25-second PID-attached window, including baseline and settle. Device monotonic sample times were not mapped to the host phase clock, so these are not phase-filtered numbers. Parent-side iOS XML export/analysis was briefly active on the host; no other device, build or Metro workload ran. Values below are mean sampled task-clock milliseconds with per-run ranges, not elapsed latency and not directly comparable to the iOS window.

| Sampled metric | C++ | Rust |
| --- | ---: | ---: |
| Total task-clock | 1,073 (1,014–1,132) | 1,189 (1,166–1,212) |
| Worklets library leaf | 22 (20–24) | 69 (48–90) |
| libc leaf | 118 (102–134) | 185 (174–196) |
| Hermes library leaf | 555 (532–578) | 549 (548–550) |

The Rust captures include Scudo allocation/deallocation, malloc/free, memory-copy and node-accessor symbols. The library-level pattern corroborates additional native-side work with similar Hermes CPU usage; libc includes more than allocator code, so its full weight must not be labeled allocation overhead.

All four captures report zero kernel lost records, userspace lost samples/non-sample records and truncated-stack samples. Worklets symbols match the packaged ELF build IDs. Hermes libraries are stripped and many function-level frames remain address-only; Rust source-line debug information is absent. Samples without a caller range from 0% to 0.79%, with median call-chain depths of 53–56 frames. Those descriptors are not an exact unwind-failure rate. No Android native-allocation trace was collected.

The initial Android PID-startup-race pilot was excluded before profiler attachment. The first valid recording was preserved when a GUI report wrapper failed for missing Tk; it was processed successfully using the bundled native CLI, HTML exporter and sample dumper. No valid recording was discarded or repeated because of its measured result.

## Optimization order supported by this evidence

1. **Reduce per-node allocations and scalar storage.** Investigate compact scalar edges/nodes, short text/property-key storage, and an ownership handle that does not require a separate box. Validate shared DAG ownership, escaped child facades and foreign identities before changing storage. This directly targets a measured allocation population; no exact savings are promised from size histograms alone.
1. **Reduce construction staging.** Avoid redundant C++ key/child/descriptor vectors and unnecessary Rust collection intermediates. Measure allocation count, allocated bytes and capture-only time with equivalent workloads before and after each change.
1. **Evaluate arenas or segmented snapshots as a controlled variant.** The data supports investigating a denser representation. It does not establish that a single arena is optimal: retaining a small child could pin an entire snapshot, and identity-sensitive foreign edges must preserve current lifetime behavior.
1. **Treat reconstruction and boundary-call batching as secondary experiments.** Their measured CPU evidence is weaker here. Preserve JS object identity/mutation semantics and do not cache mutable materialized JS objects merely to improve this benchmark.
1. **Keep queue/registry/lock redesign out of the first optimization patch.** These profiles do not demonstrate that such a redesign addresses the observed gap. Collect scheduling/wait-time evidence if a future workload makes contention a concrete concern.

Hermes remains the largest sampled component. Improving Rust allocation overhead can recover part of the regression, but a 10× overall gain would require eliminating much more work, such as repeated transfers, rather than only making the existing native representation cheaper.

## Evidence and limits

Compact profiles, resolved stacks, scripts, metadata, source verification and independent audits are in [results/profiling](results/profiling/). Original `.trace` bundles, allocation XML and raw Android recordings remain in `/tmp/worklets-rewrite-profiling/`; large trace files are not duplicated into the repository. The initial iOS attempt that omitted the simulator device selector was excluded before it recorded a workload.

These are short simulator/emulator workloads, two valid launches per backend per profiler (CPU on both platforms and allocations on iOS), with optimized binaries, LTO/inlining and incomplete Rust source-line debug information. CPU samples identify functions and stack contexts; they do not isolate the entire latency difference. Allocation traces are heavily instrumented, include harness work and expose native malloc activity rather than every Hermes GC object. Independent analyzers verified sample reference resolution, phase boundaries, weights, counts, bytes and size histograms. The combined workload does not isolate the no-op gap or each individual cache mode; payload-transfer work dominates this profile. No statistical significance, physical-device result or performance improvement is claimed.
