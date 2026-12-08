// Test and verification fixture: forward FacIO declarations on the Release WASM VM.
import test from 'node:test';
import assert from 'node:assert/strict';
import { execFileSync } from 'node:child_process';
import { mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { createVm, frame, loadImage, projectPath, runEvent } from './vm.mjs';

/** @param {string} source */
function compileImage(source) {
  const directory = mkdtempSync(join(tmpdir(), 'facio-declaration-order-'));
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

test('Release WASM runs compiler images with forward top-level declarations', async () => {
  const cases = [
    {
      source: 'procedure first() { second(); result = Later { value: 10 }; } '
        + 'output Later result; procedure second() { } '
        + 'struct Later { int value; }; first(); present();',
      expected: 10,
    },
    {
      source: 'const int A = B + 1; output int result; const int B = 2; '
        + 'result = A; present();',
      expected: 3,
    },
    {
      source: 'int value = calculate(); output int result; '
        + 'consteval function int calculate() { return 7; } '
        + 'result = value; present();',
      expected: 7,
    },
    {
      source: 'const int A = B + 1; const int B = calculate(); output int result; '
        + 'consteval function int calculate() { return 2; } '
        + 'result = A; present();',
      expected: 3,
    },
  ];
  const vm = await createVm();
  for (const { source, expected } of cases) {
    const image = compileImage(source);
    assert.equal(loadImage(vm, image), 0);
    assert.equal(runEvent(vm), 4);
    assert.deepEqual(frame(vm, image), [{ name: 'result', values: [expected] }]);
    assert.equal(runEvent(vm), 8);
  }
});
