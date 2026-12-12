// Test and verification fixture: Consteval image and Reset on Node WASM.
import test from 'node:test';
import assert from 'node:assert/strict';
import { createVm, frame, imageFrom, loadImage, runEvent } from './vm.mjs';

test('consteval table publishes every Cell and Reset restores static image', async () => {
  const image = imageFrom('showcase/public/consteval-sqrt-table.subleq.json');
  const vm = await createVm();
  assert.equal(loadImage(vm, image), 0);
  assert.equal(runEvent(vm), 4);
  const actual = frame(vm, image)[0].values;
  assert.equal(actual.length, 1536);
  const expected = Array.from({ length: 1536 }, (_unused, index) =>
    Math.floor(Math.sqrt(1536 * 1536 - index * index - 1)));
  assert.deepEqual(actual, expected);
  assert.equal(actual[1280], 849);
  assert.equal(vm._vm_reset(), 0);
  assert.equal(vm._vm_frame_count(), 0);
  for (let address = 0; address < image.image.length; ++address)
    assert.equal(vm._vm_memory_at(address), image.image[address]);
});
