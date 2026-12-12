// Test and verification fixture: Breakout Ready preview protocol on Node WASM.
import test from 'node:test';
import assert from 'node:assert/strict';
import { createVm, frame, imageFrom, loadImage, runEvent, submitInputs } from './vm.mjs';

test('Ready input moves only the paddle before start and after Reset', async () => {
  const image = imageFrom('showcase/public/breakout.subleq.json');
  const vm = await createVm();
  assert.equal(loadImage(vm, image), 0);
  const publish = (direction) => {
    assert.equal(submitInputs(vm, image, { direction: [direction] }), 0);
    assert.equal(runEvent(vm), 4);
    return frame(vm, image)[0].values;
  };
  const initial = publish(0);
  const left = publish(-2);
  assert.equal(left[16], initial[16] - 5 * 256);
  assert.deepEqual(left.slice(11, 15), initial.slice(11, 15));
  assert.equal(left[20], 0);
  const right = publish(2);
  assert.equal(right[16], initial[16]);
  assert.deepEqual(right.slice(11, 15), initial.slice(11, 15));
  assert.equal(right[20], 0);
  const started = publish(0);
  assert.equal(started[20], 1);
  assert.notDeepEqual(started.slice(11, 13), initial.slice(11, 13));
  assert.equal(vm._vm_reset(), 0);
  const reset = publish(0);
  assert.deepEqual(reset, initial);
  const afterReset = publish(2);
  assert.equal(afterReset[16], initial[16] + 5 * 256);
  assert.equal(afterReset[20], 0);
});
