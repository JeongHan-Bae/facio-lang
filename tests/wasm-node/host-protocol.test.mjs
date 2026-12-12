// Test and verification fixture: host input and publication protocol on Node WASM.
import test from 'node:test';
import assert from 'node:assert/strict';
import { createVm, frame, imageFrom, loadImage, runEvent, submitInputs } from './vm.mjs';

test('host binding publishes the structured output', async () => {
  const image = imageFrom('showcase/public/host-binding.subleq.json');
  const vm = await createVm();
  assert.equal(loadImage(vm, image), 0);
  assert.equal(submitInputs(vm, image, { direction: [1] }), 0);
  assert.equal(runEvent(vm), 4);
  assert.deepEqual(frame(vm, image), [{ name: 'answer', values: [42] }]);
});

test('input versions latch at publication, yield and wait boundaries', async () => {
  const image = imageFrom('showcase/public/input-versions.subleq.json');
  const vm = await createVm();
  assert.equal(loadImage(vm, image), 0);
  const submit = (value) => assert.equal(submitInputs(vm, image,
    { direction: [value] }), 0);
  submit(1);
  assert.equal(runEvent(vm), 4);
  assert.deepEqual(frame(vm, image), [{ name: 'answer', values: [1] }]);
  submit(2);
  assert.equal(runEvent(vm), 3);
  submit(3);
  assert.equal(runEvent(vm), 4);
  assert.deepEqual(frame(vm, image), [{ name: 'answer', values: [2] }]);
  assert.equal(runEvent(vm), 5);
  submit(4);
  assert.equal(runEvent(vm), 4);
  assert.deepEqual(frame(vm, image), [{ name: 'answer', values: [4] }]);
});
