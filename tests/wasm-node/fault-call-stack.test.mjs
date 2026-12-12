// Test and verification fixture: compare Release WASM fault paths with
// source-derived byte intervals after a yield and budgeted resume.
import test from 'node:test';
import assert from 'node:assert/strict';
import { execFileSync } from 'node:child_process';
import { mkdtempSync, readFileSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { createVm, loadImage, projectPath, submitInputs } from './vm.mjs';

function sourceInterval(source, needle, start = 0) {
  const begin = source.indexOf(needle, start);
  assert.notEqual(begin, -1);
  return { begin, end: begin + needle.length };
}

function activeCalls(vm, image) {
  const debug = image.source_calls;
  assert.ok(debug);
  let owner = debug.procedures.filter((entry) => entry.entry_point <= vm._vm_pc()).length;
  const reversed = [];
  const seen = new Set();
  while (owner !== 0) {
    assert.ok(!seen.has(owner));
    seen.add(owner);
    const procedure = debug.procedures[owner - 1];
    const continuation = vm._vm_memory_at(procedure.return_address_cell);
    const callers = debug.calls.filter((call) =>
      call.callee_owner === owner && call.continuation_point === continuation);
    assert.equal(callers.length, 1);
    if (procedure.source_id !== null)
      reversed.push({ name: procedure.source_name,
        origin: image.source_sites[callers[0].source_site_id] });
    owner = callers[0].caller_owner;
  }
  return reversed.reverse();
}

async function replay(image, route, budget) {
  const vm = await createVm('release');
  assert.equal(loadImage(vm, image), 0);
  assert.equal(submitInputs(vm, image, { route: [route] }), 0);
  let yields = 0;
  for (let turn = 0; turn < 1_000_000; ++turn) {
    const status = vm._vm_run(budget);
    if (status === 2) continue;
    if (status === 3) { ++yields; continue; }
    assert.equal(status, -1);
    assert.equal(vm._vm_trap_reason(), 2);
    return { yields, fault: {
      begin: vm._vm_trap_begin(), end: vm._vm_trap_end(),
      reason: vm._vm_trap_reason(),
    }, calls: activeCalls(vm, image) };
  }
  throw new Error('fault-after-resume exceeded the bounded event count');
}

test('Release WASM preserves both call intervals after yield and resume', async () => {
  const sourcePath = projectPath('tests/fixtures/fault_after_resume.facio');
  const source = readFileSync(sourcePath, 'utf8');
  const work = mkdtempSync(join(tmpdir(), 'facio-fault-after-resume-'));
  try {
    const artifact = join(work, 'fault.subleq.json');
    execFileSync(projectPath('build-native/compiler/facioc'),
      ['--target', 'subleq', sourcePath, '-o', artifact]);
    const image = JSON.parse(readFileSync(artifact, 'utf8'));
    const fault = sourceInterval(source, 'slots[index]');
    for (const route of [0, 1]) {
      const caller = route === 1 ? 'A' : 'B';
      const topCall = sourceInterval(source, `${caller}();`, source.indexOf('if (route)'));
      const innerBegin = source.indexOf('C(', source.indexOf(`procedure ${caller}`));
      const innerCall = {
        begin: innerBegin, end: source.indexOf(';', innerBegin) + 1,
      };
      let first;
      for (const budget of [1, 7, 1_000_000]) {
        const actual = await replay(image, route, budget);
        assert.equal(actual.yields, 1);
        assert.deepEqual(actual.fault, { ...fault, reason: 2 });
        assert.deepEqual(actual.calls, [
          { name: caller, origin: topCall },
          { name: 'C', origin: innerCall },
        ]);
        if (first) assert.deepEqual(actual, first);
        else first = actual;
      }
    }
  } finally {
    rmSync(work, { recursive: true, force: true });
  }
});
