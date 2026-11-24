import type { WorkletRuntime } from 'react-native-worklets';
import {
  abortWorkletRuntime,
  createSerializable,
  createSynchronizable,
  createWorkletRuntime,
  getRuntimeKind,
  runOnRuntimeAsync,
  runOnRuntimeSync,
  runOnRuntimeSyncWithId,
  RuntimeKind,
  scheduleOnRN,
  scheduleOnRuntime,
} from 'react-native-worklets';

import {
  afterEach,
  beforeEach,
  describe,
  expect,
  notify,
  test,
  waitForNotification,
} from '../../../ReJest/RuntimeTestsApi';
import {
  echoPayload,
  inspectPayload,
  makePayload,
  readBackend,
  TEXT,
} from './fixtures';

type TestGlobals = typeof globalThis & {
  __rustPrototypeOrder: number[];
  __rustPrototypeMapDescriptor?: PropertyDescriptor;
  __rustPrototypeMapReads: number;
  __rustPrototypeNestedResult: number;
  __rustPrototypeBodyRan: boolean;
};
function restoreMapConstructor() {
  'worklet';
  const globals = globalThis as TestGlobals;
  if (globals.__rustPrototypeMapDescriptor) {
    Object.defineProperty(
      globalThis,
      'Map',
      globals.__rustPrototypeMapDescriptor
    );
  }
}
const ABORTED =
  '[Worklets] The Worklet Runtime was aborted or destroyed before the worklet finished.';
const STARTED = 'rust-prototype-abort-started';
const bundleModeTest = globalThis._WORKLETS_BUNDLE_MODE_ENABLED
  ? test
  : test.skip;

