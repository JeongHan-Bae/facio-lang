// Test and verification fixture: compare source-derived faults and complete
// budgeted event traces on the real Release WASM machine.
import test from 'node:test';
import assert from 'node:assert/strict';
import { execFileSync } from 'node:child_process';
import { mkdtempSync, readFileSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { createVm, frame, loadImage, projectPath, snapshot, submitInputs } from './vm.mjs';

const cases = [
  'bounds-zero', 'divisor-dead', 'divisor-into', 'divisor-reentry',
  'dynamic-overlap', 'dynamic-source', 'dynamic-target', 'relay-proof',
];
const inputs = [-0x8000_0000, -1, 0, 1, 2, 4, 0x7fff_ffff];

function expected(name, sample, source) {
  const fault = (reason, fragment) => {
    const begin = source.indexOf(fragment);
    assert.notEqual(begin, -1);
    return { events: '', frames: [],
      trap: { reason, begin, end: begin + fragment.length } };
  };
  if (name === 'bounds-zero')
    return sample === -1
      ? fault(4, 'a[sample + 1] / 0')
      : fault(2, 'a[sample + 1]');
  if (name === 'divisor-reentry') {
    const result = fault(4, '8 / d');
    return { ...result, events: 'P', frames: [8] };
  }
  if (name === 'divisor-into' || name === 'divisor-dead') {
    if (sample === 0) return fault(4, '8 / d');
    return { events: 'PH', frames: [name === 'divisor-dead'
      ? 99 : (Math.trunc(8 / sample) || 0)], trap: null };
  }
  if (name === 'relay-proof')
    return { events: 'PH', frames: [79], trap: null };
  if (sample !== 0 && sample !== 1)
    return fault(2, 'a[cursor]');
  return { events: 'YPH', frames: [name === 'dynamic-target'
    ? (sample === 0 ? 59 : 75) : (sample === 0 ? 7 : 9)], trap: null };
}

function replay(vm, image, sample, budget) {
  assert.equal(loadImage(vm, image), 0);
  assert.equal(submitInputs(vm, image, { sample: [sample] }), 0);
  let events = '';
  const frames = [];
  for (let turn = 0; turn < 1_000_000; ++turn) {
    const status = vm._vm_run(budget);
    if (status === 2) continue;
    if (status === 3) { events += 'Y'; continue; }
    if (status === 4) {
      events += 'P';
      const published = frame(vm, image);
      assert.equal(published.length, 1);
      assert.equal(published[0].values.length, 1);
      frames.push(published[0].values[0]);
      continue;
    }
    if (status === 8) {
      events += 'H';
      return { events, frames, trap: null, state: snapshot(vm, image) };
    }
    assert.equal(status, -1, `unexpected WASM status ${status}`);
    const trap = {
      reason: vm._vm_trap_reason(),
      begin: vm._vm_trap_begin(), end: vm._vm_trap_end(),
    };
    assert.equal(vm._vm_run(budget), -1);
    assert.deepEqual({
      reason: vm._vm_trap_reason(),
      begin: vm._vm_trap_begin(), end: vm._vm_trap_end(),
    }, trap);
    return { events, frames, trap, state: snapshot(vm, image) };
  }
  throw new Error('WASM source-version replay exceeded the bounded event count');
}

test('Release WASM preserves source versions and faults across budgets', async () => {
  const work = mkdtempSync(join(tmpdir(), 'facio-source-version-wasm-'));
  try {
    const vm = await createVm('release');
    for (const name of cases) {
      const sourcePath = projectPath(`tests/fixtures/source_versions/${name}.facio`);
      const source = readFileSync(sourcePath, 'utf8');
      const artifact = join(work, `${name}.subleq.json`);
      execFileSync(projectPath('build-native/compiler/facioc'),
        ['--target', 'subleq', sourcePath, '-o', artifact]);
      const image = JSON.parse(readFileSync(artifact, 'utf8'));
      for (const sample of inputs) {
        const full = replay(vm, image, sample, 1_000_000);
        const { state: _state, ...observable } = full;
        assert.deepEqual(observable, expected(name, sample, source),
          `${name} sample=${sample}`);
        for (const budget of [1, 7])
          assert.deepEqual(replay(vm, image, sample, budget), full,
            `${name} sample=${sample} budget=${budget}`);
      }
    }
  } finally {
    rmSync(work, { recursive: true, force: true });
  }
});
