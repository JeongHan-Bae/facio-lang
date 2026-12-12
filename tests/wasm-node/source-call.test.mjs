// Test and verification fixture: decode source call paths from compiled WASM faults.
import test from 'node:test';
import assert from 'node:assert/strict';
import { execFileSync } from 'node:child_process';
import { mkdtempSync, readFileSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { createVm, loadImage, projectPath, snapshot, submitInputs } from './vm.mjs';

const sourcePath = projectPath('tests/fixtures/source_call_trace.facio');
const source = readFileSync(sourcePath, 'utf8');

function decodeActivePath(vm, image) {
  const debug = image.source_calls;
  assert.ok(debug);
  let owner = debug.procedures.filter((procedure) => procedure.entry_point <= vm._vm_pc()).length;
  const reversed = [];
  const visited = new Set();
  while (owner !== 0) {
    assert.ok(!visited.has(owner));
    visited.add(owner);
    const procedure = debug.procedures[owner - 1];
    const continuation = vm._vm_memory_at(procedure.return_address_cell);
    const calls = debug.calls.filter((call) =>
      call.callee_owner === owner && call.continuation_point === continuation);
    assert.equal(calls.length, 1);
    if (procedure.source_id !== null)
      reversed.push({ name: procedure.source_name,
        origin: image.source_sites[calls[0].source_site_id] });
    owner = calls[0].caller_owner;
  }
  return reversed.reverse();
}

async function faultRoute(route, image, budget) {
  const vm = await createVm();
  assert.equal(loadImage(vm, image), 0);
  assert.equal(submitInputs(vm, image, { route: [route] }), 0);
  for (let turn = 0; turn < 100_000; ++turn) {
    const status = vm._vm_run(budget);
    if (status === 2) continue;
    assert.equal(status, -1);
    assert.equal(vm._vm_trap_reason(), 2);
    return {
      path: decodeActivePath(vm, image),
      state: { ...snapshot(vm, image),
        reason: vm._vm_trap_reason(),
        begin: vm._vm_trap_begin(), end: vm._vm_trap_end() },
    };
  }
  throw new Error('source-call fault exceeded the bounded execution budget');
}

test('Release WASM preserves the actual source call path at one fault PC', async () => {
  const directory = mkdtempSync(join(tmpdir(), 'facio-source-call-'));
  try {
    const artifact = join(directory, 'source-call.subleq.json');
    execFileSync(projectPath('build-native/compiler/facioc'),
      ['--target', 'subleq', sourcePath, '-o', artifact]);
    const image = JSON.parse(readFileSync(artifact, 'utf8'));
    /** @type {Awaited<ReturnType<typeof faultRoute>> | undefined} */
    let firstA;
    /** @type {Awaited<ReturnType<typeof faultRoute>> | undefined} */
    let firstB;
    for (const budget of [1, 7, 1_000_000]) {
      const viaA = await faultRoute(1, image, budget);
      const viaB = await faultRoute(0, image, budget);
      assert.deepEqual(viaA.path.map((frame) => frame.name), ['A', 'C']);
      assert.deepEqual(viaB.path.map((frame) => frame.name), ['B', 'C']);
      assert.equal(viaA.path[1].origin.begin,
        source.indexOf('C();', source.indexOf('procedure A')));
      assert.equal(viaB.path[1].origin.begin,
        source.indexOf('C();', source.indexOf('procedure B')));
      if (firstA && firstB) {
        assert.deepEqual(viaA, firstA);
        assert.deepEqual(viaB, firstB);
      } else { firstA = viaA; firstB = viaB; }
    }
  } finally {
    rmSync(directory, { recursive: true, force: true });
  }
});
