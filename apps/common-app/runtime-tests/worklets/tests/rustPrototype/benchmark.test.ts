import { Platform } from 'react-native';
import type { WorkletRuntime } from 'react-native-worklets';
import {
  abortWorkletRuntime,
  createWorkletRuntime,
  runOnRuntimeAsync,
  runOnRuntimeSync,
} from 'react-native-worklets';

import { describe, expect, test } from '../../../ReJest/RuntimeTestsApi';
import type { Payload } from './fixtures';
import {
  echoPayload,
  inspectPayload,
  makePayload,
  readBackend,
  TEXT,
} from './fixtures';

const WARMUP_ITERATIONS = 20;
const SAMPLE_COUNT = 50;
type Mode = 'sync' | 'async';
type Workload = 'noop' | 'arguments-roundtrip' | 'closure-roundtrip';
type Cache = 'fresh' | 'reused';
type Operation = () => unknown;

function noop() {
  'worklet';
}

function makeCapture(payload: Payload) {
  return () => {
    'worklet';
    return payload;
  };
}

function makePreparer(
  runtime: WorkletRuntime,
  mode: Mode,
  workload: Workload,
  cache: Cache
): () => Operation {
  if (workload === 'noop') {
    return () =>
      mode === 'sync'
        ? () => runOnRuntimeSync(runtime, noop)
        : () => runOnRuntimeAsync(runtime, noop);
  }
  const sharedPayload = cache === 'reused' ? makePayload(17) : undefined;
  if (workload === 'arguments-roundtrip') {
    return () => {
      const payload = sharedPayload ?? makePayload(17);
      return mode === 'sync'
        ? () => runOnRuntimeSync(runtime, echoPayload, payload)
        : () => runOnRuntimeAsync(runtime, echoPayload, payload);
    };
  }
  const sharedCapture = sharedPayload ? makeCapture(sharedPayload) : undefined;
  return () => {
    const capture = sharedCapture ?? makeCapture(makePayload(17));
    return mode === 'sync'
      ? () => runOnRuntimeSync(runtime, capture)
      : () => runOnRuntimeAsync(runtime, capture);
  };
}

function distribution(samples: number[]) {
  const sorted = [...samples].sort((a, b) => a - b);
  const mean = samples.reduce((sum, value) => sum + value, 0) / samples.length;
  const percentile = (p: number) => sorted[Math.ceil(p * sorted.length) - 1];
  return {
    min: sorted[0],
    p50: percentile(0.5),
    p90: percentile(0.9),
    p95: percentile(0.95),
    p99: percentile(0.99),
    max: sorted[sorted.length - 1],
    mean,
    standardDeviation: Math.sqrt(
      samples.reduce((sum, value) => sum + (value - mean) ** 2, 0) /
        samples.length
    ),
  };
}

describe('Rust prototype opt-in API benchmark (no timing assertions)', () => {
  test.each(['sync', 'async'] as const)(
    '%s no-op and serialization distributions',
    async (mode) => {
      // Missing instrumentation must never silently label a Rust build as C++.
      const backend = readBackend();
      const runId = `${backend}-${mode}-${Date.now()}`;
      const runtime = createWorkletRuntime({
        name: `rust-prototype-benchmark-${mode}`,
        abortable: true,
      });
      try {
        await benchmark(runtime, mode, 'noop', 'reused', backend, runId);
        for (const workload of [
          'arguments-roundtrip',
          'closure-roundtrip',
        ] as const) {
          for (const cache of ['fresh', 'reused'] as const) {
            await benchmark(runtime, mode, workload, cache, backend, runId);
          }
        }
      } finally {
        abortWorkletRuntime(runtime.runtimeId);
      }
    }
  );
});

async function benchmark(
  runtime: WorkletRuntime,
  mode: Mode,
  workload: Workload,
  cache: Cache,
  backend: 'rust' | 'cpp',
  runId: string
) {
  // Batch sync calls to expose sub-millisecond operations on coarse clocks.
  // Async samples are completed round trips, with one outstanding call.
  const operationsPerSample = mode === 'sync' ? 10 : 1;
  // Prepare only the values used by the workload. No-op creates no fixture;
  // argument round trips create no unused captured worklet. Source allocation
  // remains outside the timer, and can still affect subsequent natural GC.
  const prepare = makePreparer(runtime, mode, workload, cache);
  let lastResult: unknown;
  for (let i = 0; i < WARMUP_ITERATIONS; i++) {
    const operation = prepare();
    lastResult = mode === 'sync' ? operation() : await operation();
  }

  const sampleTotalsMs: number[] = [];
  for (let sample = 0; sample < SAMPLE_COUNT; sample++) {
    const operations = Array.from({ length: operationsPerSample }, prepare);
    const start = performance.now();
    if (mode === 'sync') {
      for (const operation of operations) {
        lastResult = operation();
      }
    } else {
      for (const operation of operations) {
        lastResult = await operation();
      }
    }
    sampleTotalsMs.push(performance.now() - start);
  }
  // Check observable output after timing. No threshold, ratio or speedup is
  // asserted. Every sample includes public-API wrappers, JSI and result copy.
  if (workload === 'noop') {
    expect(lastResult === undefined).toBe(true);
  } else {
    expect(inspectPayload(lastResult as Payload)).toBe(
      inspectPayload(makePayload(17))
    );
  }
  const samplesMsPerOperation = sampleTotalsMs.map(
    (total) => total / operationsPerSample
  );
  console.log(
    JSON.stringify({
      type: 'worklets-rust-prototype-benchmark',
      schemaVersion: 1,
      runId,
      backend,
      scope: 'public-api-worker-fifo-and-immutable-storage',
      platform: Platform.OS,
      platformVersion: Platform.Version,
      dev: __DEV__,
      bundleMode: !!globalThis._WORKLETS_BUNDLE_MODE_ENABLED,
      clock: 'RN performance.now',
      mode,
      workload,
      cache,
      coldDefinition:
        'Fresh payload per operation; closure workload also creates a fresh captured function; runtime, code and API paths warmed',
      warmDefinition:
        'Workload source identities reused after warmup; result serialization still included',
      timingBoundary:
        'public API invocation through return to RN; async includes promise settlement',
      excluded: [
        'runtime creation',
        'source payload allocation',
        'source closure allocation',
        'validation',
        'logging',
      ],
      allocationMeasurement: {
        status: 'not-measured',
        nativeAllocationCount: null,
        nativeAllocatedBytes: null,
        reason:
          'Unchanged public APIs expose no comparable C++/Rust allocator counters; latency and payload size are not allocation measurements',
        timedEffects:
          'Serialization, destination materialization and result copies allocate inside the timing boundary',
        gcPolicy:
          'Natural collection; source allocation outside the timer can still induce GC during a timed sample',
        retentionPolicy:
          'Harness retains only the latest result; runtime and serializer caches can retain values until teardown',
      },
      payload:
        workload === 'noop'
          ? null
          : {
              bufferBytes: 4096,
              rows: 16,
              textUtf16Units: TEXT.length * 16,
              typedArrays: [
                'Uint8Array(offset=7,length=257)',
                'Uint16Array(offset=2,length=4)',
                'Float64Array(length=6)',
                'DataView(offset=11,byteLength=17)',
              ],
            },
      warmupIterations: WARMUP_ITERATIONS,
      sampleCount: SAMPLE_COUNT,
      operationsPerSample,
      maxOutstandingCalls: 1,
      sampleTotalsMs,
      samplesMsPerOperation,
      distributionMsPerOperation: distribution(samplesMsPerOperation),
    })
  );
}
