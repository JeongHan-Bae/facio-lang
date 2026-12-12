// Test and verification fixture: compile one FacIO source and run its image on Release WASM.
import assert from 'node:assert/strict';
import { execFileSync } from 'node:child_process';
import { mkdtempSync, readFileSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { createVm, frame, loadImage, projectPath, submitInputs } from './vm.mjs';

export function compileSourceCase(directory, name) {
  const workDir = mkdtempSync(join(tmpdir(), 'facio-compiled-source-'));
  try {
    const artifact = join(workDir, 'program.subleq.json');
    execFileSync(projectPath('build-native/compiler/facioc'),
      ['--target', 'subleq',
        projectPath(`tests/fixtures/${directory}/${name}.facio`), '-o', artifact]);
    return JSON.parse(readFileSync(artifact, 'utf8'));
  } finally {
    rmSync(workDir, { recursive: true, force: true });
  }
}

export async function runSourceCase(directory, name, sample, budget) {
  const image = compileSourceCase(directory, name);
  const vm = await createVm('release');
  assert.equal(loadImage(vm, image), 0);
  assert.equal(submitInputs(vm, image, { sample: [sample] }), 0);
  let yields = 0;
  const frames = [];
  for (let turn = 0; turn < 1_000_000; ++turn) {
    const status = vm._vm_run(budget);
    if (status === 2) continue;
    if (status === 3) { ++yields; continue; }
    if (status === 4) { frames.push(frame(vm, image)); continue; }
    if (status === 8) return { status, yields, frames };
    if (status === -1) return { status, yields,
      reason: vm._vm_trap_reason(),
      begin: vm._vm_trap_begin(), end: vm._vm_trap_end(),
      published: vm._vm_frame_count() };
    throw new Error(`Unexpected WASM status ${status}`);
  }
  throw new Error('Compiled source case exceeded the bounded event count');
}
