# Rust runtime prototype

> Publication note: raw device logs, recordings and result archives referenced below are retained locally and omitted from this fork. Historical figures are reported summaries; source tests and reproduction instructions are included.

Open [the HTML implementation walkthrough](walkthrough.html) in a browser for an architecture tour and interactive capture trace.

The native portable-core Rust rewrite is implemented and remains opt-in. The new [contiguous snapshot arena](ARENA.md) replaces per-node ordinary graph allocations; its validation is tracked separately from the historical measurements below. See [architecture, validation and final measurements](REWRITE.md). Both-platform compatibility suites pass; the pre-arena rewrite measured slower and used more memory than its fresh C++ comparator. See [CPU and allocation profiling](PROFILING.md) for the measured construction and representation costs. The measurements and no-go assessment below describe the earlier queue/byte-storage prototype; they are preserved as the original baseline and do not characterize the expanded implementation.

This opt-in prototype tests whether Rust-owned worker-queue storage and immutable byte storage can preserve Worklets behavior across iOS and Android. The starting checkout is `2d28399881d89003c65f9e7eeb4ee7c1014a4ede`. Native integration is gated by `WORKLETS_RUST_PROTOTYPE`.

**No-go for a full performance-driven rewrite on this evidence.** Host tests and the 14 targeted Debug tests pass for both backends on iOS and Android. Both iOS Release builds pass 15 targeted tests. Twelve matched simulator/emulator benchmark launches show no compelling overall latency benefit and larger binaries. Both Android Release diagnostic suites crash at the synchronous-error probe; their separate normal-return benchmarks pass. This is evidence about the limited slice below, not a verdict on every possible Rust design.

## Scope

The crate uses only the Rust standard library and produces `libworklets_rust_runtime.a` plus an `rlib` for Rust tests. Release builds use `panic = "abort"` and thin LTO. Host validation uses Rust 1.93.0.

- `src/queue.rs` owns FIFO storage, its mutex and condition variable, cancellation bookkeeping, and shared state lifetime. The FIFO has no capacity limit, matching `AsyncQueueImpl`.
- `src/bytes.rs` owns immutable snapshots and shared byte allocation. Its separate interface is declared in `include/worklets_rust_bytes.h`.
- C++ owns worker threads, opaque engine jobs, JSI values and operations, runtime locks, JNI attachment/class-loader scope, and autorelease pools. Rust never invokes a queued job.

This is the first native core slice. It does not replace the JavaScript engine, serialization system, UI queue, or entire Worklets runtime. Worker cancellation has no token filtering, matching the existing single-owner `AsyncQueueImpl` behavior.

## Queue C ABI

Include `include/worklets_rust_queue.h`. `WorkletsRustQueue` is opaque. A `WorkletsRustJob` holds an integer `context` cookie, an `invoke(context)` callback, and a `drop(context)` callback. Rust stores the cookie without dereferencing it. C++ may encode its heap-owned callback pointer as `uintptr_t`.

Every function below has the `worklets_rust_queue_` prefix:

- `new()` creates one owned handle to an open FIFO. Allocation failure aborts.
- `clone(queue)` creates a distinct handle sharing state through `Arc`; null input returns null.
- `release(queue)` releases one owned handle. Null is allowed. Release does not stop other handles.
- `push(queue, job)` returns `1` accepted, `0` stopped, or `-1` invalid arguments.
- `pop(queue, out)` blocks and returns `1` with ownership in output, `0` stopped, or `-1` null argument.
- `try_pop(queue, out)` returns `1` owned job, `0` empty/open, `2` stopped, or `-1` null argument.
- `abort_pending(queue)` detaches pending jobs and destroys them on the caller; returns the detached count.
- `stop(queue)` permanently stops acceptance and popping, detaches pending jobs, wakes all waiters, and destroys detached jobs on the caller; returns the detached count.

See the header for complete requirements. Null stop/abort returns zero. Only null arguments receive defined invalid-input handling; stale or otherwise invalid pointers violate the contract.

