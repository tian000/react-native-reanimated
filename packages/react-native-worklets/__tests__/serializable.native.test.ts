import {
  createSerializable,
  createSerializableArray,
  createSerializableObject,
  createSerializableMap,
  createSerializableSet,
  createSerializableWorklet,
} from 'react-native-worklets';

jest.mock('react-native-worklets/initializers/initializers', () => ({
  init: () => {},
}));

jest.mock('react-native-worklets/WorkletsModule/NativeWorklets', () => {
  const mockSerializable = (value: unknown) => ({
    __serializableRef: true,
    value,
  });
  return {
    WorkletsModule: {
      createSerializableArray: mockSerializable,
      createSerializableArrayBuffer: mockSerializable,
      createSerializableArrayBufferView: mockSerializable,
      createSerializableBigInt: mockSerializable,
      createSerializableBoolean: mockSerializable,
      createSerializableError: mockSerializable,
      createSerializableHostObject: mockSerializable,
      createSerializableImport: mockSerializable,
      createSerializableLEGACY: mockSerializable,
      createSerializableMap: mockSerializable,
      createSerializableNonWorkletFunction: mockSerializable,
      createSerializableNull: mockSerializable,
      createSerializableNumber: mockSerializable,
      createSerializableObject: mockSerializable,
      createSerializableRegExp: mockSerializable,
      createSerializableSet: mockSerializable,
      createSerializableString: mockSerializable,
      createSerializableTurboModuleLike: mockSerializable,
      createSerializableUndefined: mockSerializable,
      createSerializableWorklet: mockSerializable,
      setDynamicFeatureFlag: () => {},
      getStaticFeatureFlag: () => false,
    },
  };
});

class Clazz {}

describe('createSerializable unsupported-type warning', () => {
  const globalWithDev = globalThis as unknown as { __DEV__?: boolean };

  beforeEach(() => {
    jest.spyOn(console, 'warn').mockImplementation();
    globalWithDev.__DEV__ = true;
  });

  afterEach(() => {
    delete globalWithDev.__DEV__;
    jest.restoreAllMocks();
  });

  test('warns without a location for a top-level unsupported value', () => {
    const result = createSerializable(new Clazz());

    expect(result).toHaveProperty('value', undefined);
    expect(console.warn).toHaveBeenCalledTimes(1);
    expect(console.warn).toHaveBeenCalledWith(
      '[Worklets] Cannot copy value of type `Clazz`.'
    );
  });

  test('includes the property path for a value nested in an object', () => {
    createSerializable({ a: { b: new Clazz() } });

    expect(console.warn).toHaveBeenCalledWith(
      '[Worklets] Cannot copy value of type `Clazz`. It was located at `["a"]["b"]`.'
    );
  });

  test('includes the index path for a value nested in an array', () => {
    createSerializable([1, [new Clazz()]]);

    expect(console.warn).toHaveBeenCalledWith(
      '[Worklets] Cannot copy value of type `Clazz`. It was located at `[1][0]`.'
    );
  });

  test('includes the map value path', () => {
    createSerializable(new Map([[0, new Clazz()]]));

    expect(console.warn).toHaveBeenCalledWith(
      '[Worklets] Cannot copy value of type `Clazz`. It was located at `.values()[0]`.'
    );
  });

  test('includes the map key path', () => {
    createSerializable(new Map([[new Clazz(), 1]]));

    expect(console.warn).toHaveBeenCalledWith(
      '[Worklets] Cannot copy value of type `Clazz`. It was located at `.keys()[0]`.'
    );
  });

  test('includes the set value path', () => {
    createSerializable(new Set([new Clazz()]));

    expect(console.warn).toHaveBeenCalledWith(
      '[Worklets] Cannot copy value of type `Clazz`. It was located at `.values()[0]`.'
    );
  });

  test('reconstructs the full path through a Map -> array -> object', () => {
    createSerializable(new Map([[0, [{ someKey: new Clazz() }]]]));

    expect(console.warn).toHaveBeenCalledWith(
      '[Worklets] Cannot copy value of type `Clazz`. It was located at `.values()[0][0]["someKey"]`.'
    );
  });

  test('keeps the path stack balanced after a thrown error', () => {
    const cyclic: unknown[] = [];
    cyclic.push(cyclic);

    expect(() => createSerializable(cyclic)).toThrow(
      'Trying to convert a cyclic object'
    );

    createSerializable({ onlyKey: new Clazz() });

    expect(console.warn).toHaveBeenCalledWith(
      '[Worklets] Cannot copy value of type `Clazz`. It was located at `["onlyKey"]`.'
    );
  });

  test('does not warn outside dev', () => {
    globalWithDev.__DEV__ = false;

    const result = createSerializable(new Clazz());

    expect(result).toHaveProperty('value', undefined);
    expect(console.warn).not.toHaveBeenCalled();
  });
});

