// Test and verification fixture: compiled images run directly in Node WASM.
import test from 'node:test';
import assert from 'node:assert/strict';
import { createVm, frame, imageFrom, loadImage, runEvent,
  submitInputs } from './vm.mjs';

test('host binding publishes the structured output', async () => {
  const image = imageFrom('showcase/public/host-binding.subleq.json');
  const vm = await createVm();
  assert.equal(loadImage(vm, image), 0);
  assert.equal(submitInputs(vm, image, { direction: [1] }), 0);
  assert.equal(runEvent(vm), 4);
  assert.deepEqual(frame(vm, image), [{ name: 'answer', values: [42] }]);
});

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

test('256 Cell copy resumes at budget 1 and 7 with no early frame', async () => {
  const image = imageFrom('showcase/public/aggregate-copy.subleq.json');
  const address = image.exports.data.address;
  const execute = async (budget) => {
    const vm = await createVm();
    assert.equal(loadImage(vm, image), 0);
    let partial = false;
    let earlyFrame = false;
    for (let call = 0; call < 1_000_000; ++call) {
      const status = vm._vm_run(budget);
      if (status === 2) {
        earlyFrame ||= vm._vm_frame_count() !== 0;
        if (call % 31 === 0) {
          let copied = 0;
          for (let cell = 0; cell < 256; ++cell)
            copied += vm._vm_memory_at(address + cell) === 7 ? 1 : 0;
          partial ||= copied > 0 && copied < 256;
        }
        continue;
      }
      assert.equal(status, 4);
      return { partial, earlyFrame, pc: vm._vm_pc(),
        cycles: [vm._vm_cycles_low(), vm._vm_cycles_high()],
        frame: frame(vm, image),
        memory: Array.from({ length: vm._vm_memory_cells() },
          (_unused, cell) => vm._vm_memory_at(cell)) };
    }
    throw new Error('copy publication limit exceeded');
  };
  const whole = await execute(100_000);
  assert.deepEqual(whole.frame[0].values, Array(256).fill(7));
  for (const budget of [1, 7]) {
    const sliced = await execute(budget);
    assert.equal(sliced.partial, true);
    assert.equal(sliced.earlyFrame, false);
    assert.deepEqual(sliced.frame, whole.frame);
    assert.deepEqual(sliced.memory, whole.memory);
    assert.equal(sliced.pc, whole.pc);
    assert.deepEqual(sliced.cycles, whole.cycles);
  }
});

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