### Ownership and destruction

Both callbacks must be non-null. Passing a valid job to `push` always transfers ownership, including when the queue is stopped or null: Rust synchronously drops a rejected job on the caller. An invalid callback pair returns `-1` without consuming the record; the caller retains ownership.

A successful pop transfers the job entirely to C++. The caller must invoke at most once and drop exactly once, including when invocation throws. Use C++ RAII around the popped record. Failed pops leave output untouched. Successful pops require aligned writable output storage, disjoint from active outputs and queue storage, that does not overwrite another owned job.

Rust calls `drop` only for rejected, cancelled, or final-release pending jobs. No callback runs while Rust holds the queue mutex. Drop callbacks may reenter push, abort, or stop using a still-live handle. They must not throw or unwind across Rust and must support destruction on producer, cancellation, and final-release threads. Callbacks with stricter destruction affinity must arrange that cleanup themselves before they are eligible for submission.

Invocation happens in C++ after Rust returns, with the required worker thread, runtime lock, autorelease pool, and JNI scope. An invocation exception may be handled entirely in C++; it must never cross a Rust ABI frame. There are no unsafe `Send` or `Sync` implementations for JSI values. Moving an opaque cookie does not establish engine-object thread safety; the caller remains responsible for engine and affinity requirements.

### Lifecycle and ordering

A handle must stay live throughout every call borrowing it, including a blocked pop and reentrant drop callbacks. Release each owned handle exactly once. Do not race release of a particular handle with calls borrowing that handle. Give the worker its own cloned handle, or retain one handle inside C++ state shared with the worker for the full duration of its calls.

For shutdown, stop the queue, let the worker finish any already-popped job and exit its loop, then release its handle or shared state. Release alone does not wake a blocked worker. A clone keeps state alive after the original handle is released. Final release destroys remaining pending jobs on the releasing thread; those callbacks must not reenter through the released handle.

FIFO order is enqueue-lock acquisition order. Use one C++ consumer to preserve invocation order. Abort affects only jobs pending when it detaches the FIFO and leaves acceptance open; subsequent and reentrant pushes survive that abort. Stop is permanent and idempotent. Already-popped jobs remain owned by C++ and may finish after stop. Stop does not join the worker or wait for another cancellation call's drop callbacks.

## Observed host results

Recorded on an Apple Silicon macOS host using Rust 1.93.0 on 2026-11-20:

- Rust debug tests: 12 queue ABI tests and 3 immutable-bytes tests passed.
- Rust release tests: the same 15 tests passed.
- Full `cargo test --locked`: all 15 tests passed; rustdoc completed with no doctests.
- C++ debug staticlib smoke: passed with C++20 and strict compiler warnings.
- C++ release staticlib smoke: passed against the optimized staticlib with abort-on-panic and LTO.
- Actual `AsyncQueueImpl` adapter lifetime regression: all three reentrant-destruction cases (`push`, `abortPending`, `stop`) passed normally and under UBSan with an instrumented queue ABI. Each case fails when the adapter's state-lifetime pins are removed.
- Adapter ASan validation remains unverified: the host sanitizer runtime hung before `main`.
- C header: passed strict C11 syntax checking.
- Rust formatting: `cargo +1.93.0 fmt --check` passed.

Queue tests cover FIFO, blocking wakeup, all-waiter shutdown, rejection and cancellation destruction, exactly-once cleanup, clone/final-release lifetime, already-popped ownership, reentrant callbacks, concurrent producer ordering, and push/pop/abort/stop races. The C++ smoke also checks a throwing invocation with RAII cleanup and a worker retaining state after the original handle is released.

The adapter regression compiles the actual C++ adapter against an instrumented ABI to check reentrant lifetime safety. It supplements the real Rust staticlib smoke tests. Its [source header contains the standalone macOS compile command](tests/async_queue_adapter.cpp); add `-fsanitize=undefined -fno-omit-frame-pointer` for the verified UBSan configuration.