describe('createSerializable with `__proto__` key', () => {
  const globalWithDev = globalThis as unknown as { __DEV__?: boolean };

  beforeEach(() => {
    globalWithDev.__DEV__ = false;
  });

  afterEach(() => {
    delete globalWithDev.__DEV__;
  });

  test('keeps `__proto__` as an own property of the cloned object', () => {
    const value = JSON.parse('{"a":{"b":{"__proto__":{}}}}');

    const result = createSerializable(value) as unknown as {
      value: { a: { value: { b: { value: Record<string, unknown> } } } };
    };
    const clonedB = result.value.a.value.b.value;

    expect(Object.prototype.hasOwnProperty.call(clonedB, '__proto__')).toBe(
      true
    );
    expect(clonedB.__proto__).toEqual({ __serializableRef: true, value: {} });
  });
});

describe('snapshot capture scopes', () => {
  const globalWithDev = globalThis as unknown as { __DEV__?: boolean };
  const oldDev = globalWithDev.__DEV__;
  const oldProxy = globalThis.__workletsModuleProxy;
  let captures: number;
  let active: number;
  let maximumActive: number;

  beforeEach(() => {
    globalWithDev.__DEV__ = true;
    captures = 0;
    active = 0;
    maximumActive = 0;
    globalThis.__workletsModuleProxy = {
      ...oldProxy,
      _withSerializableSnapshot<T>(capture: () => T): T {
        captures++;
        active++;
        maximumActive = Math.max(maximumActive, active);
        try {
          return capture();
        } finally {
          active--;
        }
      },
    };
  });

  afterEach(() => {
    globalThis.__workletsModuleProxy = oldProxy;
    globalWithDev.__DEV__ = oldDev;
  });

  test.each([undefined, null, false, true, 0, -0, NaN, 42, 12n, 'text'])(
    'scalar %s avoids a native capture callback',
    (value) => {
      expect(createSerializable(value)).toHaveProperty(
        '__serializableRef',
        true
      );
      expect(captures).toBe(0);
    }
  );

  test('cached public captures reuse their reference without opening a scope', () => {
    const value = { nested: [1, 2] };
    const first = createSerializable(value);
    expect(createSerializable(value)).toBe(first);
    expect(createSerializable(first)).toBe(first);
    expect(captures).toBe(1);
  });

  test('a cache hit inside a getter does not open a nested capture', () => {
    const cached = { nested: [1, 2] };
    const first = createSerializable(cached);
    createSerializable({
      get value() {
        expect(createSerializable(cached)).toBe(first);
        return 3;
      },
    });
    expect(captures).toBe(2);
    expect(maximumActive).toBe(1);
  });

  test('recursive arrays, objects, maps and sets share one capture', () => {
    createSerializable([{ nested: new Map([[1, new Set([2, 3])]]) }]);
    expect(captures).toBe(1);
    expect(maximumActive).toBe(1);
    expect(active).toBe(0);
  });

  test.each([
    () => createSerializableArray([{ nested: [1, 2] }]),
    () => createSerializableObject({ nested: [1, 2] }),
    () => createSerializableMap(new Map([[{ key: 1 }, [2, 3]]])),
    () => createSerializableSet(new Set([{ nested: [1, 2] }])),
  ])('specialized composite entrypoint uses one scope', (capture) => {
    capture();
    expect(captures).toBe(1);
    expect(maximumActive).toBe(1);
    expect(active).toBe(0);
  });

  test.each([
    () => {
      const value = [1, 2];
      return () => createSerializableArray(value);
    },
    () => {
      const value = { nested: [1, 2] };
      return () => createSerializableObject(value);
    },
    () => {
      const value = new Map([[1, 2]]);
      return () => createSerializableMap(value);
    },
    () => {
      const value = new Set([1, 2]);
      return () => createSerializableSet(value);
    },
  ])('specialized cache hits avoid a capture callback', (makeCapture) => {
    const capture = makeCapture();
    const first = capture();
    expect(capture()).toBe(first);
    expect(captures).toBe(1);
  });

  test('the specialized worklet entrypoint captures its closure in one scope', () => {
    const worklet = Object.assign(() => 42, {
      __workletHash: 42,
      __closure: { values: [1, 2, 3] },
      __initData: { code: 'function(){return 42;}' },
    });
    createSerializableWorklet(worklet);
    expect(captures).toBe(1);
    expect(active).toBe(0);
  });

  test('a getter making a public capture gets a nested independent scope', () => {
    let entered = false;
    createSerializable({
      get value() {
        if (!entered) {
          entered = true;
          createSerializable({ independentlyCaptured: [1, 2] });
        }
        return 3;
      },
    });
    expect(captures).toBe(2);
    expect(maximumActive).toBe(2);
    expect(active).toBe(0);
  });

  test('a throwing getter unwinds the capture and the next capture succeeds', () => {
    const error = new Error('capture getter failure');
    expect(() =>
      createSerializable({
        get value() {
          throw error;
        },
      })
    ).toThrow(error);
    expect(active).toBe(0);
    createSerializable([7, 8]);
    expect(captures).toBe(2);
    expect(active).toBe(0);
  });

  test('the flag-off proxy needs no capture hook', () => {
    delete globalThis.__workletsModuleProxy._withSerializableSnapshot;
    expect(createSerializable([1])).toHaveProperty('__serializableRef', true);
    expect(captures).toBe(0);
  });
});
