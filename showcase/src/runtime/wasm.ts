import createModule from './generated/subleq-vm.js';


export type WasmModule = {
  HEAP32: Int32Array;
  _vm_alloc(bytes: number): number;
  _vm_free(pointer: number): void;
  _vm_load(pointer: number, length: number, memoryCells: number, entryPoint: number): number;
  _vm_load_full(image: number, length: number, memoryCells: number, entryPoint: number,
    exports: number, exportCount: number, sites: number, siteCount: number,
    hasDiagnostic: number, reasonAddress: number, siteAddress: number): number;
  _vm_submit_inputs(pointer: number, length: number): number;
  _vm_run(budget: number): number;
  _vm_reset(): number;
  _vm_status(): number;
  _vm_last_error(): number;
  _vm_pc(): number;
  _vm_memory_cells(): number;
  _vm_memory_at(address: number): number;
  _vm_cpu_storage_address(): number;
  _vm_max_memory_cells(): number;
  _vm_max_export_bindings(): number;
  _vm_max_source_sites(): number;
  _vm_max_instruction_budget(): number;
  _vm_max_import_buffer_bytes(): number;
  _vm_cpu_memory_address(): number;
  _vm_cpu_allocations(): number;
  _vm_cpu_deallocations(): number;
  _vm_frame_count(): number;
  _vm_frame_length(output: number): number;
  _vm_frame_at(output: number, cell: number): number;
  _vm_has_trap(): number;
  _vm_trap_reason(): number;
  _vm_trap_site(): number;
  _vm_trap_begin(): number;
  _vm_trap_end(): number;
  _vm_latched_version_low(): number;
  _vm_latched_version_high(): number;
  _vm_pending_version_low(): number;
  _vm_pending_version_high(): number;
};

export type ExportBinding = {
  name: string;
  address: number;
  length: number;
  access: 'read' | 'write';
};

export type SourceSite = { begin: number; end: number };
export type Diagnostic = { reasonAddress: number; siteAddress: number };

export type ProgramImage = {
  image: number[];
  memoryCells: number;
  entryPoint: number;
  exports: ExportBinding[];
  sourceSites: SourceSite[];
  diagnostic?: Diagnostic;
};

const errorNames = [
  'unsupported version', 'invalid image', 'invalid entry point', 'invalid export',
  'invalid input', 'invalid diagnostic', 'input version exhausted',
  'no program', 'not resumable', 'input required', 'invalid PC', 'invalid operand',
  'invalid branch', 'program trap', 'out of memory', 'internal error',
  'invalid budget',
  'resource limit exceeded',
] as const;

export const maxProgramJsonBytes = 32 * 1024 * 1024;
export const maxCpuCells = 393_216;
type MachineLimits = {
  memoryCells: number;
  exportBindings: number;
  sourceSites: number;
};
const defaultMachineLimits: MachineLimits = {
  memoryCells: maxCpuCells,
  exportBindings: 4_096,
  sourceSites: 131_072,
};
function machineLimits(vm: WasmModule): MachineLimits {
  return {
    memoryCells: vm._vm_max_memory_cells(),
    exportBindings: vm._vm_max_export_bindings(),
    sourceSites: vm._vm_max_source_sites(),
  };
}
const maxProgramJsonDepth = 32;
const maxProgramJsonNodes = 1_500_000;

export function parseProgramJson(text: string): unknown {
  if (new TextEncoder().encode(text).byteLength > maxProgramJsonBytes)
    throw new Error('Program Image JSON exceeds 32 MiB');
  let depth = 0;
  let nodes = 0;
  let quoted = false;
  let escaped = false;
  for (const char of text) {
    if (quoted) {
      if (escaped) escaped = false;
      else if (char === '\\') escaped = true;
      else if (char === '"') quoted = false;
    } else if (char === '"') {
      quoted = true;
    } else if (char === '{' || char === '[') {
      if (++depth > maxProgramJsonDepth) throw new Error('Program Image JSON exceeds nesting limit');
      if (++nodes > maxProgramJsonNodes) throw new Error('Program Image JSON exceeds node limit');
    } else if (char === '}' || char === ']') {
      --depth;
    } else if (char === ',' || char === ':') {
      if (++nodes > maxProgramJsonNodes) throw new Error('Program Image JSON exceeds node limit');
    }
  }
  return JSON.parse(text) as unknown;
}