These host results establish functional behavior. Mobile latency and binary-size observations are recorded below; saturated-queue throughput, native allocations, and peak memory remain unmeasured. Clippy validation remains incomplete: the approved `clippy-driver` reports `Allowed (Binary)` locally and has a valid on-disk signature, but execution is still killed with `SIGKILL` during Cargo's initial compiler-version probe, including after one normal Santa sync. No lint findings were produced; the host execution issue remains unresolved.

## Host commands

Run from this directory. Build outputs stay under ignored `target/`.

```sh
cargo +1.93.0 fmt --check
cargo +1.93.0 test --locked
cargo +1.93.0 test --release --lib --tests --locked
cargo +1.93.0 clippy --all-targets --locked -- -D warnings

cargo +1.93.0 build --locked
clang++ -std=c++20 -Wall -Wextra -Werror -Wpedantic -pthread -I include \
  tests/queue_ffi.cpp target/debug/libworklets_rust_runtime.a \
  -o target/queue_ffi_smoke
./target/queue_ffi_smoke

cargo +1.93.0 build --release --locked
clang++ -std=c++20 -O2 -Wall -Wextra -Werror -Wpedantic -pthread -I include \
  tests/queue_ffi.cpp target/release/libworklets_rust_runtime.a \
  -o target/queue_ffi_release_smoke
./target/queue_ffi_release_smoke

clang -std=c11 -Wall -Wextra -Werror -Wpedantic -x c -fsyntax-only \
  -I include -include worklets_rust_queue.h /dev/null
```

Tool execution requires normal host software approvals. A blocked formatter, rustdoc, or Clippy executable is a tooling limitation, not a passing check. Use the normal approval process before retrying it.

## Selecting the native backend

For iOS, select Rust at pod-install time. Run from `apps/fabric-example/ios`:

```sh
WORKLETS_RUST_PROTOTYPE=1 bundle exec pod install
```

To restore the C++ baseline, rerun pod install with the variable unset, then rebuild the app:

```sh
env -u WORKLETS_RUST_PROTOTYPE bundle exec pod install
```

Setting or unsetting the variable only when launching an already-built app does not switch its backend. Reinstall pods and rebuild whenever changing the iOS selection.

For Android, select Rust with the Gradle project property. For a direct build, run from `apps/fabric-example/android`:

```sh
./gradlew :app:assembleDebug -PworkletsRustPrototype=true
```

Use `-PworkletsRustPrototype=false` for an explicit C++ baseline build. The default is false when neither the project property nor its environment equivalent is set.

The runtime-test driver starts Gradle itself, so pass the property through its inherited environment. Run from the repository root:

```sh
ORG_GRADLE_PROJECT_workletsRustPrototype=true yarn workspace fabric-example runtime-tests \
  --library worklets --platform android --serial <serial> --only 'rust prototype'
```

Use `ORG_GRADLE_PROJECT_workletsRustPrototype=false` for a baseline driver run. Rebuild for each backend; `--skip-build` reuses an existing build and does not select its backend. Keep other Gradle property sources consistent with the intended backend.

See the [compatibility and benchmark guide](../../../apps/common-app/runtime-tests/worklets/tests/rustPrototype/README.md) for iOS/Android driver commands, suite selection, native backend markers, benchmark output, and comparison requirements.

## Mobile validation

The sibling `../scripts/build-rust-runtime.sh` provides release staticlib builds for iOS device/simulator and Android ABIs; run it with `--help` for targets and NDK arguments.

Observed build evidence on 2026-11-20:

| Target | C++ baseline | Rust prototype | Runtime evidence |
| --- | --- | --- | --- |
| iOS arm64 simulator, Debug app | Build passed | Build passed, including Rust staticlib and final app link | Both backends: 14 passed, 0 failed, 0 skipped on iOS 18.2 |
| Android arm64-v8a, Debug app, NDK 28.2 | Native library and APK builds passed | Native library and APK builds passed | Both backends: 14 passed, 0 failed, 0 skipped on API 35 emulator |
| iOS arm64 device, Rust staticlib | Not applicable | Helper cross-compilation passed with Rust 1.93 and SDK 26.2 | No device app build or physical-device execution |
| iOS arm64 simulator, ReleaseRuntimeTests app | App build passed | App build passed | Both backends: 15 passed, 0 failed, 0 skipped on iOS 18.2 |
| Android arm64-v8a, ReleaseRuntimeTests app | App build passed | App build passed | Both crash after 9 completed tests at the synchronous-error case; no compatibility sign-off |

