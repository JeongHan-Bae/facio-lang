// Test and verification fixture: fixed Gherkin Fibonacci vectors on Node WASM.
import test from 'node:test';
import assert from 'node:assert/strict';
import { execFileSync } from 'node:child_process';
import { readFileSync } from 'node:fs';
import { createVm, frame, imageFrom, loadImage, projectPath,
  runEvent, submitInputs } from './vm.mjs';

test('all fixed Fibonacci feature vectors run without a browser', async () => {
  const feature = readFileSync(projectPath('tests/bdd/fib128/fibonacci128.feature'), 'utf8');
  const section = feature.split('Scenario Outline: Publish one known result and halt')[1]
    .split('Scenario: All fixed Fibonacci examples')[0];
  const rows = section.split('\n').filter((line) => line.trimStart().startsWith('|'))
    .map((line) => line.trim().slice(1, -1).split('|').map((cell) => Number(cell.trim())));
  const cases = rows.slice(1);
  assert.equal(cases.length, 192);
  const image = imageFrom('build-native/tests/bdd/fib128/fib128.subleq.json');
  const vm = await createVm();
  for (const [n, ...expected] of cases) {
    assert.equal(loadImage(vm, image), 0, `n=${n}`);
    assert.equal(submitInputs(vm, image, { n: [n] }), 0, `n=${n}`);
    assert.equal(runEvent(vm), 4, `n=${n}`);
    assert.deepEqual(frame(vm, image).map((output) => output.values[0]), expected, `n=${n}`);
    assert.equal(runEvent(vm), 8, `n=${n}`);
  }
});

test('single-instruction budget resumes Fibonacci without changing the result', async () => {
  const image = imageFrom('build-native/tests/bdd/fib128/fib128.subleq.json');
  const vm = await createVm();
  const run = (budget) => {
    assert.equal(loadImage(vm, image), 0);
    assert.equal(submitInputs(vm, image, { n: [3] }), 0);
    assert.equal(runEvent(vm, budget), 4);
    const result = { words: frame(vm, image), pc: vm._vm_pc(),
      cycles: [vm._vm_cycles_low(), vm._vm_cycles_high()],
      memory: Array.from({ length: vm._vm_memory_cells() },
        (_unused, address) => vm._vm_memory_at(address)) };
    assert.equal(runEvent(vm, budget), 8);
    return result;
  };
  assert.deepEqual(run(1), run(100_000));
});

test('Native and Node WASM Fibonacci snapshots agree at budget, pending, trap and halt',
  async () => {
    const native = JSON.parse(execFileSync(projectPath(
      'build-native/tests/bdd/fib128/fib128-native-snapshot'),
    { encoding: 'utf8', maxBuffer: 8 * 1024 * 1024 }));
    const image = imageFrom('build-native/tests/bdd/fib128/fib128.subleq.json');
    const vm = await createVm();
    const capture = (point, error = null) => {
      const trap = vm._vm_has_trap() ? {
        reason: vm._vm_trap_reason(), site: vm._vm_trap_site(),
        begin: vm._vm_trap_begin(), end: vm._vm_trap_end(),
      } : null;
      return { point, error, status: vm._vm_status(), pc: vm._vm_pc(),
        cycles_low: vm._vm_cycles_low(), cycles_high: vm._vm_cycles_high(),
        pending_low: vm._vm_pending_version_low(),
        pending_high: vm._vm_pending_version_high(),
        latched_low: vm._vm_latched_version_low(),
        latched_high: vm._vm_latched_version_high(),
        memory: Array.from({ length: vm._vm_memory_cells() },
          (_unused, address) => vm._vm_memory_at(address)),
        frame: vm._vm_frame_count() ? frame(vm, image) : null, trap };
    };
    const event = () => {
      for (let call = 0; call < 100_000; ++call) {
        const status = vm._vm_run(100_000);
        if (status < 0) return vm._vm_last_error() - 1;
        if (status !== 2) return null;
      }
      throw new Error('Fibonacci event limit exceeded');
    };
    const traces = [];
    for (const { n } of native) {
      assert.equal(loadImage(vm, image), 0);
      assert.equal(submitInputs(vm, image, { n: [n] }), 0);
      const trace = [capture('entry')];
      assert.equal(vm._vm_run(7), 2);
      trace.push(capture('budget7'));
      if (n === 187) {
        assert.equal(submitInputs(vm, image, { n: [2] }), 0);
        trace.push(capture('pending'));
      }
      const reached = event();
      trace.push(capture(n < 0 ? 'trap' : 'present', reached));
      if (n < 0) {
        const again = vm._vm_run(1);
        trace.push(capture('trap_again', again < 0 ? vm._vm_last_error() - 1 : null));
      } else {
        assert.equal(vm._vm_run(0), 4);
        trace.push(capture('present_zero'));
        trace.push(capture('halt', event()));
        const again = vm._vm_run(1);
        trace.push(capture('halt_again', again < 0 ? vm._vm_last_error() - 1 : null));
      }
      traces.push({ n, trace });
    }
    assert.deepEqual(traces, native);
  });