export async function readProgramResponse(response: Response): Promise<unknown> {
  if (!response.body) throw new Error('Program Image response has no body');
  const reader = response.body.getReader();
  const decoder = new TextDecoder('utf-8', { fatal: true });
  const parts: string[] = [];
  let bytes = 0;
  try {
    while (true) {
      const { done, value } = await reader.read();
      if (done) break;
      bytes += value.byteLength;
      if (bytes > maxProgramJsonBytes) throw new Error('Program Image JSON exceeds 32 MiB');
      parts.push(decoder.decode(value, { stream: true }));
    }
    parts.push(decoder.decode());
  } finally {
    await reader.cancel().catch(() => undefined);
    reader.releaseLock();
  }
  return parseProgramJson(parts.join(''));
}

function uint32(value: unknown, label: string): number {
  if (typeof value !== 'number' || !Number.isSafeInteger(value) ||
      value < 0 || value > 0xffff_ffff) throw new Error(`${label} must be uint32`);
  return value;
}

const utf8 = new TextEncoder();

function compareExportNames(left: string, right: string): number {
  const a = utf8.encode(left);
  const b = utf8.encode(right);
  for (let index = 0; index < Math.min(a.length, b.length); index += 1)
    if (a[index] !== b[index]) return a[index] - b[index];
  return a.length - b.length;
}

export function parseProgram(
  value: unknown, limits: MachineLimits = defaultMachineLimits,
): ProgramImage {
  if (!value || typeof value !== 'object') throw new Error('Program Image must be an object');
  const data = value as Record<string, unknown>;
  if (data.format !== 'subleq-program' || uint32(data.version, 'version') !== 1 ||
      uint32(data.abi, 'abi') !== 1) throw new Error('Unsupported format or ABI');
  if (!data.machine || typeof data.machine !== 'object') throw new Error('Missing machine settings');
  const machine = data.machine as Record<string, unknown>;
  if (uint32(machine.cell_bits, 'cell_bits') !== 32) throw new Error('Unsupported cell width');
  const count = uint32(machine.memory_cells, 'memory_cells');
  const entryPoint = uint32(machine.entry_point, 'entry_point');
  if (count < 3 || count > limits.memoryCells || entryPoint > count - 3) {
    throw new Error('Invalid memory capacity or entry point');
  }
  if (!Array.isArray(data.image) || data.image.length > count ||
      !data.image.every((cell) => typeof cell === 'number' && Number.isInteger(cell) &&
        cell >= -0x8000_0000 && cell <= 0x7fff_ffff)) {
    throw new Error('Invalid int32 image');
  }
  const rawExports = data.exports ?? {};
  if (!rawExports || typeof rawExports !== 'object' || Array.isArray(rawExports)) {
    throw new Error('Invalid export bindings');
  }
  if (Object.keys(rawExports).length > limits.exportBindings)
    throw new Error('Export binding count exceeds resource limit');
  let totalExportCells = 0;
  const exports = Object.entries(rawExports as Record<string, unknown>)
    .sort(([left], [right]) => compareExportNames(left, right)).map(([name, raw]) => {
    if (!raw || typeof raw !== 'object' || Array.isArray(raw)) {
      throw new Error(`Invalid export ${name}`);
    }
    const item = raw as Record<string, unknown>;
    const address = uint32(item.address, `${name}.address`);
    const length = uint32(item.length, `${name}.length`);
    if (!name || item.type !== 'i32' ||
        (item.access !== 'read' && item.access !== 'write') ||
        length === 0 || address >= count || length > count - address) {
      throw new Error(`Invalid export ${name}`);
    }
    totalExportCells += length;
    if (totalExportCells > limits.memoryCells)
      throw new Error('Export Cell count exceeds resource limit');
    const access: ExportBinding['access'] = item.access === 'read' ? 'read' : 'write';
    return { name, address, length, access };
  });
  const rawSites = data.source_sites ?? [];
  if (!Array.isArray(rawSites) || rawSites.length > limits.sourceSites)
    throw new Error('Invalid source sites');
  const sourceSites = rawSites.map((raw, index) => {
    if (!raw || typeof raw !== 'object' || Array.isArray(raw)) {
      throw new Error(`Invalid source site ${index}`);
    }
    const site = raw as Record<string, unknown>;
    const begin = uint32(site.begin, `source site ${index}.begin`);
    const end = uint32(site.end, `source site ${index}.end`);
    if (end < begin) throw new Error(`Invalid source site ${index}`);
    return { begin, end };
  });
  let diagnostic: Diagnostic | undefined;
  if (data.diagnostic !== undefined && data.diagnostic !== null) {
    if (typeof data.diagnostic !== 'object' || Array.isArray(data.diagnostic)) {
      throw new Error('Invalid diagnostic');
    }
    const raw = data.diagnostic as Record<string, unknown>;
    const reasonAddress = uint32(raw.reason_address, 'reason_address');
    const siteAddress = uint32(raw.site_address, 'site_address');
    if (sourceSites.length === 0 || reasonAddress >= count || siteAddress >= count ||
        reasonAddress === siteAddress) throw new Error('Invalid diagnostic');
    diagnostic = { reasonAddress, siteAddress };
  }
  return { image: data.image as number[], memoryCells: count, entryPoint,
    exports, sourceSites, diagnostic };
}

