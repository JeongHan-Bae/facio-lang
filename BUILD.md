# Build and test FacIO

Build `facioc` and `subleq-vm` separately or together with the Native preset. The
[architecture](docs/architecture.md#dependency-direction-and-boundaries) defines their dependency boundary.

## Dependency acquisition

The repository does **not** fetch every dependency library through CMake. Each ecosystem uses its own acquisition path:

| Dependency source                                                     | Acquisition                                                   | Version boundary                                                          |
|-----------------------------------------------------------------------|---------------------------------------------------------------|---------------------------------------------------------------------------|
| JH-Toolkit, including tiny-test and Simple-Cucumber                   | Top-level CMake `FetchContent` in `cmake/Dependencies.cmake`  | Immutable commit `1ee812906bfc4fc2202daf858aaae5acc0cc79e2`               |
| nlohmann_json                                                         | Top-level CMake `FetchContent` archive                        | Immutable commit archive `65ee68451d8eb2b5f3a30b410476ab83deb3289b`       |
| Cucumber Gherkin                                                      | Transitive CMake `FetchContent` in JH-Toolkit Simple-Cucumber | Upstream tag `v42.0.0`, not a top-level immutable commit pin              |
| Cucumber Messages                                                     | Transitive CPM acquisition by Gherkin                         | `v34.2.0` with upstream digest `073f951ce615149a1532185fbae013ad908a918e` |
| React, React DOM, TypeScript, Vite, Playwright and other Web packages | `npm ci --prefix showcase`                                    | Exact dependency tree in tracked `showcase/package-lock.json`             |

The CMake presets place their fetched sources under `.deps/` (Native Debug, Native Release, Compiler-only,
Language-only and Runtime-only use separate build directories); the WASM build script uses `.deps/wasm`. The root `.gitignore` excludes `/.deps/`, and no file
inside it is tracked. The `language-only` preset fetches JH-Toolkit but does not configure nlohmann_json or the SUBLEQ
backend. A populated cache can be used with `-DFETCHCONTENT_FULLY_DISCONNECTED=ON`; a fresh configuration needs network
access to acquire the CMake-managed sources.

Toolchains and test browsers are separate from these libraries. CMake **finds but does not install** Flex, Bison and the
Python interpreter used by Native BDD. Node.js/npm must be installed before `npm ci`.
`.github/workflows/test-scripts/build-wasm.sh` expects Emscripten **7.0.1** already installed at `.deps/emsdk` and
checks that version; it does not download the SDK. `.github/workflows/test-scripts/test-web-e2e.sh` points Playwright to
`.deps/playwright-browsers` but does not install Chromium. After `npm ci`, acquire the matching browser with
`PLAYWRIGHT_BROWSERS_PATH="$PWD/.deps/playwright-browsers" showcase/node_modules/.bin/playwright install chromium`
before running browser tests. These setup steps are not a single CMake dependency pull.

## Native products

```sh
cmake --preset language-only
cmake --build --preset language-only
ctest --test-dir build-language --output-on-failure

cmake --preset compiler-only
cmake --build --preset compiler-only
ctest --test-dir build-compiler --output-on-failure

cmake --preset runtime-only
cmake --build --preset runtime-only
ctest --test-dir build-runtime --output-on-failure

./build-compiler/compiler/facioc --target subleq examples/counter/minimal.facio -o build-compiler/minimal.subleq.json
./build-runtime/runtime/subleq-vm build-compiler/minimal.subleq.json
```

The minimal example publishes one frame event and halts. By default the Native CLI prints `FRAME_READY` followed by
`HALTED`, plus readable output values when present, such as `OUTPUT result=[42]`. Use
`subleq-vm --trace <program.subleq.json>` to add PC and Guest Cycle Count to each status and show intermediate budget
returns. Errors and source-located language traps remain visible in both modes. The WASM Runner writes no status
lines; [Node machine tests](tests/wasm-node/) inspect its state directly, including the independently
authored [VM fixture](tests/fixtures/runtime/independent-image.json). The browser page shows only the Breakout game
and its controls.

Install each product separately:

```sh
cmake --install build-compiler --component facioc --prefix ./install-compiler
cmake --install build-runtime --component subleq-vm --prefix ./install-vm
```

The `native` preset builds both products and their combined tiny-test and BDD targets:

```sh
cmake --preset native
cmake --build --preset native
ctest --test-dir build-native --output-on-failure
```

For an optimized Native build of the same targets, use the separate Release preset:

```sh
cmake --preset native-release
cmake --build --preset native-release --parallel 4
ctest --test-dir build-native-release --output-on-failure
```

The Release preset exports `build-native-release/compile_commands.json` so the effective flags for the VM and the
BDD executables that compile the header-only Machine can be checked. It uses an isolated `.deps/native-release` build
directory and applies one Release policy to JH-Toolkit and FacIO Native targets. CMake supplies `-O3`; the project adds
`-ftree-vectorize`, `-funroll-loops` and `-fno-omit-frame-pointer`, with `-march=native` when supported. The `native`
preset remains the Debug build.

Flex/Bison generate scanner and parser files only in the build tree. The separate `facio_language` target contains
Scanner, Parser, Semantic AST, High IR and Mid IR language work and can be built without the SUBLEQ backend. Public
`compile()` returns Mid IR. The `facioc` entry requires `--target subleq`, then uses the `facio_subleq_backend`
TargetBackend Port and a JSON ArtifactWriter Port that writes to `std::ostream`. Missing or unknown targets are
rejected. The Language-only preset builds the real-source target-Port and ostream-writer tests without linking
machine-spec, the SUBLEQ backend or JSON. These boundaries are described in the [architecture](docs/architecture.md). The VM
owns bounded execution, input versions, immutable published frames, reset, halt and structured language traps through
its three Runtime Ports.

## Configurable machine limits

The shared [machine contract](machine-spec/include/subleq/machine.hpp) provides `#ifndef` defaults. CMake exposes the
same names as cache variables and sends them through the `subleq::machine_spec` INTERFACE target to every dependent
translation unit. Configure Compiler and VM with the **same values** when they exchange images; a smaller VM can reject
an otherwise valid image.

| CMake cache variable / preprocessor macro |  Default |
|-------------------------------------------|---------:|
| `SUBLEQ_MAX_MEMORY_CELLS`                 |   393216 |
| `SUBLEQ_MAX_EXPORT_BINDINGS`              |     4096 |
| `SUBLEQ_MAX_SOURCE_SITES`                 |   131072 |
| `SUBLEQ_MAX_INSTRUCTION_BUDGET`           |  1000000 |
| `SUBLEQ_MAX_IMPORT_BUFFER_BYTES`          | 16777216 |

For example, `cmake --preset runtime-only -DSUBLEQ_MAX_MEMORY_CELLS=400000` makes the Native VM accept up to 400,000
guest cells. CMake validates positive decimal values and their machine ranges; the header also statically checks direct
non-CMake overrides. The max memory value controls the WASM CPU array at compile time. The import buffer limit is
separate: an image whose encoded cells exceed it cannot be imported in one call even when its declared guest memory
capacity is legal.

The compiler has a separate, target-independent prerequisite traversal bound. Set
`-DFACIO_MAX_PREREQUISITE_DEPTH=<positive integer>` when configuring a Compiler or Language build; the default is 128
and CMake accepts values through 4096. It is passed as a preprocessor macro to Semantic AST analysis. The active
index stack and source-edge storage reserve that capacity, and a request beyond it returns source-located
`program_too_large`. This setting does not change the Program Image or VM limits.

## WASM and FacIO Breakout Showcase

The WASM build script uses the Emscripten 7.0.1 SDK in `.deps/emsdk`:

```sh
bash .github/workflows/test-scripts/build-wasm.sh release
bash .github/workflows/test-scripts/build-wasm.sh debug
bash .github/workflows/test-scripts/build-sample.sh
node --test tests/wasm-node/*.test.mjs
npm ci --prefix showcase
npm --prefix showcase run build
bash .github/workflows/test-scripts/test-web-e2e.sh --reporter=dot
npm --prefix showcase run dev
```

Release uses `-O3 -ftree-vectorize -funroll-loops`; Debug has a separate artifact and stack overflow checks. Each Runner
is one project translation unit and no Runtime static library is built. The script copies only the browser Release
`subleq-vm.js` and `subleq-vm.wasm` to ignored `showcase/public/wasm`; Node-only Release and Debug modules remain in
their build directories for machine tests. To override a limit for a WASM build, prefix the command with an environment
assignment such as `SUBLEQ_MAX_MEMORY_CELLS=400000 bash .github/workflows/test-scripts/build-wasm.sh release`. CMake
caches that selection in the build directory; pass the default value explicitly to restore it.

The showcase Web host reads the actual WASM limit getters when loading an image. Node directly tests the WASM machine;
Playwright tests only the game page. It starts Vite development and Vite's Node preview server with `--base /dist/` for
the two browser entries. `npm run build` regenerates `showcase/dist/` with the game page, its JS/CSS bundle and favicon,
the compiled Breakout image, and the Release VM JS/WASM. Debug VM, other example images and verification fixtures stay
outside the shipping `dist`. Open `showcase/dist/index.html` for a built preview; `showcase/index.html` is a Vite source
entry and is not a standalone build product.

## GitHub workflows

The [CI workflow](.github/workflows/ci.yml) builds and runs Native tests, direct Node WASM tests and focused Ubuntu
26.04 Docker sanitizer checks with GCC 15 (`g++-15`). It does not run browser tests.
The [publish workflow](.github/workflows/publish.yml) builds the compiler and both WASM Runner variants, generates
the example images, runs Node machine tests, then builds and tests only the Breakout page at the Vite and nested `dist`
entries. After those checks pass, it uploads the small shipping `dist` as an artifact and publishes its contents to the
orphan `showcase` branch. All supporting scripts, including the sanitizer Dockerfile, live
under [test-scripts](.github/workflows/test-scripts/).

The sanitizer image contains [run-sanitizers.sh](.github/workflows/test-scripts/run-sanitizers.sh) as its entry
point. CI and local runs use the same two commands; the repository is mounted read-only and CMake writes under `/tmp`
inside the container. The root `.dockerignore` limits the build context to that script.

```sh
docker build --file .github/workflows/test-scripts/sanitizers.Dockerfile --tag facio-sanitizers .
docker run --rm --mount "type=bind,src=$PWD,dst=/workspace,readonly" facio-sanitizers
```

If `.deps/` already contains the pinned sources and `.deps/linux/cpm` contains the Cucumber cache, an offline local run
can mount that cache at the script's dependency directory:

```sh
docker run --rm --mount "type=bind,src=$PWD,dst=/workspace,readonly" \
  --mount "type=bind,src=$PWD/.deps/linux,dst=/tmp/facio-deps" facio-sanitizers
```

Both workflows run for a newly created branch and manual dispatch. Pushes use path filters: CI follows compiler,
Runtime, machine contract, examples, tests and test scripts; publish follows compiler, Runtime, machine contract,
examples, showcase and test scripts. The generated `showcase` branch is excluded from both triggers. This workflow
publishes a branch; public Pages hosting requires separate repository configuration.

[Test ownership](tests/README.md) maps examples to their Gherkin features and Native targets.
