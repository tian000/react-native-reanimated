// Valid Unicode scalars, including embedded NUL, combining marks, astral
// characters and the largest scalar. Do not assert lone-surrogate behavior:
// the existing JSI string path converts through UTF-8.
export const TEXT = 'ASCII\0café e\u0301 Ελληνικά 中文 🦀🚀 \u{10ffff}';

export function makePayload(seed = 0) {
  const bytes = new Uint8Array(4096);
  for (let i = 0; i < bytes.length; i++) {
    bytes[i] = (i + seed) % 256;
  }
  const words = new Uint16Array([0, 1, 32768, 65535, 42, 0]);
  return {
    seed,
    text: TEXT.repeat(16),
    nested: {
      empty: '',
      rows: Array.from({ length: 16 }, (_, index) => ({
        label: `${TEXT}:${seed}:${index}`,
        values: [index, -index, seed + 0.5],
        enabled: index % 2 === 0,
        absent: undefined,
        nullable: null,
      })),
    },
    bytes: new Uint8Array(bytes.buffer, 7, 257),
    words: new Uint16Array(words.buffer, 2, 4),
    floats: new Float64Array([-0, 0.5, -123.25, Infinity, -Infinity, NaN]),
    view: new DataView(bytes.buffer, 11, 17),
    buffer: bytes.buffer,
    emptyBuffer: new ArrayBuffer(0),
  };
}

export type Payload = ReturnType<typeof makePayload>;

export function echoPayload(value: Payload) {
  'worklet';
  return value;
}

// Normalize binary data before comparing with ReJest; JSON alone would hide
// typed-array constructors, offsets, undefined, NaN, infinities and -0.
export function inspectPayload(value: Payload) {
  'worklet';
  return {
    seed: value.seed,
    text: value.text,
    rows: value.nested.rows.map((row) => ({
      ...row,
      absentIsUndefined: row.absent === undefined,
    })),
    empty: value.nested.empty,
    types: [
      value.bytes instanceof Uint8Array,
      value.words instanceof Uint16Array,
      value.floats instanceof Float64Array,
      value.view instanceof DataView,
      value.buffer instanceof ArrayBuffer,
      value.emptyBuffer instanceof ArrayBuffer,
    ],
    offsets: [
      value.bytes.byteOffset,
      value.words.byteOffset,
      value.view.byteOffset,
    ],
    lengths: [value.bytes.length, value.words.length, value.view.byteLength],
    bytes: Array.from(value.bytes),
    words: Array.from(value.words),
    floats: [
      Object.is(value.floats[0], -0),
      value.floats[1] === 0.5,
      value.floats[2] === -123.25,
      value.floats[3] === Infinity,
      value.floats[4] === -Infinity,
      Number.isNaN(value.floats[5]),
    ],
    view: Array.from(
      new Uint8Array(
        value.view.buffer,
        value.view.byteOffset,
        value.view.byteLength
      )
    ),
    buffer: Array.from(new Uint8Array(value.buffer)),
    emptyBufferLength: value.emptyBuffer.byteLength,
  };
}

export function readBackend(): 'rust' | 'cpp' {
  const flag = (
    globalThis as typeof globalThis & {
      __workletsRustPrototype?: unknown;
    }
  ).__workletsRustPrototype;
  if (typeof flag !== 'boolean') {
    throw new Error(
      'Install boolean globalThis.__workletsRustPrototype on the RN runtime (false = C++, true = Rust) before running the prototype suites.'
    );
  }
  return flag ? 'rust' : 'cpp';
}
