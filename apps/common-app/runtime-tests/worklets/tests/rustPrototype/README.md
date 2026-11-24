# Rust prototype API gate

These ReJest suites exercise unchanged public APIs on device. The Rust build replaces the portable native core, including contiguous snapshot
arenas for ordinary values. C++ retains the JSI runtime, runtime locking and
platform/API integration. See the current [arena implementation and results](../../../../../../packages/react-native-worklets/rust-runtime/ARENA.md).

Install `globalThis.__workletsRustPrototype` as a boolean on the **React Native
runtime before importing/running the suites**: `false` for baseline C++, `true`
for Rust. The benchmark fails if the global is absent or has another type. It
never guesses the backend from timings or the suite name. No test requires this
global on worker runtimes.

Use the existing driver from the repository root, with a separately built app
for each backend:

```sh
yarn workspace fabric-example runtime-tests --library worklets --platform ios --udid <udid> --only 'rust prototype'
yarn workspace fabric-example runtime-tests --library worklets --platform ios --udid <udid> --configuration ReleaseRuntimeTests --only 'rust prototype'
yarn workspace fabric-example runtime-tests --library worklets --platform ios --udid <udid> --configuration ReleaseRuntimeTests --only 'rust prototype benchmarks'
```

Android uses `--platform android --serial <serial>` instead of the iOS platform
and device flags. Rebuild when switching the native backend; `--skip-build`
does not select it. The correctness suite is enabled by default. Benchmarks use
`skipByDefault: true`, including with `--full`, and run only when explicitly
selected (or manually selected in the existing suite UI).

Correctness covers worker initialization, sync/async execution, FIFO scheduling,
closure/argument/result serialization, Unicode scalars including embedded NUL,
nested objects, binary types/offsets, repeated snapshots, mutation isolation,
errors, nested synchronous calls, abort and storage surviving runtime teardown.
Nested sync tests require Bundle Mode and are reported skipped otherwise.
Uncaught sync errors are tested in Release because Debug sends them to the
native error logger. Raw synchronous error propagation is a diagnostic probe,
not an explicit documented API guarantee. The original queue-only prototype
crashed both backends on Android Release; the shared bridge now recreates the
error in the caller runtime, and current Release tests check Error identity,
message and stack. Arena regressions also cover reentrant early-child reads,
cached children surviving an interrupted capture, and mixed cached/function graphs.
The teardown test requests GC and is skipped if `gc` is
unavailable; it checks data validity, without asserting collection deadlines or
memory reclamation. Abort tests use a running-job handshake and promise
settlement, with no sleeps to infer queue state.

Each benchmark case emits one JSON object on one console line with
`type: "worklets-rust-prototype-benchmark"` and `schemaVersion: 1`. The existing
driver forwards these lines. There are ten records per complete benchmark run:
sync/async no-op plus argument and closure round trips with fresh/reused inputs.
Each records the backend, platform, Debug/Release and Bundle Mode, timing
boundary, warmup count, raw sample totals, milliseconds per operation and
min/median/p90/p95/p99/max/mean/standard deviation. Sync samples contain ten
operations; their distribution describes batch averages. Async samples contain
one completed call with one outstanding request, measuring latency rather than
queue-saturation throughput. Zero-length timing samples remain in the output.

"Cold" means first serialization of each fresh source payload/captured
function on an already warmed runtime; it does not mean cold app startup,
runtime creation or uncached worklet code. "Warm" reuses source identities after
warmup, allowing existing caches to participate. Both include return-value
serialization/copying. Source allocation, runtime creation, assertions and JSON
logging are outside timing. The representative payload contains nested rows,
Unicode text and a 4 KiB binary buffer with offset views.

These are latency measurements. `allocationMeasurement.status` is
`"not-measured"`, and native allocation counts/bytes are explicitly `null`.
The unchanged public APIs expose no comparable C++/Rust allocator counters.
Source creation is outside the timer, while serialization, destination values
and result copies allocate inside it. Natural GC is allowed: even source
allocation outside the timer can induce collection inside a later sample.
No-op cases allocate no representative payload, and argument cases create no
unused captured worklet during preparation.
Only the latest result is retained by the benchmark harness; runtime and
serializer caches may retain additional values until teardown. Offset views
can each serialize their entire backing buffer, so the source buffer size is
not a count of copied or allocated bytes.

An allocation go/no-go requires separate native profiler evidence for both
builds covering C++ and Rust allocations, peak/live bytes, and release after
teardown. JS heap snapshots alone omit native storage; before/after heap deltas
also mix allocation, retention and collection. Use the named workload and cache
cases to correlate profiler captures with the latency records. The JSON does
not claim allocation savings or memory-reclamation guarantees.

Run both builds with the same device, engine, build configuration and Bundle
Mode, repeating full runs with backend order alternated. Compare distributions
by mode/workload/cache; do not interpret a Debug run as production performance.
There are no performance assertions and no generated speedup claims. These
public API workloads include the existing JS/JSI/runtime costs, so a FIFO or
storage improvement may have little effect on total latency. Device results
must be collected before making a go/no-go performance decision.