The iOS builds used Xcode 26.3 and iOS SDK 26.2. An iOS 26.3 simulator stalled at app launch; both compatibility suites subsequently passed on an iPhone 16 simulator running iOS 18.2. Both Android Debug backends passed on the same arm64 API 35 emulator. The AAPT2 and Hermes compiler approval blocks were resolved through the normal approval flow. The Android Release error diagnostic remains unresolved. CocoaPods used the locked version through Bundler, but host Ruby 4.0.6 differs from the repository's pinned 3.3.7; canonical toolchain validation remains outstanding.

The broader existing Worklets suite was started but interrupted to serialize bundling; it is not reported as passing. There were no physical-device runs, allocation-count measurements, or saturated-queue throughput measurements. Separate whole-process memory measurements are reported below. See the [measurement manifest](results/manifest.json) for environment and method. Normal-return benchmark success does not override the Android Release diagnostic failure.

Performance attribution also needs care: the pinned C++ queue copies the submitted `std::function` under its mutex, while this adapter moves it into a heap wrapper before locking. Any scheduling gain may therefore include a callback-copy optimization available to C++ without a rewrite. Synchronous calls bypass the FIFO and cannot benefit from that move. Conversely, Rust string snapshots add a payload copy and an `Arc` plus boxed handle instead of retaining the UTF-8 `std::string`, and job wrappers add allocation overhead. Compare an equivalently optimized C++ queue before treating a measured gain as a reason to change languages.

## iOS Release benchmark observations

Six fresh launches ran in C++, Rust, Rust, C++, C++, Rust order on the same iPhone 16 / iOS 18.2 simulator, with our build work paused. Both backends used identical embedded Worklets bytecode. Each case has 50 samples per run and three runs per backend; the values below are medians of the three reported run p50s. Negative change means lower elapsed time. These are simulator observations, not physical-device performance estimates.

| Mode | Workload | Input | C++ p50 (µs) | Rust p50 (µs) | Change |
| --- | --- | --- | ---: | ---: | ---: |
| sync | noop | reused | 6.85 | 6.76 | -1.28% |
| sync | arguments-roundtrip | fresh | 317.10 | 316.21 | -0.28% |
| sync | arguments-roundtrip | reused | 185.77 | 184.70 | -0.58% |
| sync | closure-roundtrip | fresh | 328.66 | 321.18 | -2.28% |
| sync | closure-roundtrip | reused | 25.99 | 25.85 | -0.55% |
| async | noop | reused | 26.75 | 26.87 | +0.47% |
| async | arguments-roundtrip | fresh | 335.71 | 332.63 | -0.92% |
| async | arguments-roundtrip | reused | 202.79 | 200.96 | -0.90% |
| async | closure-roundtrip | fresh | 340.42 | 336.46 | -1.16% |
| async | closure-roundtrip | reused | 44.50 | 44.29 | -0.47% |

The measured medians are close; this slice does not establish a compelling latency reason for a full rewrite. Run-to-run variation matters: fresh async arguments had Rust run p50s of 332.63, 331.17, and 374.96 µs, versus C++ values of 336.08, 335.71, and 335.08 µs. No statistical-significance claim is made. Sync distributions describe ten-operation batch averages; async calls have one request outstanding, not a saturated queue.

The Release main executable grew from 11,697,472 to 12,105,904 bytes: +408,432 bytes (+3.49%). This measures the executable only, not installed-app size or RSS. Allocation counts were not measured; separate sampled process-memory observations are reported below.