describe('Rust prototype public API compatibility (C++ runtime and locks)', () => {
  let runtime: WorkletRuntime;
  let owned: WorkletRuntime[];

  beforeEach(() => {
    owned = [];
    runtime = createWorkletRuntime({
      name: 'rust-prototype-compatibility',
      abortable: true,
      initializer: () => {
        'worklet';
        (globalThis as TestGlobals).__rustPrototypeOrder = [];
      },
    });
    owned.push(runtime);
  });

  afterEach(() => {
    for (const worker of owned) {
      abortWorkletRuntime(worker.runtimeId);
    }
    owned.length = 0;
  });

  test('identifies the build explicitly', () => {
    console.log(
      JSON.stringify({
        type: 'worklets-rust-prototype-compatibility',
        backend: readBackend(),
        dev: __DEV__,
        bundleMode: !!globalThis._WORKLETS_BUNDLE_MODE_ENABLED,
      })
    );
  });

  test('creates an initialized Worker Runtime and executes sync and async arguments', async () => {
    expect(runtime.name).toBe('rust-prototype-compatibility');
    expect(runtime.toString()).toBe(
      '[WorkletRuntime "rust-prototype-compatibility"]'
    );
    expect(
      runOnRuntimeSync(runtime, () => {
        'worklet';
        return getRuntimeKind();
      })
    ).toBe(RuntimeKind.Worker);
    const add = (a: number, b: number) => {
      'worklet';
      return a + b;
    };
    expect(runOnRuntimeSync(runtime, add, 19, 23)).toBe(42);
    expect(await runOnRuntimeAsync(runtime, add, 20, 22)).toBe(42);
  });

  test('executes queued work FIFO without asserting where sync calls interleave', async () => {
    for (let i = 0; i < 64; i++) {
      scheduleOnRuntime(
        runtime,
        (index: number) => {
          'worklet';
          (globalThis as TestGlobals).__rustPrototypeOrder.push(index);
        },
        i
      );
    }
    // This async sentinel belongs to the same FIFO; a sync call is not a fence.
    const order = await runOnRuntimeAsync(runtime, () => {
      'worklet';
      return (globalThis as TestGlobals).__rustPrototypeOrder;
    });
    expect(order).toBe(Array.from({ length: 64 }, (_, index) => index));
  });

  test.each(['sync', 'async'] as const)(
    '%s round-trips nested closure captures and binary arguments',
    async (mode) => {
      const payload = makePayload(7);
      const expected = inspectPayload(payload);
      const capture = () => {
        'worklet';
        return payload;
      };
      for (let pass = 0; pass < 3; pass++) {
        const captured =
          mode === 'sync'
            ? runOnRuntimeSync(runtime, capture)
            : await runOnRuntimeAsync(runtime, capture);
        const argument =
          mode === 'sync'
            ? runOnRuntimeSync(runtime, echoPayload, payload)
            : await runOnRuntimeAsync(runtime, echoPayload, payload);
        expect(inspectPayload(captured)).toBe(expected);
        expect(inspectPayload(argument)).toBe(expected);
      }
    }
  );

  test('preserves scalar values and Unicode strings in both directions', async () => {
    const values = {
      text: TEXT,
      empty: '',
      yes: true,
      no: false,
      nil: null,
      missing: undefined,
      number: 12.5,
    };
    const result = await runOnRuntimeAsync(runtime, () => {
      'worklet';
      return {
        values,
        scalars: Array.from(values.text).map((char) => char.codePointAt(0)),
      };
    });
    expect(result.values).toBe(values);
    expect(result.scalars).toBe(
      Array.from(TEXT).map((char) => char.codePointAt(0))
    );
    const special = [-0, NaN, Infinity, -Infinity];
    const echoed = runOnRuntimeSync(
      runtime,
      (numbers: number[]) => {
        'worklet';
        return numbers;
      },
      special
    );
    expect(Object.is(echoed[0], -0)).toBe(true);
    expect(Number.isNaN(echoed[1])).toBe(true);
    expect(echoed[2] === Infinity).toBe(true);
    expect(echoed[3] === -Infinity).toBe(true);
  });

  test('keeps object argument mutations local and reuses the serialized snapshot', async () => {
    const original = { nested: { count: 1 }, labels: [TEXT] };
    const snapshot = createSerializable(original);
    expect(createSerializable(original) === snapshot).toBe(true);
    const mutate = (value: typeof original) => {
      'worklet';
      const before = value.nested.count;
      value.nested.count = 9;
      value.labels.push('worker');
      return { before, after: value.nested.count, labels: value.labels };
    };
    for (let pass = 0; pass < 3; pass++) {
      const result = await runOnRuntimeAsync(runtime, mutate, original);
      expect(result).toBe({ before: 1, after: 9, labels: [TEXT, 'worker'] });
      expect(original).toBe({ nested: { count: 1 }, labels: [TEXT] });
    }
  });

  test('reconstructs distinct mutable empty arguments on every invocation', () => {
    const first: number[] = [];
    const second: number[] = [];
    const left: Record<string, number> = {};
    const right: Record<string, number> = {};
    const mutate = (
      a: number[],
      b: number[],
      x: Record<string, number>,
      y: Record<string, number>
    ) => {
      'worklet';
      const before = [
        a.length,
        b.length,
        Object.keys(x).length,
        Object.keys(y).length,
      ];
      const distinct = a !== b && x !== y;
      a.push(42);
      x.changed = 1;
      return { before, distinct, a, b, x, y };
    };
    for (let pass = 0; pass < 2; pass++) {
      expect(
        runOnRuntimeSync(runtime, mutate, first, second, left, right)
      ).toBe({
        before: [0, 0, 0, 0],
        distinct: true,
        a: [42],
        b: [],
        x: { changed: 1 },
        y: {},
      });
      expect([first, second, left, right]).toBe([[], [], {}, {}]);
    }
  });

  test('resumes a nonempty snapshot after reentrant empty-container capture', () => {
    const child = { text: 'outer snapshot', values: [7, 8] };
    const input = [child, child];
    let entered = false;
    let observed: number[] = [];
    Object.defineProperty(input, '1', {
      configurable: true,
      enumerable: true,
      get() {
        if (!entered) {
          entered = true;
          const emptyArray: number[] = [];
          const emptyObject: Record<string, number> = {};
          createSerializable(emptyArray);
          createSerializable(emptyObject);
          observed = runOnRuntimeSync(
            runtime,
            (array: number[], object: Record<string, number>) => {
              'worklet';
              return [array.length, Object.keys(object).length];
            },
            emptyArray,
            emptyObject
          );
        }
        return child;
      },
    });
    createSerializable(input);
    expect(entered).toBe(true);
    expect(observed).toBe([0, 0]);
    expect(
      runOnRuntimeSync(
        runtime,
        (values: typeof input) => {
          'worklet';
          return values.map((value) => [value.text, ...value.values]);
        },
        input
      )
    ).toBe([
      ['outer snapshot', 7, 8],
      ['outer snapshot', 7, 8],
    ]);
  });

  test('publishes an earlier child during a reentrant capture and resumes the outer snapshot', () => {
    const child = { text: 'arena child', values: [1, 2, 3] };
    const input = [child, child];
    let entered = false;
    let observed = '';
    Object.defineProperty(input, '1', {
      configurable: true,
      enumerable: true,
      get() {
        if (!entered) {
          entered = true;
          observed = runOnRuntimeSync(
            runtime,
            (value: typeof child) => {
              'worklet';
              return `${value.text}:${value.values.join(',')}`;
            },
            child
          );
        }
        return child;
      },
    });
    createSerializable(input);
    expect(observed).toBe('arena child:1,2,3');
    expect(
      runOnRuntimeSync(
        runtime,
        (values: typeof input) => {
          'worklet';
          return values.map((value) => [value.text, ...value.values]);
        },
        input
      )
    ).toBe([
      ['arena child', 1, 2, 3],
      ['arena child', 1, 2, 3],
    ]);
  });

  test('keeps cached children usable after an interrupted capture', async () => {
    const child = { text: 'escaped arena child', values: [7, 8] };
    const input = [child, child];
    Object.defineProperty(input, '1', {
      get() {
        throw new Error('interrupted arena capture');
      },
    });
    await expect(() => createSerializable(input)).toThrow(
      'interrupted arena capture'
    );
    expect(
      runOnRuntimeSync(
        runtime,
        (value: typeof child) => {
          'worklet';
          return [value.text, ...value.values];
        },
        child
      )
    ).toBe(['escaped arena child', 7, 8]);
    expect(
      runOnRuntimeSync(
        runtime,
        (values: number[]) => {
          'worklet';
          return values;
        },
        [9, 10]
      )
    ).toBe([9, 10]);
  });

  test('combines cached snapshots and identity-sensitive functions with fresh arena values', async () => {
    const shared = { text: TEXT, values: [3, 4] };
    createSerializable(shared);
    const fn = (value: number) => {
      'worklet';
      return value + 1;
    };
    const mixed = { shared, fn };
    const input = { first: [1, 2], mixed, again: mixed, shared };
    const snapshot = createSerializable(input);
    expect(createSerializable(input) === snapshot).toBe(true);
    expect(
      await runOnRuntimeAsync(
        runtime,
        (value: typeof input) => {
          'worklet';
          return [
            value.mixed.fn(value.shared.values[0]),
            value.again.shared.text,
            ...value.first,
          ];
        },
        input
      )
    ).toBe([4, TEXT, 1, 2]);
  });

  bundleModeTest(
    'keeps borrowed native children valid during reconstruction reentry',
    () => {
      const runtimeId = runtime.runtimeId;
      const input = {
        first: [1, 2],
        map: new Map([['answer', 42]]),
        fn: (value: number) => {
          'worklet';
          return value + 1;
        },
        last: [9, 10],
      };
      try {
        runOnRuntimeSync(runtime, () => {
          'worklet';
          const globals = globalThis as TestGlobals;
          const OriginalMap = Map;
          globals.__rustPrototypeMapDescriptor =
            Object.getOwnPropertyDescriptor(globalThis, 'Map');
          globals.__rustPrototypeMapReads = 0;
          globals.__rustPrototypeNestedResult = 0;
          let active = false;
          Object.defineProperty(globalThis, 'Map', {
            configurable: true,
            get() {
              // Incidental Map reads in the nested call must not recurse forever.
              if (active) {
                return OriginalMap;
              }
              active = true;
              globals.__rustPrototypeMapReads++;
              try {
                globals.__rustPrototypeNestedResult = runOnRuntimeSyncWithId(
                  runtimeId,
                  (value: number) => {
                    'worklet';
                    return value + 1;
                  },
                  40
                );
              } finally {
                active = false;
              }
              return OriginalMap;
            },
          });
        });
        expect(
          runOnRuntimeSync(
            runtime,
            (value: typeof input) => {
              'worklet';
              const globals = globalThis as TestGlobals;
              return {
                values: [
                  value.first[0],
                  value.map.get('answer'),
                  value.fn(4),
                  value.last[0],
                ],
                nested: globals.__rustPrototypeNestedResult,
                reentered: globals.__rustPrototypeMapReads > 0,
              };
            },
            input
          )
        ).toBe({ values: [1, 42, 5, 9], nested: 41, reentered: true });
      } finally {
        runOnRuntimeSync(runtime, restoreMapConstructor);
      }
    }
  );

  // Debug reports uncaught JSI errors through the native error logger.
  if (!__DEV__) {
    test('recovers after a native child reconstruction throws in Release', () => {
      const input = { before: [1], map: new Map([['answer', 42]]), after: [9] };
      let caught: unknown;
      try {
        runOnRuntimeSync(runtime, () => {
          'worklet';
          const globals = globalThis as TestGlobals;
          globals.__rustPrototypeMapDescriptor =
            Object.getOwnPropertyDescriptor(globalThis, 'Map');
          globals.__rustPrototypeBodyRan = false;
          Object.defineProperty(globalThis, 'Map', {
            configurable: true,
            get() {
              throw new Error('native child reconstruction failure');
            },
          });
        });
        try {
          runOnRuntimeSync(
            runtime,
            (value: typeof input) => {
              'worklet';
              (globalThis as TestGlobals).__rustPrototypeBodyRan = true;
              return value.map.get('answer');
            },
            input
          );
        } catch (error) {
          caught = error;
        }
      } finally {
        runOnRuntimeSync(runtime, restoreMapConstructor);
      }
      expect(caught instanceof Error).toBe(true);
      if (caught instanceof Error) {
        expect(caught.message).toBe('native child reconstruction failure');
      }
      expect(
        runOnRuntimeSync(
          runtime,
          (value: typeof input) => {
            'worklet';
            return {
              bodyRan: (globalThis as TestGlobals).__rustPrototypeBodyRan,
              values: [
                value.before[0],
                value.map.get('answer'),
                value.after[0],
              ],
            };
          },
          input
        )
      ).toBe({ bodyRan: false, values: [1, 42, 9] });
    });
  }

  test('copies buffers at serialization, isolating source and destination mutations', async () => {
    const source = new Uint8Array([0, 127, 128, 255]);
    const bufferRef = createSerializable(source.buffer);
    const viewRef = createSerializable(source);
    // Binary sources remain mutable in Debug too. Re-serializing the same
    // object uses the cached snapshot; a new view/buffer captures new bytes.
    source[0] = 99;
    expect(createSerializable(source.buffer) === bufferRef).toBe(true);
    expect(createSerializable(source) === viewRef).toBe(true);
    const mutateBuffer = (buffer: ArrayBuffer) => {
      'worklet';
      const bytes = new Uint8Array(buffer);
      const before = Array.from(bytes);
      bytes[1] = 33;
      return { before, after: Array.from(bytes) };
    };
    const readView = (view: Uint8Array) => {
      'worklet';
      return Array.from(view);
    };
    for (let pass = 0; pass < 3; pass++) {
      expect(runOnRuntimeSync(runtime, mutateBuffer, source.buffer)).toBe({
        before: [0, 127, 128, 255],
        after: [0, 33, 128, 255],
      });
      expect(await runOnRuntimeAsync(runtime, readView, source)).toBe([
        0, 127, 128, 255,
      ]);
      expect(Array.from(source)).toBe([99, 127, 128, 255]);
    }
    expect(await runOnRuntimeAsync(runtime, readView, source.slice())).toBe([
      99, 127, 128, 255,
    ]);
  });

  test('rejects async errors with their message and leaves the worker usable', async () => {
    const message = `prototype error ${TEXT}`;
    const result = await runOnRuntimeAsync(runtime, () => {
      'worklet';
      throw new TypeError(message);
    }).then(
      () => 'unexpected resolution',
      (error: Error) => error.message
    );
    expect(result).toBe(message);
    expect(
      await runOnRuntimeAsync(runtime, () => {
        'worklet';
        return 42;
      })
    ).toBe(42);
  });

  // Debug routes uncaught sync worklet errors to the native error logger.
  // Probe Release propagation; the public API does not document this guarantee.
  // The original C++/queue-only Rust builds crashed here on Android Release.
  // Keep the message probe and verify the detached error belongs to the caller.
  if (!__DEV__) {
    test('propagates a synchronous worklet error in Release', async () => {
      await expect(() =>
        runOnRuntimeSync(runtime, () => {
          'worklet';
          throw new Error('prototype synchronous failure');
        })
      ).toThrow('prototype synchronous failure');
      let caught: unknown;
      try {
        runOnRuntimeSync(runtime, () => {
          'worklet';
          throw new Error('caller-owned synchronous failure');
        });
      } catch (error) {
        caught = error;
      }
      expect(caught instanceof Error).toBe(true);
      if (caught instanceof Error) {
        expect(caught.message).toBe('caller-owned synchronous failure');
        expect(typeof caught.stack).toBe('string');
      }

      expect(
        runOnRuntimeSync(runtime, () => {
          'worklet';
          return 42;
        })
      ).toBe(42);
    });
  }

  bundleModeTest(
    'allows nested sync calls on the same locked runtime',
    async () => {
      const value = await runOnRuntimeAsync(runtime, () => {
        'worklet';
        return (
          runOnRuntimeSync(runtime, () => {
            'worklet';
            return (
              runOnRuntimeSync(runtime, () => {
                'worklet';
                return 40;
              }) + 1
            );
          }) + 1
        );
      });
      expect(value).toBe(42);
    }
  );

  bundleModeTest(
    'allows nested sync A to B to A with existing C++ locks',
    async () => {
      const other = createWorkletRuntime({
        name: 'rust-prototype-nested',
        abortable: true,
      });
      owned.push(other);
      const value = await runOnRuntimeAsync(runtime, () => {
        'worklet';
        return runOnRuntimeSync(other, () => {
          'worklet';
          return runOnRuntimeSync(runtime, () => {
            'worklet';
            return 42;
          });
        });
      });
      expect(value).toBe(42);
    }
  );

  test('finishes the running job and rejects queued work when aborted', async () => {
    const release = createSynchronizable(false);
    const pendingRan = createSynchronizable(false);
    const onStarted = () => notify(STARTED);
    const running = runOnRuntimeAsync(runtime, () => {
      'worklet';
      scheduleOnRN(onStarted);
      while (!release.getBlocking()) {
        // Handshake: the RN test aborts before releasing this active job.
      }
      return TEXT;
    });
    // Attach rejection handlers immediately; abort may reject before we await.
    const runningResult = running.then(
      (value) => value,
      (error: Error) => error.message
    );
    const pendingResult = runOnRuntimeAsync(runtime, () => {
      'worklet';
      pendingRan.setBlocking(true);
      return 'unexpected execution';
    }).then(
      (value) => value,
      (error: Error) => error.message
    );
    try {
      await waitForNotification(STARTED);
      expect(abortWorkletRuntime(runtime.runtimeId)).toBe(true);
    } finally {
      release.setBlocking(true);
    }
    expect(await runningResult).toBe(TEXT);
    expect(await pendingResult).toBe(ABORTED);
    expect(pendingRan.getBlocking()).toBe(false);
  });

  test('rejects new async and sync calls after an idempotent abort', async () => {
    expect(abortWorkletRuntime(runtime.runtimeId)).toBe(true);
    expect(abortWorkletRuntime(runtime.runtimeId)).toBe(true);
    const result = await runOnRuntimeAsync(runtime, () => {
      'worklet';
      return 1;
    }).then(
      () => 'unexpected resolution',
      (error: Error) => error.message
    );
    expect(result).toBe(ABORTED);
    await expect(() =>
      runOnRuntimeSync(runtime, () => {
        'worklet';
        return 1;
      })
    ).toThrow('aborted');
  });

  const gcTest = typeof globalThis.gc === 'function' ? test : test.skip;
  gcTest(
    'keeps returned storage valid across short-lived runtime teardown and GC',
    async () => {
      for (let i = 0; i < 4; i++) {
        const returned = await useShortLivedRuntime(i);
        // The helper has dropped its runtime handle. Request GC, yielding as in
        // the existing cleanup tests; do not assert a collection deadline.
        for (let pass = 0; pass < 3; pass++) {
          globalThis.gc?.();
          await new Promise((resolve) => setTimeout(resolve, 0));
        }
        expect(inspectPayload(returned)).toBe(inspectPayload(makePayload(i)));
        expect(
          inspectPayload(
            await runOnRuntimeAsync(runtime, echoPayload, returned)
          )
        ).toBe(inspectPayload(makePayload(i)));
      }
    }
  );
});

async function useShortLivedRuntime(seed: number) {
  const runtime = createWorkletRuntime({
    name: 'rust-prototype-short-lived',
    abortable: true,
  });
  const payload = makePayload(seed);
  try {
    return await runOnRuntimeAsync(runtime, () => {
      'worklet';
      return payload;
    });
  } finally {
    abortWorkletRuntime(runtime.runtimeId);
  }
}
