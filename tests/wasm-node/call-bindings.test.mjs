// Test and verification fixture: execute final public call bindings through
// the official SUBLEQ image and real Release WASM runner.
import test from 'node:test';
import assert from 'node:assert/strict';
import { execFileSync } from 'node:child_process';
import { mkdtempSync, readFileSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { createVm, frame, loadImage, projectPath, snapshot } from './vm.mjs';
import { runSourceCase } from './compiled-source-case.mjs';

const cases = [
  'ordered-into', 'unsafe-into', 'array-into',
  'disjoint-call', 'overlap-call', 'pass-through', 'nested-source',
];

async function replay(image, budget) {
  const vm = await createVm('release');
  assert.equal(loadImage(vm, image), 0);
  const frames = [];
  for (let turn = 0; turn < 1_000_000; ++turn) {
    const status = vm._vm_run(budget);
    assert.ok(status >= 0, `WASM error ${vm._vm_last_error()}`);
    if (status === 2) continue;
    if (status === 4) frames.push(frame(vm, image));
    else if (status === 8) return { frames, state: snapshot(vm, image) };
    else assert.fail(`Unexpected WASM status ${status}`);
  }
  throw new Error('call replay exceeded the bounded event count');
}

test('Release WASM consumes all seven source call bindings', async () => {
  const work = mkdtempSync(join(tmpdir(), 'facio-call-bindings-'));
  try {
    for (const name of cases) {
      const source = projectPath(`tests/fixtures/call_bindings/${name}.facio`);
      const artifact = join(work, `${name}.subleq.json`);
      execFileSync(projectPath('build-native/compiler/facioc'),
        ['--target', 'subleq', source, '-o', artifact]);
      const image = JSON.parse(readFileSync(artifact, 'utf8'));
      const full = await replay(image, 1_000_000);
      assert.deepEqual(full.frames, [[{ name: 'result', values: [7] }]]);
      for (const budget of [1, 7])
        assert.deepEqual(await replay(image, budget), full,
          `${name} WASM budget=${budget}`);
    }
  } finally {
    rmSync(work, { recursive: true, force: true });
  }
});

test('mixed into and ordinary arguments preserve source order on Release WASM', async () => {
  for (const name of ['into-first-borrow', 'into-middle-borrow', 'into-first-snapshot']) {
    for (const budget of [1, 7, 1_000_000]) {
      for (const sample of [0, 1]) {
        const actual = await runSourceCase('call_bindings', name, sample, budget);
        assert.equal(actual.status, 8);
        assert.deepEqual(actual.frames, [[{ name: 'seen', values: [7 + 2 * sample] }]]);
      }
    }
  }
});
