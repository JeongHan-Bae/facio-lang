// Test and verification fixture: machine behavior without a browser or page.
import test from 'node:test';
import assert from 'node:assert/strict';
import { allocate, createVm, frame, imageFrom, loadImage, runEvent,
  snapshot, submitInputs } from './vm.mjs';

test('Release and Debug keep fixed CPU storage across load, run and reset', async () => {
  for (const variant of ['release', 'debug']) {
    const vm = await createVm(variant);
    const address = vm._vm_cpu_storage_address();
    assert.ok(address > 0);
    const cells = vm._vm_max_memory_cells();
    assert.equal(cells, 393_216);
    const words = Array(cells).fill(0);
    words[2] = -1;
    const pointer = allocate(vm, words);
    assert.equal(vm._vm_load(pointer, cells, cells, 0), 0);
    vm._vm_free(pointer);
    assert.equal(vm._vm_cpu_memory_address(), address);
    assert.equal(vm._vm_run(1), 8);
    assert.equal(vm._vm_cpu_memory_address(), address);
    assert.equal(vm._vm_reset(), 0);
    assert.equal(vm._vm_cpu_memory_address(), address);
    assert.equal(vm._vm_load(0, 0, cells + 1, 0), -1);
    assert.equal(vm._vm_last_error(), 2);
    assert.equal(vm._vm_cpu_allocations(), 1);
    assert.equal(vm._vm_cpu_deallocations(), 0);
  }
});

test('independent Program Image publishes and resets without compiler involvement', async () => {
  const image = imageFrom('tests/fixtures/runtime/independent-image.json');
  const vm = await createVm();
  assert.equal(loadImage(vm, image), 0);
  assert.equal(runEvent(vm), 4);
  assert.deepEqual(frame(vm, image), [{ name: 'result', values: [42] }]);
  assert.equal(runEvent(vm), 8);
  const halted = snapshot(vm, image);
  assert.equal(halted.status, 8);
  assert.equal(vm._vm_reset(), 0);
  assert.equal(vm._vm_status(), 1);
  assert.equal(vm._vm_frame_count(), 0);
  assert.equal(runEvent(vm), 4);
  assert.deepEqual(frame(vm, image), [{ name: 'result', values: [42] }]);
});

test('JSON export property order cannot change named frames or machine state', async () => {
  const base = imageFrom('tests/fixtures/runtime/independent-image.json');
  const binding = base.exports.result;
  const permutations = [
    { zeta: binding, alpha: binding },
    { alpha: binding, zeta: binding },
  ];
  const outcomes = [];
  for (const exports of permutations) {
    const image = { ...base, exports };
    const vm = await createVm();
    assert.equal(loadImage(vm, image), 0);
    assert.equal(runEvent(vm), 4);
    assert.deepEqual(frame(vm, image), [
      { name: 'alpha', values: [42] },
      { name: 'zeta', values: [42] },
    ]);
    outcomes.push(snapshot(vm, image));
  }
  assert.deepEqual(outcomes[0], outcomes[1]);
});

test('instruction and memory limits return errors without advancing machine state', async () => {
  const vm = await createVm();
  const pointer = allocate(vm, [0, 0, 0]);
  assert.equal(vm._vm_load(pointer, 3, 16, 0), 0);
  vm._vm_free(pointer);
  assert.equal(vm._vm_run(vm._vm_max_instruction_budget() + 1), -1);
  assert.equal(vm._vm_last_error(), 17);
  assert.equal(vm._vm_pc(), 0);
  assert.equal(vm._vm_cycles_low(), 0);
  assert.equal(vm._vm_load(0, 0, vm._vm_max_memory_cells() + 1, 0), -1);
  assert.equal(vm._vm_last_error(), 2);
});

test('two Node WASM instances isolate linear memory, state and input versions', async () => {
  const image = imageFrom('showcase/public/input-versions.subleq.json');
  const a = await createVm();
  const b = await createVm();
  assert.notEqual(a.HEAP32.buffer, b.HEAP32.buffer);
  assert.equal(loadImage(a, image), 0);
  assert.equal(loadImage(b, image), 0);
  assert.equal(submitInputs(a, image, { direction: [1] }), 0);
  assert.equal(runEvent(a), 4);
  assert.deepEqual(frame(a, image), [{ name: 'answer', values: [1] }]);
  assert.equal(b._vm_status(), 1);
  assert.equal(b._vm_frame_count(), 0);
  assert.equal(b._vm_pending_version_low(), 0);
  assert.equal(submitInputs(b, image, { direction: [7] }), 0);
  assert.equal(runEvent(b), 4);
  assert.deepEqual(frame(b, image), [{ name: 'answer', values: [7] }]);
  assert.deepEqual(frame(a, image), [{ name: 'answer', values: [1] }]);
});

test('four instruction-budget schedules preserve all language event stops', async () => {
  const image = imageFrom('showcase/public/input-versions.subleq.json');
  const execute = async (schedule) => {
    const vm = await createVm();
    assert.equal(loadImage(vm, image), 0);
    assert.equal(submitInputs(vm, image, { direction: [1] }), 0);
    const stops = [];
    const cuts = [5, 1, 13, 2, 3, 17, 1, 29, 7, 1, 37];
    let seed = 0x5eed1234;
    let frames = 0;
    for (let call = 0; call < 2_000_000; ++call) {
      let budget = 500_000;
      if (schedule === 'single') budget = 1;
      else if (schedule === 'random') {
        seed = (Math.imul(seed, 1664525) + 1013904223) >>> 0;
        budget = 1 + seed % 43;
      } else if (schedule === 'cuts') budget = cuts[call % cuts.length];
      const status = vm._vm_run(budget);
      assert.ok(status >= 0, `run error ${vm._vm_last_error()}`);
      if (status === 2) continue;
      stops.push({ status, ...snapshot(vm, image) });
      if (status === 4) {
        ++frames;
        if (frames === 1) assert.equal(submitInputs(vm, image, { direction: [2] }), 0);
      } else if (status === 3)
        assert.equal(submitInputs(vm, image, { direction: [3] }), 0);
      else if (status === 5)
        assert.equal(submitInputs(vm, image, { direction: [4] }), 0);
      else if (status === 8) return stops;
    }
    throw new Error('budgeted execution did not halt');
  };
  const whole = await execute('whole');
  for (const schedule of ['single', 'random', 'cuts'])
    assert.deepEqual(await execute(schedule), whole, schedule);
  assert.deepEqual(whole.map(({ status, frame: outputs }) =>
    ({ status, value: outputs[0]?.values[0] })), [
      { status: 4, value: 1 }, { status: 3, value: 1 },
      { status: 4, value: 2 }, { status: 5, value: 2 },
      { status: 4, value: 4 }, { status: 8, value: 4 },
    ]);
});
