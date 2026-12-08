// Test and verification fixture: compare typed initialization on Native and Release WASM.
import test from 'node:test';
import assert from 'node:assert/strict';
import { execFileSync } from 'node:child_process';
import { mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { createVm, frame, loadImage, projectPath, runEvent } from './vm.mjs';

test('recursive zero and complete braces match Native at Load, frame and Reset',
  async () => {
    const source = 'struct Vec2 { int x; int y; }; '
      + 'struct Ball { Vec2 position; int history[2]; bool active; }; '
      + 'Ball ball = {position: {x: 12, y: {}}, history: [3, 4], active: {true}}; '
      + 'Ball zero = {}; Vec2 points[3] = [{x: 12, y: 20}; 3]; '
      + 'Vec2 blanks[3] = [{}; 3]; output int result; '
      + 'result = ball.position.x + ball.position.y + ball.history[0] '
      + '+ ball.history[1] + zero.position.x + zero.history[1] '
      + '+ points[2].y + blanks[1].x; present();';
    const directory = mkdtempSync(join(tmpdir(), 'facio-init-'));
    try {
      const input = join(directory, 'program.facio');
      const artifact = join(directory, 'program.subleq.json');
      writeFileSync(input, source);
      execFileSync(projectPath('build-native/compiler/facioc'),
        ['--target', 'subleq', input, '-o', artifact]);
      const image = JSON.parse(readFileSync(artifact, 'utf8'));
      const native = JSON.parse(execFileSync(projectPath(
        'build-native/subleq-compiled-native-snapshot'), [artifact],
      { encoding: 'utf8' }));
      const vm = await createVm();
      const memory = () => Array.from({ length: vm._vm_memory_cells() },
        (_unused, cell) => vm._vm_memory_at(cell));
      assert.equal(loadImage(vm, image), 0);
      assert.deepEqual(memory(), native.load_memory);
      assert.equal(runEvent(vm), 4);
      assert.deepEqual(frame(vm, image), native.frame);
      assert.deepEqual(memory(), native.frame_memory);
      assert.deepEqual(frame(vm, image), [{ name: 'result', values: [39] }]);
      assert.equal(vm._vm_reset(), 0);
      assert.deepEqual(memory(), native.reset_memory);
      assert.equal(runEvent(vm), 4);
      assert.deepEqual(frame(vm, image), native.replayed_frame);
      assert.deepEqual(memory(), native.replayed_memory);
    } finally {
      rmSync(directory, { recursive: true, force: true });
    }
  });
