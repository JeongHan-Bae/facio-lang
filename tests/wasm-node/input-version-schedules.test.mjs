// Test and verification fixture: a same-content input submission is a new
// version even when the host resumes through yield and wait_input without present.
import test from 'node:test';
import assert from 'node:assert/strict';
import { execFileSync } from 'node:child_process';
import { mkdtempSync, readFileSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { createVm, frame, loadImage, projectPath, submitInputs } from './vm.mjs';

function words(version) {
  return Array.from({ length: 20 }, (_unused, cell) => version * 100 + cell);
}

function nextEvent(vm, budget) {
  for (let turn = 0; turn < 1_000_000; ++turn) {
    const status = vm._vm_run(budget);
    assert.ok(status >= 0, `WASM error ${vm._vm_last_error()}`);
    if (status !== 2) return status;
  }
  throw new Error('input-version event count exceeded');
}

test('Release WASM preserves pinned and latest versions in four schedules', async () => {
  const work = mkdtempSync(join(tmpdir(), 'facio-input-version-'));
  try {
    const images = [];
    for (let index = 0; index < 3; ++index) {
      const source = projectPath(`tests/fixtures/input_version/probe${index}.facio`);
      const artifact = join(work, `probe${index}.subleq.json`);
      execFileSync(projectPath('build-native/compiler/facioc'),
        ['--target', 'subleq', source, '-o', artifact]);
      images.push(JSON.parse(readFileSync(artifact, 'utf8')));
    }
    const vm = await createVm('release');
    for (let mode = 0; mode < 4; ++mode) {
      const image = images[mode === 3 ? 2 : mode];
      for (const budget of [1, 7, 1_000_000]) {
        for (const latest of [3, 7]) {
          assert.equal(loadImage(vm, image), 0);
          const submit = (version) =>
            submitInputs(vm, image, { request: words(version) });
          if (mode !== 0) {
            assert.equal(submit(1), 0);
            assert.equal(nextEvent(vm, 1_000_000), mode === 1 ? 4 : 3);
            if (mode === 1)
              assert.deepEqual(frame(vm, image)[0].values, words(1));
            if (mode === 3) {
              assert.equal(nextEvent(vm, 1_000_000), 5);
              assert.equal(vm._vm_run(1_000_000), -1);
              assert.equal(vm._vm_last_error(), 10);
            }
          }
          assert.equal(submit(3), 0);
          assert.equal(vm._vm_run(1), 2);
          assert.equal(submit(latest), 0);
          assert.equal(vm._vm_run(0), 2);
          assert.equal(nextEvent(vm, budget), 3);
          assert.equal(nextEvent(vm, budget), 4);
          assert.deepEqual(frame(vm, image)[0].values, words(3),
            `mode=${mode} budget=${budget} latest=${latest} pinned frame`);
          assert.equal(nextEvent(vm, budget), 4);
          assert.deepEqual(frame(vm, image)[0].values, words(latest),
            `mode=${mode} budget=${budget} latest=${latest} latest frame`);
          assert.equal(nextEvent(vm, budget), 8);
        }
      }
    }
  } finally {
    rmSync(work, { recursive: true, force: true });
  }
});
