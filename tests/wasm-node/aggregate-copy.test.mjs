// Test and verification fixture: budgeted aggregate copy on Node WASM.
import test from 'node:test';
import assert from 'node:assert/strict';
import { createVm, frame, imageFrom, loadImage } from './vm.mjs';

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
