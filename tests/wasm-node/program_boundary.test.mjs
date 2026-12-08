// Test and verification fixture: compiler-generated FacIO program-boundary roots.
import test from 'node:test';
import assert from 'node:assert/strict';

import { createVm, frame, imageFrom, loadImage, runEvent,
  snapshot, submitInputs } from './vm.mjs';

test('one typed Input and Output root publish complete values on Release WASM', async () => {
  const image = imageFrom('build-native/program-boundary.subleq.json');
  assert.deepEqual(new Set(Object.keys(image.exports)), new Set(['frame', 'request']));
  assert.equal(image.exports.request.length, 3);
  assert.equal(image.exports.frame.length, 2);

  const whole = await createVm();
  const sliced = await createVm();
  for (const vm of [whole, sliced]) assert.equal(loadImage(vm, image), 0);
  assert.throws(() => submitInputs(whole, image, { request: [1, 2] }), /Incomplete input/);
  assert.equal(whole._vm_pending_version_low(), 0);

  for (const vm of [whole, sliced])
    assert.equal(submitInputs(vm, image, { request: [1, 2, 3] }), 0);
  assert.equal(runEvent(whole), 4);
  assert.equal(runEvent(sliced, 1), 4);
  assert.deepEqual(frame(whole, image), [{ name: 'frame', values: [1, 0] }]);
  assert.deepEqual(snapshot(sliced, image), snapshot(whole, image));

  for (const vm of [whole, sliced])
    assert.equal(submitInputs(vm, image, { request: [0, 7, 11] }), 0);
  assert.equal(runEvent(whole), 4);
  assert.equal(runEvent(sliced, 1), 4);
  assert.deepEqual(frame(whole, image), [{ name: 'frame', values: [1, 18] }]);
  assert.deepEqual(snapshot(sliced, image), snapshot(whole, image));
  assert.equal(runEvent(whole), 8);
  assert.equal(runEvent(sliced, 1), 8);
  assert.deepEqual(snapshot(sliced, image), snapshot(whole, image));
});
