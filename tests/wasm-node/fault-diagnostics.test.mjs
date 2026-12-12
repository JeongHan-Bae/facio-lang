// Test and verification fixture: source-located language faults on Node WASM.
import test from 'node:test';
import assert from 'node:assert/strict';
import { createVm, imageFrom, loadImage } from './vm.mjs';

test('language trap keeps source origin', async () => {
  const image = imageFrom('showcase/public/trap-diagnostic.subleq.json');
  const vm = await createVm();
  assert.equal(loadImage(vm, image), 0);
  assert.equal(vm._vm_run(100_000), -1);
  assert.equal(vm._vm_status(), 9);
  assert.equal(vm._vm_last_error(), 14);
  assert.equal(vm._vm_trap_reason(), 4);
  assert.deepEqual([vm._vm_trap_begin(), vm._vm_trap_end()], [28, 33]);
});
