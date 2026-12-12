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
inside it is tracked. The `language-only` preset fetches JH-Toolkit and builds only the language core and its tests.
Compiler Flex/Bison are common front-end tools. The SUBLEQ compiler backend alone acquires nlohmann_json for its JSON
writer; a Native Runtime build acquires it independently for image loading. A GNU89-only compiler build does not
configure nlohmann_json. A populated cache can be used with `-DFETCHCONTENT_FULLY_DISCONNECTED=ON`; a fresh configuration needs network
access to acquire the CMake-managed sources.

Toolchains and test browsers are separate from these libraries. CMake **finds but does not install** Flex, Bison and the
Python interpreter used by Native BDD. Node.js/npm must be installed before `npm ci`.
`.github/workflows/test-scripts/build-wasm.sh` expects Emscripten **7.0.1** already installed at `.deps/emsdk` and
checks that version; it does not download the SDK. `.github/workflows/test-scripts/test-web-e2e.sh` points Playwright to
`.deps/playwright-browsers` but does not install Chromium. After `npm ci`, acquire the matching browser with
`PLAYWRIGHT_BROWSERS_PATH="$PWD/.deps/playwright-browsers" showcase/node_modules/.bin/playwright install chromium`
before running browser tests. These setup steps are not a single CMake dependency pull.

## Native products

`FACIO_COMPILER_BACKENDS` is a CMake list. By default it is `subleq;gnu89`; an explicitly empty list, duplicate name,
or unknown name fails configuration. To build a single CLI target backend:

```sh
cmake -S . -B build-gnu89-only -G Ninja -DCMAKE_BUILD_TYPE=Release -DSUBLEQ_BUILD_RUNTIME=OFF -DFACIO_COMPILER_BACKENDS=gnu89
cmake --build build-gnu89-only --target facioc

cmake -S . -B build-subleq-only -G Ninja -DCMAKE_BUILD_TYPE=Release -DSUBLEQ_BUILD_RUNTIME=OFF -DFACIO_COMPILER_BACKENDS=subleq
cmake --build build-subleq-only --target facioc
```

Only selected backend directories, writers, and adapters are configured. `FACIO_BUILD_CLI=OFF` keeps the language core
and its tests without a backend or CLI, as in the `language-only` preset. The CLI accepts only targets included in its
build; an unbuilt target is reported as unsupported.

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

./build-compiler/compiler/facioc --target subleq examples/hello_world/hello_world.facio -o build-compiler/hello_world.subleq.json
./build-runtime/runtime/subleq-vm build-compiler/hello_world.subleq.json

./build-compiler/compiler/facioc --target gnu89 tests/fixtures/scope_trace.facio -o build-compiler/compiler/gnu89-scope-trace.c
cc -std=gnu89 -pedantic-errors -Wall -Wextra -Werror -O0 -c build-compiler/compiler/gnu89-scope-trace.c -o build-compiler/scope-trace.o
cc -std=gnu89 -pedantic-errors -Wall -Wextra -Werror -O0 -Ibuild-compiler/compiler tests/fixtures/gnu89_scope_trace_host.c build-compiler/scope-trace.o -o build-compiler/scope-trace-host
./build-compiler/scope-trace-host
```

The Hello World example publishes `reply = 42`, then halts. The Native CLI prints `FRAME_READY`,
`OUTPUT reply=[42]`, then `HALTED`. Use
`subleq-vm --trace <program.subleq.json>` to add PC and Guest Cycle Count to each status and show intermediate budget
returns. Errors and source-located language traps remain visible in both modes. The WASM Runner writes no status
lines; [Node machine tests](tests/wasm-node/) inspect its state directly, including the independently
authored [VM fixture](tests/fixtures/runtime/independent-image.json). The browser page presents Breakout state and controls.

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

The Release preset exports `build-native-release/compile_commands.json` so the effective flags for the compiler CLI,
compiler libraries, VM, and BDD executables that compile the header-only Machine can be checked. It uses an isolated
`.deps/native-release` build directory. `FACIO_NATIVE_RELEASE_OPTIMIZATION=ON` applies one native Release policy to
JH-Toolkit and FacIO targets: CMake Release supplies `-O3`, and the project adds `-ftree-vectorize`, `-funroll-loops`
and `-fno-omit-frame-pointer`, with
`-march=native` when supported. JH-Toolkit's own option injection is disabled to avoid a second set of flags. The `native`
preset remains the Debug build.

Flex/Bison generate scanner and parser files only in the build tree. The separate `facio_language` target contains
Scanner, Parser, Semantic AST, High IR and Mid IR language work and can be built without the SUBLEQ backend. Public
`compile()` returns Mid IR. The `facioc` entry requires an explicit selected target. Each backend's `pipeline.hpp`
collects its generator and a `Writer` alias. The SUBLEQ pipeline uses a JSON ArtifactWriter; the GNU89 pipeline writes
a standalone C translation unit. The C artifact provides six host API functions and supports a
`FACIO_DECLARATIONS_ONLY` include in a separate host translation unit. Missing or unknown targets are
rejected. The Language-only preset builds the real-source target-Port and ostream-writer tests without linking
machine-spec, the SUBLEQ backend or JSON. These boundaries are described in the [architecture](docs/architecture.md). The VM
owns bounded execution, input versions, immutable published frames, reset, halt and structured language traps through
its three Runtime Ports.

The `mid-projection-composed`, `mid-dead-stores-composed`, `mid-reachability-unit` and `mid-transparent-scopes-composed` tests inspect the exported language Mid IR
without a target backend. Runtime reachability and typed-graph pruning run after `into` expansion and before the
language core exports Mid IR; the backend does not decide whether a procedure body is executable.
`mid-optimization-differential` compares the final Mid IR under single-step and large instruction budgets. The
`gnu89-breakout-projection-replay` test emits one public Mid IR and GNU89 artifact, builds that C under O0 and O3,
and compares complete published frames across the C compiler settings and execution budgets. Reproduce these
focused checks with:

```sh
cmake --build build-compiler --target facio-mid-projection-composed facio-mid-dead-stores-composed facio-mid-reachability-unit facio-mid-optimization-differential facio-breakout-o0-host facio-breakout-o3-host
ctest --test-dir build-compiler --output-on-failure -R '^(mid-projection-composed|mid-dead-stores-composed|mid-reachability-unit|mid-optimization-differential|gnu89-breakout-projection-replay)$'
```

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
