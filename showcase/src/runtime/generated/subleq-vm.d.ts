import type { WasmModule } from '../wasm';

declare const createModule: (options: { locateFile: (file: string) => string }) => Promise<WasmModule>;
export default createModule;
