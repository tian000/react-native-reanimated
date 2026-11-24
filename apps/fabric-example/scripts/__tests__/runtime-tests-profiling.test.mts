import assert from 'node:assert/strict';
import { spawn } from 'node:child_process';
import { once } from 'node:events';
import net from 'node:net';
import { it } from 'node:test';
import { fileURLToPath } from 'node:url';
import { WebSocket } from 'ws';

const script = fileURLToPath(
  new URL('../runtime-tests-server.mts', import.meta.url)
);

for (const scenario of ['default', 'delayed-done', 'baseline-error']) {
  it(`profiling lifecycle: ${scenario}`, { timeout: 10000 }, async (t) => {
    const reservation = net.createServer();
    reservation.listen(0, '127.0.0.1');
    await once(reservation, 'listening');
    const port = (reservation.address() as net.AddressInfo).port;
    await new Promise<void>((resolve) => reservation.close(() => resolve()));
    const flags =
      scenario === 'default'
        ? []
        : ['--start-delay-ms', '150', '--finish-delay-ms', '150'];
    const child = spawn(
      process.execPath,
      [
        '--experimental-strip-types',
        script,
        '--library',
        'worklets',
        '--platform',
        'ios',
        '--port',
        String(port),
        '--connect-timeout',
        '3',
        ...flags,
      ],
      {
        env: { ...process.env, RUNTIME_TESTS_CI_REPORT: '0' },
        stdio: ['ignore', 'pipe', 'pipe'],
      }
    );
    t.after(() => child.kill('SIGKILL'));
    const exited = once(child, 'exit');
    let output = '';
    child.stderr.on('data', (chunk) => {
      output += String(chunk);
    });
    await new Promise<void>((resolve, reject) => {
      child.stdout.on('data', (chunk) => {
        output += String(chunk);
        if (output.includes('[runtime-tests] listening on')) resolve();
      });
      child.once('error', reject);
      child.once('exit', () => reject(new Error(output)));
    });
    const socket = new WebSocket(`ws://127.0.0.1:${port}`);
    t.after(() => socket.terminate());
    let starts = 0;
    socket.on('message', (raw) => {
      if (JSON.parse(String(raw)).type === 'start') {
        starts++;
        socket.send(
          JSON.stringify({ type: 'done', passed: 1, failed: 0, skipped: 0 })
        );
        socket.close();
      }
    });
    await once(socket, 'open');
    socket.send(
      JSON.stringify({
        type: 'hello',
        library: 'worklets',
        platform: 'ios',
        suites: [],
      })
    );
    if (scenario === 'baseline-error') {
      socket.send(
        JSON.stringify({
          type: 'error',
          message: 'intentional baseline failure',
        })
      );
    }
    const [code] = await exited;
    assert.equal(code, scenario === 'baseline-error' ? 1 : 0, output);
    assert.equal(starts, scenario === 'baseline-error' ? 0 : 1, output);
    const phases = [...output.matchAll(/memory-phase (\{[^\n]+\})/g)].map((m) =>
      JSON.parse(m[1])
    );
    if (scenario === 'default') assert.deepEqual(phases, []);
    if (scenario === 'delayed-done') {
      assert.deepEqual(
        phases.map((p) => p.phase),
        ['baseline', 'workload', 'settle', 'finished']
      );
      assert.ok(phases[1].timestampMs - phases[0].timestampMs >= 140, output);
      assert.ok(phases[3].timestampMs - phases[2].timestampMs >= 140, output);
    }
  });
}
