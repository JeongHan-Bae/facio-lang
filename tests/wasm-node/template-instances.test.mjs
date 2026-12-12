// Test and verification fixture: compare compiled template instances on Native and Release WASM.
import test from 'node:test';
import assert from 'node:assert/strict';
import { execFileSync } from 'node:child_process';
import { mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { createVm, frame, loadImage, projectPath, runEvent, snapshot } from './vm.mjs';

const programs = [
  {
    name: 'two independent value specializations',
    source: 'struct Results { int first; int second; }; output Results result; '
      + 'template<int N> procedure multiply(int x, into int dst) { dst = x * N; } '
      + 'multiply<2>(7, result.first); multiply<3>(7, result.second); present();',
    frame: [{ name: 'result', values: [14, 21] }],
  },
  {
    name: 'dependent record signature and into result',
    source: 'template<int Base> requires (Base > 0) struct Fixed { int raw; }; '
      + 'template<int Base> requires (Base > 0) '
      + 'procedure add(Fixed<Base> a, Fixed<Base> b, into Fixed<Base> c) { '
      + 'c = Fixed<Base> { raw: a.raw + b.raw }; } '
      + 'Fixed<256> left = Fixed<256> { raw: 3 }; '
      + 'Fixed<256> right = Fixed<256> { raw: 7 }; '
      + 'Fixed<256> target; output int result; '
      + 'add<256>(left, right, target); result = target.raw; present();',
    frame: [{ name: 'result', values: [10] }],
  },
  {
    name: 'constrained compile-time function specializations',
    source: 'template<int N> consteval function bool positive() { return N > 0; } '
      + 'template<int N> consteval function bool negative() { return N < 0; } '
      + 'template<int N> requires (positive<N>()) '
      + 'consteval function int choose(int x) { return x + N; } '
      + 'template<int M> requires (negative<M>()) '
      + 'consteval function int choose(int x) { return x - M; } '
      + 'const int first = choose<3>(4); '
      + 'const int second = choose<-2>(4); '
      + 'output int result; result = first + second; present();',
    frame: [{ name: 'result', values: [13] }],
  },
  {
    name: 'aggregate record and array template values',
    source: readFileSync(projectPath('tests/fixtures/templates/aggregate_template.facio'), 'utf8'),
    frame: [{ name: 'result', values: [7, 7, 7] }],
  },
];

test('template images match Native memory, frames and Reset on Release WASM',
  async () => {
    const vm = await createVm();
    for (const program of programs) {
      const directory = mkdtempSync(join(tmpdir(), 'facio-template-procedure-'));
      try {
        const input = join(directory, 'program.facio');
        const artifact = join(directory, 'program.subleq.json');
        writeFileSync(input, program.source);
        execFileSync(projectPath('build-native/compiler/facioc'),
          ['--target', 'subleq', input, '-o', artifact]);
        const image = JSON.parse(readFileSync(artifact, 'utf8'));
        const native = JSON.parse(execFileSync(projectPath(
          'build-native/subleq-compiled-native-snapshot'), [artifact],
        { encoding: 'utf8' }));
        const memory = () => Array.from({ length: vm._vm_memory_cells() },
          (_unused, cell) => vm._vm_memory_at(cell));
        assert.equal(loadImage(vm, image), 0, program.name);
        assert.deepEqual(memory(), native.load_memory, program.name);
        assert.equal(runEvent(vm), 4, program.name);
        assert.deepEqual(frame(vm, image), program.frame, program.name);
        assert.deepEqual(frame(vm, image), native.frame, program.name);
        assert.deepEqual(memory(), native.frame_memory, program.name);
        assert.equal(vm._vm_reset(), 0, program.name);
        assert.deepEqual(memory(), native.reset_memory, program.name);
        assert.equal(runEvent(vm), 4, program.name);
        assert.deepEqual(frame(vm, image), native.replayed_frame, program.name);
        assert.deepEqual(memory(), native.replayed_memory, program.name);
      } finally {
        rmSync(directory, { recursive: true, force: true });
      }
    }
  });

test('output template matches handwritten expansion across Native and WASM budgets',
  { timeout: 60_000 }, async () => {
    const sources = [
      'struct Results { int first; int second; }; output Results result; '
        + 'template<int N> procedure choose(int x, into int dst) { '
        + 'if (x > 0) { dst = x + N; return; } dst = N; } '
        + 'choose<2>(1, result.first); present(); '
        + 'choose<3>(0, result.second); present();',
      'struct Results { int first; int second; }; output Results result; '
        + 'procedure choose_first(int x) { '
        + 'if (x > 0) { result.first = x + 2; return; } result.first = 2; } '
        + 'procedure choose_second(int x) { '
        + 'if (x > 0) { result.second = x + 3; return; } result.second = 3; } '
        + 'choose_first(1); present(); choose_second(0); present();',
    ];
    const directory = mkdtempSync(join(tmpdir(), 'facio-template-observables-'));
    try {
      const traces = [];
      for (const [index, source] of sources.entries()) {
        const input = join(directory, `program-${index}.facio`);
        const artifact = join(directory, `program-${index}.subleq.json`);
        writeFileSync(input, source);
        execFileSync(projectPath('build-native/compiler/facioc'),
          ['--target', 'subleq', input, '-o', artifact], { timeout: 10_000 });
        const image = JSON.parse(readFileSync(artifact, 'utf8'));
        const budgetTraces = [];
        for (const budget of [1, 100_000]) {
          const native = JSON.parse(execFileSync(projectPath(
            'build-native/subleq-compiled-native-snapshot'),
          [artifact, '--trace-budget', String(budget)],
          { encoding: 'utf8', timeout: 30_000, maxBuffer: 8 * 1024 * 1024 }));
          const vm = await createVm();
          assert.equal(loadImage(vm, image), 0);
          const wasm = [];
          for (let eventIndex = 0; eventIndex < 4; eventIndex += 1) {
            const event = runEvent(vm, budget);
            const state = snapshot(vm, image);
            wasm.push({ event, pc: state.pc,
              cycles_low: state.cycles_low, cycles_high: state.cycles_high,
              memory: state.memory, frame: state.frame });
            if (event === 8) break;
          }
          assert.deepEqual(wasm, native,
            `Native/WASM state differs for source ${index}, budget ${budget}`);
          assert.deepEqual(native.map(({ event }) => event), [4, 4, 8]);
          budgetTraces.push(native);
        }
        assert.deepEqual(budgetTraces[0], budgetTraces[1],
          `budget resume differs for source ${index}`);
        traces.push(budgetTraces[0].map(({ event, frame: output }) => ({ event, frame: output })));
      }
      assert.deepEqual(traces[0], traces[1],
        'output template and handwritten expansion differ at observable events');
    } finally {
      rmSync(directory, { recursive: true, force: true });
    }
  });
