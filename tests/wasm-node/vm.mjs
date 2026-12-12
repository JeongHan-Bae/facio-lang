// Test and verification fixture: run the WASM machine directly in Node.
import { readFileSync } from 'node:fs';
import { fileURLToPath } from 'node:url';

/**
 * @typedef {{ address: number, length: number, access: 'read' | 'write' }} ExportBinding
 * @typedef {{ begin: number, end: number }} SourceSite
 * @typedef {{ reason_address: number, site_address: number }} Diagnostic
 * @typedef {{ entry_point: number, return_address_cell: number,
 *   source_id: number | null, source_name: string }} SourceProcedure
 * @typedef {{ continuation_point: number, caller_owner: number,
 *   callee_owner: number, source_site_id: number }} SourceCall
 * @typedef {{
 *   image: number[],
 *   machine: { memory_cells: number, entry_point: number },
 *   exports: Record<string, ExportBinding>,
 *   source_sites?: SourceSite[],
 *   diagnostic?: Diagnostic
 *   source_calls?: { procedures: SourceProcedure[], calls: SourceCall[] }
 * }} ProgramImage
 */

export function projectPath(relative) {
  return fileURLToPath(new URL(`../../${relative}`, import.meta.url));
}

export function imageFrom(relative) {
  return /** @type {ProgramImage} */ (JSON.parse(readFileSync(projectPath(relative), 'utf8')));
}

const utf8 = new TextEncoder();

/** @param {ProgramImage} image */
function exportEntries(image) {
  const compare = (left, right) => {
    const a = utf8.encode(left);
    const b = utf8.encode(right);
    for (let index = 0; index < Math.min(a.length, b.length); index += 1)
      if (a[index] !== b[index]) return a[index] - b[index];
    return a.length - b.length;
  };
  return Object.entries(image.exports ?? {})
    .sort(([left], [right]) => compare(left, right));
}

export async function createVm(variant = 'release') {
  const modulePath = projectPath(`build-wasm-${variant}-7.0.1/runtime/subleq-vm-node.mjs`);
  const { default: createModule } = await import(modulePath);
  return createModule();
}

export function allocate(vm, words) {
  if (words.length === 0) return 0;
  const pointer = vm._vm_alloc(words.length * 4);
  if (!pointer) throw new Error(`WASM allocation failed: ${vm._vm_last_error()}`);
  vm.HEAP32.set(words, pointer / 4);
  return pointer;
}

/** @param {ProgramImage} image */
export function loadImage(vm, image, entryPoint = image.machine.entry_point,
                          words = image.image) {
  const descriptors = exportEntries(image);
  const exports = descriptors.flatMap(([, item]) =>
    [item.address, item.length, item.access === 'write' ? 1 : 0]);
  const sites = (image.source_sites ?? []).flatMap((site) => [site.begin, site.end]);
  const pointers = [allocate(vm, words), allocate(vm, exports), allocate(vm, sites)];
  try {
    const diagnostic = image.diagnostic;
    return vm._vm_load_full(pointers[0], words.length,
      image.machine.memory_cells, entryPoint,
      pointers[1], descriptors.length, pointers[2], sites.length / 2,
      diagnostic ? 1 : 0, diagnostic?.reason_address ?? 0,
      diagnostic?.site_address ?? 0);
  } finally {
    for (const pointer of pointers) if (pointer) vm._vm_free(pointer);
  }
}

/** @param {ProgramImage} image */
export function submitInputs(vm, image, values) {
  const words = exportEntries(image)
    .filter(([, item]) => item.access === 'write')
    .flatMap(([name, item]) => {
      const input = values[name];
      if (!Array.isArray(input) || input.length !== item.length)
        throw new Error(`Incomplete input ${name}`);
      return input;
    });
  const pointer = allocate(vm, words);
  try { return vm._vm_submit_inputs(pointer, words.length); }
  finally { if (pointer) vm._vm_free(pointer); }
}

export function runEvent(vm, budget = 100_000) {
  for (let slice = 0; slice < 1_000_000; ++slice) {
    const status = vm._vm_run(budget);
    if (status < 0) throw new Error(`WASM execution failed: ${vm._vm_last_error()}`);
    if (status !== 2) return status;
  }
  throw new Error('WASM event limit exceeded');
}

/** @param {ProgramImage} image */
export function frame(vm, image) {
  return exportEntries(image)
    .filter(([, item]) => item.access === 'read')
    .map(([name, item], index) => ({ name,
      values: Array.from({ length: item.length }, (_unused, cell) =>
        vm._vm_frame_at(index, cell)) }));
}

/** @param {ProgramImage} image */
export function snapshot(vm, image) {
  return {
    status: vm._vm_status(), pc: vm._vm_pc(),
    cycles_low: vm._vm_cycles_low(), cycles_high: vm._vm_cycles_high(),
    frame: frame(vm, image),
    memory: Array.from({ length: vm._vm_memory_cells() },
      (_unused, address) => vm._vm_memory_at(address)),
  };
}