See [raw run manifest](results/ios/runs.json), the adjacent six JSONL files, [p50/p95 comparison and per-run values](results/ios/comparison.json), and [build metadata](results/ios/build-metadata.json).

## Android Release benchmark observations

**The full diagnostic suite did not pass:** both unchanged backends completed nine tests and then crashed with `SIGSEGV` at the synchronous-error probe. The five later tests were not verified in Release. Debug passed all 14 tests on both backends. The sync API documentation does not promise raw thrown-error propagation; the probe tests a desired behavior, not an explicit documented guarantee. This is not evidence of a Rust-only API regression.

Source review found a raw worker-runtime `jsi::JSError` can escape through the shared C++ sync invocation path without recreating its value in the calling runtime. Hermes then consumes that value in the receiving runtime. This is a supported explanation for the crash, not a conclusively proven diagnosis. The Rust queue/storage slice leaves that path unchanged. The probe was not removed or changed to avoid the crash; its original source and both crash logs are retained.

The separate normal-return benchmark suite passed all six fresh launches in C++, Rust, Rust, C++, C++, Rust order on the same arm64 API 35 emulator. The paired APKs contained identical Worklets source and bytecode. No builds or Metro ran during timing, and the iOS simulators were shut down. As above, these are medians of three run p50s, not a significance claim or production-device estimate.

| Mode | Workload | Input | C++ p50 (µs) | Rust p50 (µs) | Change |
| --- | --- | --- | ---: | ---: | ---: |
| sync | noop | reused | 7.20 | 7.46 | +3.65% |
| sync | arguments-roundtrip | fresh | 378.59 | 338.34 | -10.63% |
| sync | arguments-roundtrip | reused | 192.53 | 195.12 | +1.35% |
| sync | closure-roundtrip | fresh | 342.03 | 347.88 | +1.71% |
| sync | closure-roundtrip | reused | 24.46 | 25.02 | +2.28% |
| async | noop | reused | 99.54 | 101.79 | +2.26% |
| async | arguments-roundtrip | fresh | 434.92 | 455.25 | +4.68% |
| async | arguments-roundtrip | reused | 287.46 | 303.46 | +5.57% |
| async | closure-roundtrip | fresh | 439.75 | 523.62 | +19.07% |
| async | closure-roundtrip | reused | 118.67 | 126.21 | +6.36% |

Results were mixed, with nine of ten workload medians higher for Rust and appreciable run-to-run variation. The fresh async closure run p50s were 523.62, 609.38, and 447.12 µs for Rust versus 440.54, 437.83, and 439.75 µs for C++. These data do not establish a performance reason to proceed with a full rewrite.

The packaged arm64 `libworklets.so` grew from 1,475,120 to 2,612,712 bytes: +1,137,592 bytes (+77.12%). The single-ABI APK grew from 43,348,556 to 44,486,148 bytes (+2.62%). These are packaged binary sizes, not allocation counts or RSS.

See [run manifest and raw JSONL files](results/android/benchmarks/manifest.json), [p50/p95 comparison](results/android/comparison.json), [build metadata](results/android/build-metadata.json), [diagnostic warning](results/android/compatibility-warning.json), [C++ crash log](results/android/cpp-release-validation.log), [Rust crash log](results/android/rust-release-validation.log), and [original probe source](results/android/repro/compatibility.test.ts.txt).

## Process memory observations

The same saved Release apps ran the normal-return benchmark suite in six fresh launches per platform, ordered C++, Rust, Rust, C++, C++, Rust. Platforms ran separately with no builds or Metro. Each run passed both benchmark tests and emitted all ten expected backend-marked records. Embedded bytecode and app hashes match the earlier artifacts. These memory-instrumented timings do not replace the earlier latency measurements.

Each run had a five-second idle baseline and a five-second post-workload observation window. Baseline and settled values are medians of samples wholly inside each window's final two seconds; the table reports the median of three runs. MiB means 1,048,576 bytes. Android PSS proportionally accounts for shared pages; iOS simulator RSS is host resident memory. Compare backends within a row, not platforms against one another.

