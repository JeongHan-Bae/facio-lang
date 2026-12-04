// Test and verification fixture: compare compiler images on Native and Node WASM.
import test from 'node:test';
import assert from 'node:assert/strict';
import { execFileSync } from 'node:child_process';
import { readFileSync } from 'node:fs';
import { createVm, frame, imageFrom, loadImage, projectPath, runEvent,
  snapshot, submitInputs } from './vm.mjs';

/**
 * @typedef {{ name: string, values: number[] }} NamedCells
 * @typedef {{
 *   asset: string,
 *   name: string,
 *   inputs: NamedCells[],
 *   snapshot: Record<string, unknown>
 * }} NativeMatrixSnapshot
 */

test('Matrix2 and FibPower match every Native frame, event, PC, cycle and Cell',
  async () => {
    const native = /** @type {NativeMatrixSnapshot[]} */ (JSON.parse(execFileSync(
      projectPath('build-native/facio-matrix-native-snapshot'),
      { encoding: 'utf8', maxBuffer: 16 * 1024 * 1024 })));
    const vm = await createVm();
    assert.ok(native.length >= 4);
    for (const row of native) {
      const image = imageFrom(`showcase/public/${row.asset}`);
      assert.equal(loadImage(vm, image), 0, row.name);
      assert.equal(submitInputs(vm, image,
        Object.fromEntries(row.inputs.map(({ name, values }) => [name, values]))), 0, row.name);
      const events = [];
      for (let count = 0; count < 4; ++count) {
        const event = runEvent(vm, 500_000);
        events.push(event);
        if (event === 8) break;
      }
      assert.deepEqual(events, [4, 8], row.name);
      assert.deepEqual({ ...snapshot(vm, image), events }, row.snapshot, row.name);
    }
  });

test('compiled Breakout matches Native through budget, brick, terminal and Reset',
  async () => {
    const imagePath = projectPath('build-native/breakout.subleq.json');
    const bytes = readFileSync(imagePath);
    const image = JSON.parse(bytes);
    const executable = projectPath('build-native/subleq-breakout-snapshot');
    const native = JSON.parse(execFileSync(executable, [imagePath],
      { encoding: 'utf8', maxBuffer: 32 * 1024 * 1024 }));
    const vm = await createVm();
    assert.equal(loadImage(vm, image), 0);
    const capture = (point) => {
      const state = snapshot(vm, image);
      return {
        ...state, point,
        pending_low: vm._vm_pending_version_low(),
        pending_high: vm._vm_pending_version_high(),
        latched_low: vm._vm_latched_version_low(),
        latched_high: vm._vm_latched_version_high(),
        frame: vm._vm_frame_count() ? state.frame : null,
        trap: vm._vm_has_trap() ? {
          reason: vm._vm_trap_reason(), site: vm._vm_trap_site(),
          begin: vm._vm_trap_begin(), end: vm._vm_trap_end(),
        } : null,
      };
    };
    const submit = (direction) => assert.equal(submitInputs(vm, image,
      { direction: [direction] }), 0);
    const publish = () => assert.equal(runEvent(vm), 4);
    submit(0); publish();
    const trace = [capture('initial_frame')];
    submit(1);
    assert.equal(vm._vm_run(7), 2);
    trace.push(capture('budget7'));
    publish(); trace.push(capture('first_tick'));
    for (let tick = 2; tick <= 51; ++tick) { submit(0); publish(); }
    trace.push(capture('first_brick'));
    assert.equal(vm._vm_frame_at(0, 22), 10);
    let lost = false;
    for (let tick = 52; tick <= 300; ++tick) {
      submit(0); publish();
      if (vm._vm_frame_at(0, 21) === 2) {
        trace.push(capture('lose_frame'));
        lost = true;
        break;
      }
    }
    assert.ok(lost);
    assert.equal(runEvent(vm), 8);
    trace.push(capture('lose_halt'));
    assert.equal(vm._vm_reset(), 0);
    trace.push(capture('reset'));
    assert.deepEqual(trace, native);
  });

test('Debug and Release run the same Breakout image with identical cycles', async () => {
  const image = imageFrom('build-native/breakout.subleq.json');
  const execute = async (variant) => {
    const vm = await createVm(variant);
    assert.equal(loadImage(vm, image), 0);
    const frames = [];
    const cycles = [];
    for (let tick = 0; tick <= 300; ++tick) {
      assert.equal(submitInputs(vm, image, { direction: [0] }), 0);
      assert.equal(runEvent(vm), 4);
      frames.push(frame(vm, image));
      cycles.push([vm._vm_cycles_low(), vm._vm_cycles_high()]);
      if (vm._vm_frame_at(0, 21) !== 0) break;
    }
    assert.equal(runEvent(vm), 8);
    return { frames, cycles };
  };
  const release = await execute('release');
  const debug = await execute('debug');
  assert.equal(release.frames.length, 133);
  assert.deepEqual(release, debug);
});

test('Native and Node WASM control protocol snapshots agree at every event', async () => {
  const imagePath = projectPath('showcase/public/input-versions.subleq.json');
  const bytes = readFileSync(imagePath);
  const image = JSON.parse(bytes);
  const native = JSON.parse(execFileSync(projectPath(
    'build-native/subleq-control-protocol-snapshot'), [imagePath],
  { encoding: 'utf8' }));
  const vm = await createVm();
  assert.equal(loadImage(vm, image), 0);
  const capture = (point) => ({
    point, status: vm._vm_status(), error: null, pc: vm._vm_pc(),
    cycles_low: vm._vm_cycles_low(), cycles_high: vm._vm_cycles_high(),
    pending_low: vm._vm_pending_version_low(),
    pending_high: vm._vm_pending_version_high(),
    latched_low: vm._vm_latched_version_low(),
    latched_high: vm._vm_latched_version_high(),
    memory: Array.from({ length: vm._vm_memory_cells() },
      (_unused, cell) => vm._vm_memory_at(cell)),
    frame: vm._vm_frame_count() ? frame(vm, image) : null,
    trap: vm._vm_has_trap() ? {
      reason: vm._vm_trap_reason(), site: vm._vm_trap_site(),
      begin: vm._vm_trap_begin(), end: vm._vm_trap_end(),
    } : null,
  });
  const submit = (value) => assert.equal(submitInputs(vm, image,
    { direction: [value] }), 0);
  const event = (expected) => assert.equal(runEvent(vm), expected);
  const one = () => assert.equal(vm._vm_run(1), 2);
  submit(1);
  const trace = [capture('entry')];
  event(4); trace.push(capture('first_present'));
  submit(2); trace.push(capture('after_first_submit'));
  event(3); trace.push(capture('yield'));
  submit(3); trace.push(capture('after_yield_submit'));
  one(); trace.push(capture('yield_resume_one'));
  event(4); trace.push(capture('second_present'));
  event(5); trace.push(capture('wait_input'));
  submit(4); trace.push(capture('after_wait_submit'));
  one(); trace.push(capture('wait_resume_one'));
  event(4); trace.push(capture('third_present'));
  event(8); trace.push(capture('halt'));
  assert.deepEqual(trace, native);
});
