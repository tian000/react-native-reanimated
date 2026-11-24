import { Platform } from 'react-native';
import {
  abortWorkletRuntime,
  createWorkletRuntime,
  runOnRuntimeSync,
} from 'react-native-worklets';

import { describe, expect, test } from '../../../ReJest/RuntimeTestsApi';
import { readBackend } from './fixtures';

const OPERATION_COUNT = 100_000;
function noop() {
  'worklet';
}

describe('Rust prototype diagnostic no-op CPU profile', () => {
  test('repeats public synchronous no-op calls for sampling', () => {
    const backend = readBackend();
    const runtime = createWorkletRuntime({
      name: 'rust-noop-profile',
      abortable: true,
    });
    try {
      for (let i = 0; i < 20; i++) {
        runOnRuntimeSync(runtime, noop);
      }
      const startEpochMs = Date.now();
      const start = performance.now();
      let last;
      for (let i = 0; i < OPERATION_COUNT; i++) {
        last = runOnRuntimeSync(runtime, noop);
      }
      const elapsedMs = performance.now() - start;
      const finishEpochMs = Date.now();
      expect(last === undefined).toBe(true);
      console.log(
        JSON.stringify({
          type: 'worklets-rust-noop-profile',
          schemaVersion: 1,
          backend,
          platform: Platform.OS,
          dev: __DEV__,
          bundleMode: !!globalThis._WORKLETS_BUNDLE_MODE_ENABLED,
          operationCount: OPERATION_COUNT,
          warmupCount: 20,
          startEpochMs,
          finishEpochMs,
          elapsedMs,
          diagnosticOnly: true,
        })
      );
    } finally {
      abortWorkletRuntime(runtime.runtimeId);
    }
  });
});