| Whole-process metric | C++ baseline | Rust baseline | C++ settled | Rust settled | Settled Rust change |
| --- | ---: | ---: | ---: | ---: | ---: |
| Android emulator PSS | 82.82 MiB | 83.29 MiB | 256.61 MiB | 263.50 MiB | +6.89 MiB (+2.69%) |
| iOS simulator RSS | 128.66 MiB | 128.42 MiB | 313.05 MiB | 320.08 MiB | +7.03 MiB (+2.25%) |

The settled run ranges did not overlap: Android C++ 256.57–256.69 MiB versus Rust 263.17–263.83 MiB; iOS C++ 311.98–313.34 MiB versus Rust 318.92–320.30 MiB. Median within-run settled-minus-baseline growth was Android 173.75/180.21 MiB and iOS 184.12/191.36 MiB for C++/Rust. Medians of these per-run differences need not equal differences between aggregate medians.

Android's settled RSS was 363.22/370.12 MiB, and its native-heap allocated-byte estimate was 163.90/170.03 MiB for C++/Rust. The latter is an allocator snapshot, not an allocation count, cumulative allocation volume, or attribution to Rust objects. Both variants retain substantial whole-app memory after the workload; allocator retention, runtime caches, reachable objects, and natural GC timing remain unseparated.

Android collected 265 `dumpsys meminfo` snapshots at a 250 ms target cadence (median observed spacing 255 ms, median command cost 47.5 ms). iOS collected 327 `ps` snapshots at a 200 ms target cadence (median observed spacing 204 ms, median command cost 15.0 ms). Only 3–4 workload snapshots qualified per Android run and four per iOS run. Median workload-only sampled peaks were Android PSS 234.05/259.24 MiB and iOS RSS 308.64/313.42 MiB for C++/Rust. These coarse samples miss transients and even fall below settled values; they are not true peaks or useful evidence of a peak-memory improvement.

**This prototype shows no memory saving in this workload.** Settled memory is higher with Rust on both platforms, reinforcing the limited performance-driven no-go. There are only three launches per backend, no forced GC, no allocation attribution, no large-payload/saturated-queue stress, and no physical-device measurements. Post-workload RSS/PSS is not live heap size or proof of a leak; stopping the test workers does not establish that every runtime object has been collected. The Android Release exception diagnostic remains unresolved and was not part of these runs.

Raw observations, logs, source snapshots, app hashes, exclusions, per-run ranges, and aggregation details are preserved in [Android memory results](results/memory/android/summary.json) and [iOS memory results](results/memory/ios/summary.json), with their adjacent collection files. The measured driver snapshot is preserved; afterward, an error-path guard was added so an error during the baseline delay shuts down normally. Focused lifecycle tests cover default behavior, post-done reporter disconnect, and baseline errors.

To reproduce the observation windows, run the existing `runtime-tests:server` with the selected saved Release app, `--only 'rust prototype benchmarks' --start-delay-ms 5000 --finish-delay-ms 5000`, and sample the app PID externally. The driver emits timestamped `memory-phase` records for baseline, workload, settle, and finished. Both flags default to zero; neither changes the app bundle or native backend. The saved collection scripts record this session's absolute artifact/tool paths and must be adjusted when moving machines.

## Decision

**No-go for a full performance-driven rewrite on this evidence.** The opt-in slice is buildable on both platforms and preserves the tested normal behavior, but its measured latency benefit is not compelling, its binaries are larger, and the Android Release error probe remains unresolved in both backends. This does not establish equivalence, prove that Rust is intrinsically slower, or evaluate a complete Rust runtime.

Before expanding the rewrite, resolve the cross-runtime exception diagnostic, compare the inexpensive callback-move change in C++, and profile serialization/allocation costs on physical devices. Keep the prototype opt-in. Memory-safety benefits of a more extensive design require their own assessment; the current slice deliberately leaves JSI and runtime ownership in C++.
