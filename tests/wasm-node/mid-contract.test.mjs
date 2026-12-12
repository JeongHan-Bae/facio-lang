// Test and verification fixture: compare one compiled image on Native and Release WASM.
import test from 'node:test';
import assert from 'node:assert/strict';
import { execFileSync } from 'node:child_process';
import { mkdtempSync, readFileSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { createVm, frame, loadImage, projectPath, snapshot,
  submitInputs } from './vm.mjs';

const cases = [
  { file: 'relay', submitAt: '-', frames: [3, 9] },
  { file: 'twice', submitAt: 'P', frames: [3, 3, 9] },
  { file: 'resume', submitAt: 'Y', frames: [33, 39] },
  { file: 'wait', submitAt: 'Y', frames: [39] },
  { file: 'wait', submitAt: 'W', frames: [39] },
  { file: 'private', submitAt: 'P', frames: [0, 39] },
  { file: 'pairs', submitAt: 'Y', frames: [34, 56] },
  { file: 'inferred', submitAt: 'Y', frames: [34, 56] },
];

test('Mid IR contract images match Native and Release WASM at three budgets',
  { timeout: 180_000 }, async () => {
    const directory = mkdtempSync(join(tmpdir(), 'facio-mid-contract-'));
    try {
      const images = new Map();
      for (const item of cases) {
        if (images.has(item.file)) continue;
        const source = projectPath(`tests/fixtures/mid_contract/${item.file}.facio`);
        const output = join(directory, `${item.file}.subleq.json`);
        execFileSync(projectPath('build-native/compiler/facioc'),
          ['--target', 'subleq', source, '-o', output], { timeout: 30_000 });
        images.set(item.file, {
          path: output,
          image: JSON.parse(readFileSync(output, 'utf8')),
        });
      }
      const vm = await createVm();
      for (const item of cases) {
        const artifact = images.get(item.file);
        assert.ok(artifact);
        for (const budget of [1, 7, 1_000_000]) {
          const native = JSON.parse(execFileSync(
            projectPath('build-native/facio-mid-contract-native-snapshot'),
            [artifact.path, String(budget), item.submitAt],
            { encoding: 'utf8', maxBuffer: 32 * 1024 * 1024, timeout: 30_000 }));
          assert.equal(loadImage(vm, artifact.image), 0);
          assert.equal(submitInputs(vm, artifact.image, { sample: [3] }), 0);
          const events = [];
          const frames = [];
          let submittedSecond = false;
          let halted = false;
          for (let turn = 0; turn < 10_000_000; turn += 1) {
            const status = vm._vm_run(budget);
            assert.ok(status >= 0, `${item.file}: WASM error ${vm._vm_last_error()}`);
            if (status === 2) continue;
            events.push(status);
            if (status === 8) { halted = true; break; }
            let kind;
            if (status === 4) {
              const published = frame(vm, artifact.image);
              assert.equal(published.length, 1);
              assert.equal(published[0].values.length, 1);
              frames.push(published[0].values[0]);
              kind = 'P';
            } else if (status === 3) kind = 'Y';
            else if (status === 5) kind = 'W';
            else assert.fail(`${item.file}: unexpected status ${status}`);
            if (!submittedSecond && kind === item.submitAt) {
              assert.equal(submitInputs(vm, artifact.image, { sample: [9] }), 0);
              submittedSecond = true;
            }
          }
          assert.ok(halted, `${item.file}: WASM did not halt`);
          assert.deepEqual(frames, item.frames);
          const state = snapshot(vm, artifact.image);
          assert.deepEqual({
            events,
            frames,
            pc: state.pc,
            cycles: state.cycles_low + 0x1_0000_0000 * state.cycles_high,
            memory: state.memory,
            submitted_second: submittedSecond,
          }, native, `${item.file} budget=${budget}`);
        }
      }
    } finally {
      rmSync(directory, { recursive: true, force: true });
    }
  });
