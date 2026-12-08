# WASM Runner storage and build contract

Guest CPU memory capacity comes from Program Image `machine.memory_cells`; `image.length` is only the initial data
length. The Runtime is header-only and each Native or WASM Runner executable has one project translation unit. There is
no Runtime static library whose compilation could miss Release options.

## Capacity and ownership

The default maximum is **393,216 Cells**. This is a configurable build limit, not an ABI constant.
`SUBLEQ_MAX_MEMORY_CELLS` has a `#ifndef` default in
the [shared machine contract](../machine-spec/include/subleq/machine.hpp), and CMake propagates its cache value to
Compiler, Native VM, WASM VM and tests. The other four resource limits are configured the same way;
see [Build and test](../BUILD.md#configurable-machine-limits). An image above the module's configured limit fails
explicitly; the VM neither truncates nor expands the CPU array. Measured image sizes and storage headroom are in
the [benchmark ledger](../tests/perf/README.md).

`machine.hpp` includes its implementation header once, and the implementation header does not include `machine.hpp`
back. Native `main.cpp` includes the CLI Runner header; WASM `main.cpp` includes the Bridge header. `subleq_runtime` and
the Native JSON adapter are CMake INTERFACE targets. Runtime TDD executables each have a single test entry.

The WASM bridge declares a static `uint32_t cpu_storage[subleq::max_memory_cells]`, then a `CpuStorageResource`, then a
`Machine`. Construction and destruction order binds the storage to the module instance lifetime. The resource checks
bytes, alignment and duplicate occupancy; it has no heap fallback. The Machine's
`jh::runtime_arr<uint32_t, std::pmr::polymorphic_allocator<uint32_t>>` leases this array on Load. Run uses the same
address; Reset clears and restores the initial image in place. The initial image is recovery data, not another
executable CPU memory. A local array inside an exported function would expire between calls and cannot be used for this
purpose.

On successful Load and Reset the Bridge checks CPU storage identity and allocation count. Native tiny-tests exercise
repeated occupancy, excess size, invalid alignment, destructor release and repeated Load/Run/Reset. Direct Node WASM
tests cover the default **393,216-cell** capacity in Debug and Release: Load, HALT, Reset and oversized-declaration
rejection. The CPU pointer remains fixed, allocation count stays at one and deallocation count at zero.

Native `runtime-machine` and [Node WASM tests](../tests/wasm-node/machine.test.mjs) also check independent machines,
input versions, budget stops and Reset without a browser. Two WASM module instances have distinct underlying
`HEAP32.buffer` objects even if their numeric offsets happen to match. The full Native/WASM event and memory comparisons
are in the [Node cross-runtime tests](../tests/wasm-node/cross-runtime.test.mjs).

## Release and Debug compilation

The SDK is **Emscripten 7.0.1** (revision `ac0578743420bcbe9a4f77d0b6599c25f8d43702`, Clang 24.0.0git).
`bash .github/workflows/test-scripts/build-wasm.sh release` and
`bash .github/workflows/test-scripts/build-wasm.sh debug` use separate build directories. Each also builds a Node-only
test module; only the browser Release module is copied to `showcase/public/wasm`. Release compiles its WASM translation
units with `-O3 -ftree-vectorize -funroll-loops`; the linked output receives the same optimization flags. Debug keeps
`-g -fstack-usage` and links `-sSTACK_OVERFLOW_CHECK=2`. Both use a 64 KiB stack.

For the current default Release build, `ninja -C build-wasm-release-7.0.1 -t commands subleq-wasm` reports the following
compile and link commands (line wraps added):

```sh
.deps/emsdk/upstream/emscripten/em++ \
  -DSUBLEQ_MAX_EXPORT_BINDINGS=4096 -DSUBLEQ_MAX_IMPORT_BUFFER_BYTES=16777216 \
  -DSUBLEQ_MAX_INSTRUCTION_BUDGET=1000000 -DSUBLEQ_MAX_MEMORY_CELLS=393216 \
  -DSUBLEQ_MAX_SOURCE_SITES=131072 \
  -Iruntime/include -Imachine-spec/include -I.deps/wasm/jh_toolkit-src/include \
  -O3 -DNDEBUG -std=c++20 -O3 -ftree-vectorize -funroll-loops \
  -c runtime/adapters/wasm/main.cpp -o runtime/CMakeFiles/subleq-wasm.dir/adapters/wasm/main.cpp.o
.deps/emsdk/upstream/emscripten/em++ \
  -O3 -DNDEBUG -O3 -ftree-vectorize -funroll-loops \
  -sMODULARIZE=1 -sEXPORT_ES6=1 -sENVIRONMENT=web -sSTACK_SIZE=65536 \
  -sALLOW_MEMORY_GROWTH=1 -sEXPORTED_RUNTIME_METHODS=HEAP32 \
  runtime/CMakeFiles/subleq-wasm.dir/adapters/wasm/main.cpp.o -o runtime/subleq-vm.js
```

The reproducible command above omits local absolute path prefixes, dependency flags and the machine-specific linker
search path from the raw Ninja output; all relevant `-D`, optimization and Emscripten options are shown. The duplicated
`-O3` comes from CMake Release and the explicit Runner target; no lower optimization option follows it.
`em++ -### -O3 -ftree-vectorize` showed Clang loop and SLP vectorization enabled. Actual SIMD generation for every loop
is not required and no hand-written SIMD was introduced.

With a custom `SUBLEQ_MAX_MEMORY_CELLS=400000` and four other non-default limits, the WASM compile command contained all
five definitions. The resulting module reported 400,000 Cells through its exported getter and loaded a conforming
independently authored image at that declared capacity. Playwright passed at both browser entries. The default Release
build and Web assets were then restored. The Web host reads the module's limit getters when validating a Program Image,
so its load boundary follows the actual compiled module.

Debug/Release timing, image sizes, memory offsets and stack-usage measurements are in
the [benchmark ledger](../tests/perf/README.md).
