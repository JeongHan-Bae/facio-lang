<div align="center">
  <h1>facIO</h1>
  <p align="center"><small><em>From Latin facio — “I do, I make.”<br />
  The IO marks explicit input and output.</em></small></p>
  <h2>Better than Strings.</h2>
  <blockquote>
    <p align="center">Our slogan nods to <em>Better Than Wolves</em> (BTW), the Minecraft mod.<br />
    FacIO uses typed structures for state and I/O instead of making text the default data format.</p>
  </blockquote>
  <h2>Facta non verba.</h2>
  <blockquote>
    <p align="center">The Latin motto means “deeds, not words.”<br />
    Host requests advance FacIO's structured state, turning declared values into computation.</p>
  </blockquote>
  <h2>Static Resources. Structured I/O. Target-independent Computation.</h2>
  <blockquote>
    <p align="center">Declared storage gives each program a known state layout.<br />
    Typed input and output carry complete values, and the same computation can be recompiled for conforming targets.</p>
  </blockquote>
</div>

FacIO is a statically typed, statically allocated language for state machines embedded alongside a host written in another language or assembly.
The host provides storage and I/O, advances execution and owns the lifecycle.

`facioc` currently supports SUBLEQ and GNU89.
The SUBLEQ backend writes a versioned [Program Image](machine-spec/README.md); GNU89 writes C source for a host-managed state machine.
The independent `subleq-vm` runs conforming images on Native and WebAssembly.
**FacIO Breakout Showcase** is the browser example compiled from [`breakout.facio`](examples/breakout/breakout.facio).

FacIO is under active development; source compatibility is not guaranteed across revisions.
The [roadmap](ROADMAP.md) records completed capabilities and plans for an LLVM IR backend, a static analyzer and further compiler optimizations.

## Build and run

Requirements: CMake 3.21+, Ninja, a C++20 compiler, Flex, Bison and Git.
CMake fetches pinned JH-Toolkit and nlohmann_json sources on the first configuration.

```sh
cmake --preset compiler-only
cmake --build --preset compiler-only
cmake --preset runtime-only
cmake --build --preset runtime-only

./build-compiler/compiler/facioc --target subleq examples/hello_world/hello_world.facio -o build-compiler/hello_world.subleq.json
./build-runtime/runtime/subleq-vm build-compiler/hello_world.subleq.json
```

The VM publishes `reply = 42` and then halts.
To install the products separately:

```sh
cmake --install build-compiler --component facioc --prefix ./install-compiler
cmake --install build-runtime --component subleq-vm --prefix ./install-vm
```

The native development preset builds both products and their tests:

```sh
cmake --preset native
cmake --build --preset native
ctest --test-dir build-native --output-on-failure
```

## FacIO Breakout Showcase

The showcase needs Node.js, npm and Emscripten 7.0.1.
The project build script uses the SDK in `.deps/emsdk` and writes `subleq-vm.js` and `subleq-vm.wasm` to the showcase assets directory.

```sh
./.github/workflows/test-scripts/build-wasm.sh release
./.github/workflows/test-scripts/build-sample.sh
npm ci --prefix showcase
npm --prefix showcase run build
npm --prefix showcase run dev
```

Play the [FacIO Breakout Showcase](https://jeonghan-bae.github.io/facio-lang/).

## Documentation

- [Language design and rationale](docs/language-design.md)
- [FacIO syntax and semantics](docs/language-spec.md)
- [Language optimization contract](docs/optimization-contract.md)
- [Compiler architecture](docs/architecture.md)
- [Development roadmap](ROADMAP.md)
- [Program Image and VM host ABI](machine-spec/README.md)
- [Build and test guide](BUILD.md)
- [Hello World example](examples/hello_world/README.md)
- [Test ownership and verification](tests/README.md)
- [Consteval acceptance](tests/consteval-acceptance.md)
- [Breakout contract and evidence](examples/breakout/contract.md)
- [Fibonacci BDD](tests/bdd/fib128/README.md)
- [Matrix2 and FibPower acceptance](examples/matrix/README.md)
- [WASM Runner](runtime/README.md)
- [Benchmark evidence](tests/perf/README.md)
- [Example benchmark ledger](examples/docs/benchmark.md)
- [Commit message format](CONTRIBUTING.md)
- [MIT License](LICENSE)