export async function createWasmRuntime(): Promise<WasmModule> {
  return createModule({ locateFile: (file) => assetUrl(`wasm/${file}`) });
}

export function assetUrl(path: string): string {
  return new URL(path, document.baseURI).href;
}

export function wasmError(vm: WasmModule): string {
  const code = vm._vm_last_error();
  const name = errorNames[code - 1] ?? `runtime error ${code}`;
  return code === 14 && vm._vm_has_trap() ?
    `${name}: reason=${vm._vm_trap_reason()} site=${vm._vm_trap_site()} ` +
      `span=${vm._vm_trap_begin()}:${vm._vm_trap_end()}` : name;
}

function allocateWords(vm: WasmModule, words: number[]): number {
  const bytes = words.length * 4;
  if (bytes > vm._vm_max_import_buffer_bytes())
    throw new Error('WASM import buffer exceeds VM limit');
  const pointer = vm._vm_alloc(bytes);
  if (words.length && pointer === 0) throw new Error('Unable to allocate WASM input');
  if (words.length) vm.HEAP32.set(words, pointer / 4);
  return pointer;
}

export function loadProgram(vm: WasmModule, value: unknown): ProgramImage {
  const program = parseProgram(value, machineLimits(vm));
  const exports = program.exports.flatMap((item) =>
    [item.address, item.length, item.access === 'write' ? 1 : 0]);
  const sites = program.sourceSites.flatMap((site) => [site.begin, site.end]);
  const pointers: number[] = [];
  try {
    pointers.push(allocateWords(vm, program.image));
    pointers.push(allocateWords(vm, exports));
    pointers.push(allocateWords(vm, sites));
    if (vm._vm_load_full(pointers[0], program.image.length, program.memoryCells, program.entryPoint,
        pointers[1], program.exports.length, pointers[2], program.sourceSites.length,
        program.diagnostic ? 1 : 0, program.diagnostic?.reasonAddress ?? 0,
        program.diagnostic?.siteAddress ?? 0) !== 0) {
      throw new Error(wasmError(vm));
    }
  } finally {
    for (const pointer of pointers) vm._vm_free(pointer);
  }
  return program;
}

export function submitInputs(vm: WasmModule, program: ProgramImage, value: unknown): void {
  if (!value || typeof value !== 'object' || Array.isArray(value)) {
    throw new Error('Input must be a complete named object');
  }
  const inputs = value as Record<string, unknown>;
  const writable = program.exports.filter((item) => item.access === 'write');
  if (Object.keys(inputs).length !== writable.length) {
    throw new Error('Input snapshot must include every input exactly once');
  }
  const words: number[] = [];
  for (const item of writable) {
    const cells = inputs[item.name];
    if (!Array.isArray(cells) || cells.length !== item.length ||
        !cells.every((cell) => typeof cell === 'number' && Number.isInteger(cell) &&
          cell >= -0x8000_0000 && cell <= 0x7fff_ffff)) {
      throw new Error(`Invalid input ${item.name}`);
    }
    words.push(...cells as number[]);
  }
  const pointer = allocateWords(vm, words);
  try {
    if (vm._vm_submit_inputs(pointer, words.length) !== 0) throw new Error(wasmError(vm));
  } finally {
    vm._vm_free(pointer);
  }
}

export function readFrame(vm: WasmModule, program: ProgramImage): Record<string, number[]> {
  const readable = program.exports.filter((item) => item.access === 'read');
  if (vm._vm_frame_count() !== readable.length) throw new Error('Frame export count mismatch');
  const frame: Record<string, number[]> = {};
  readable.forEach((item, output) => {
    if (vm._vm_frame_length(output) !== item.length) throw new Error(`Frame length mismatch: ${item.name}`);
    frame[item.name] = Array.from({ length: item.length }, (_, cell) => vm._vm_frame_at(output, cell));
  });
  return frame;
}
