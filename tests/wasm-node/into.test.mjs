// Test and verification fixture: compile output calls and run the real Release WASM VM.
import test from 'node:test';
import assert from 'node:assert/strict';
import { execFileSync } from 'node:child_process';
import { mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { createVm, frame, loadImage, projectPath, snapshot } from './vm.mjs';

/** @param {string} source */
function compileImage(source) {
  const directory = mkdtempSync(join(tmpdir(), 'facio-into-'));
  try {
    const input = join(directory, 'program.facio');
    const output = join(directory, 'program.subleq.json');
    writeFileSync(input, source);
    execFileSync(projectPath('build-native/compiler/facioc'),
      ['--target', 'subleq', input, '-o', output]);
    return JSON.parse(readFileSync(output, 'utf8'));
  } finally {
    rmSync(directory, { recursive: true, force: true });
  }
}

test('Release WASM into checks preserve source-order faults before procedure effects',
  async () => {
    const cases = [
      {
        source: 'struct Inputs { int i; int d; }; input Inputs inputs; '
          + 'output int marker; int slots[2]; '
          + 'procedure store(into int dest, int value) { marker = 1; present(); dest = value; } '
          + 'store(slots[inputs.i], 1 / inputs.d);',
        inputWords: [2, 0], reason: 2, site: 'slots[inputs.i]',
      },
      {
        source: 'struct Inputs { int i; int d; }; input Inputs inputs; '
          + 'output int marker; int slots[2]; '
          + 'procedure store(int value, into int dest) { marker = 1; present(); dest = value; } '
          + 'store(1 / inputs.d, slots[inputs.i]);',
        inputWords: [2, 0], reason: 4, site: '1 / inputs.d',
      },
      {
        source: 'struct Inputs { int i; int j; int d; }; input Inputs inputs; '
          + 'output int marker; int slots[2]; '
          + 'procedure pair(into int first, into int second, int value) { '
          + 'marker = 1; present(); first = value; second = value; } '
          + 'pair(slots[inputs.i], slots[inputs.j], 1 / inputs.d);',
        inputWords: [0, 0, 0], reason: 4, site: '1 / inputs.d',
      },
      {
        source: 'struct Inputs { int i; int j; int d; }; input Inputs inputs; '
          + 'output int marker; int slots[2]; '
          + 'procedure pair(into int first, into int second, int value) { '
          + 'marker = 1; present(); first = value; second = value; } '
          + 'pair(slots[inputs.i], slots[inputs.j], 1 / inputs.d);',
        inputWords: [0, 0, 1], reason: 3, site: 'pair(slots',
      },
      {
        source: 'struct Row { int cells[2]; }; '
          + 'struct Inputs { int i; int j; int d; }; input Inputs inputs; '
          + 'output int marker; Row rows[2]; '
          + 'procedure put(into int dst) { marker = 1; present(); dst = 9; } '
          + 'put(rows[inputs.i].cells[inputs.j / inputs.d]);',
        inputWords: [2, 0, 0], reason: 2, site: 'rows[inputs.i]',
      },
    ];
    const vm = await createVm();
    for (const item of cases) {
      const image = compileImage(item.source);
      assert.equal(image.exports.inputs.length, item.inputWords.length);
      item.inputWords.forEach((value, index) => {
        image.image[image.exports.inputs.address + index] = value;
      });
      assert.equal(loadImage(vm, image), 0);
      assert.equal(vm._vm_run(1_000_000), -1);
      assert.equal(vm._vm_has_trap(), 1);
      assert.equal(vm._vm_trap_reason(), item.reason);
      assert.equal(vm._vm_trap_begin(), item.source.lastIndexOf(item.site));
      assert.equal(vm._vm_memory_at(image.exports.marker.address), 0);
      assert.equal(vm._vm_frame_count(), 0);
    }
  });

test('Release WASM into freezes the destination across publication and budget resume',
  async () => {
    const image = compileImage('int i = 0; output int slots[2]; '
      + 'procedure store(into int dst) { i = 1; present(); dst = 7; } '
      + 'store(slots[i]); present();');
    const drive = async (budget) => {
      const vm = await createVm();
      assert.equal(loadImage(vm, image), 0);
      const frames = [];
      for (let call = 0; call < 100_000; ++call) {
        const status = vm._vm_run(budget);
        if (status === 4) frames.push(frame(vm, image));
        else if (status === 8) return { frames, ...snapshot(vm, image) };
        else assert.equal(status, 2);
      }
      throw new Error('into budget-resume execution did not halt');
    };
    const large = await drive(1_000_000);
    const small = await drive(1);
    assert.equal(large.frames.length, 2);
    assert.deepEqual(small, large);
    assert.deepEqual(large.frames[1], [{ name: 'slots', values: [7, 0] }]);
  });
