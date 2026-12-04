# facIO

*Better than Strings.*

> *Better than Strings.* is a nod to *Better Than Wolves* (BTW), the iconic Minecraft mod, in tribute to its spirit of
> independent design.

*Facta non verba.*

From the Latin *facio* — “I do, I make.” Styled as **facIO**, the name joins action with I/O: computation over
structured values and communication through explicit input and output. In prose, the language is **FacIO**.

Not strings, but structures. Not textual representations, but typed values. Not implicit conventions, but explicit
semantics.

**Static Resources. Structured I/O. Target-independent Computation.**

FacIO is a statically typed, statically allocated programming language built around structured data, deterministic
computation, and explicit resource boundaries. No strings. No pointers. No recursion. No runtime heap. Compute with
values. Communicate with structure.

Fixed-size aggregates, whole-value semantics, nonrecursive procedures, and compile-time computation make storage
analyzable. Data-dependent loops and external waits can still run indefinitely.

FacIO's semantics do not depend on an instruction set. Its currently implemented compiler target is SUBLEQ: `facioc`
produces a Program Image, and the independent `subleq-vm` runs conforming images natively or through WebAssembly. Other
producers may target the same VM; another FacIO backend would need its own implementation. Breakout demonstrates the
current complete toolchain, not the language's application scope.

The intended public repository name is `facio-lang`. The local checkout may retain its development directory name until
publication.

The compiler and VM are separate products. Their shared SUBLEQ boundary is the
versioned [Program Image and host ABI](docs/machine-abi.md). **FacIO Breakout Showcase** is a complete browser example
compiled from `examples/breakout/breakout.facio`.

## Build and run

Requirements: CMake 3.21+, Ninja, a C++20 compiler, Flex, Bison and Git. CMake fetches pinned JH-Toolkit and
nlohmann_json sources on the first configuration.

```sh
cmake --preset compiler-only
cmake --build --preset compiler-only
cmake --preset runtime-only
cmake --build --preset runtime-only

./build-compiler/compiler/facioc --target subleq examples/counter/host_binding.facio -o build-compiler/host-binding.subleq.json
./build-runtime/runtime/subleq-vm build-compiler/host-binding.subleq.json
```

With the initial `direction=0`, the VM publishes `OUTPUT answer=[41]` and then halts. To install the products
separately:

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

The showcase needs Node.js, npm and Emscripten 7.0.1. The project build script uses the SDK in `.deps/emsdk` and writes
`subleq-vm.js` and `subleq-vm.wasm` to the showcase assets directory.

```sh
./.github/workflows/test-scripts/build-wasm.sh release
./.github/workflows/test-scripts/build-sample.sh
npm ci --prefix showcase
npm --prefix showcase run build
npm --prefix showcase run dev
```

Open `http://127.0.0.1:5173/` for the Vite development page. A built preview should open `showcase/dist/index.html`,
including when served from a nested path; the source `showcase/index.html` is not a standalone build. The page reports
when the VM is loading the image and when it is ready to play. Use **← / →** or the mouse's left/right buttons to move,
**Space** to start or pause, and **Enter** to Reset; the four on-screen keycaps are clickable too. The FacIO program
owns physics, score and terminal state; React draws the published game frame.

## Documentation

- [Language design and rationale](docs/language-design.md)
- [FacIO syntax and semantics](docs/language-spec.md)
- [Compiler architecture](docs/architecture.md)
- [Program Image and VM host ABI](docs/machine-abi.md)
- [Build and test guide](docs/build.md)
- [Consteval acceptance](docs/consteval-acceptance.md)
- [Breakout contract and evidence](docs/breakout.md)
- [Fibonacci BDD](docs/fibonacci-bdd.md)
- [Matrix2 and FibPower acceptance](docs/matrix-fibonacci.md)
- [Productization and robustness](docs/productization-and-robustness.md)
- [WASM Runner](docs/wasm-runner.md)
- [Benchmark evidence](docs/benchmark.md)
- [Example benchmark ledger](examples/docs/benchmark.md)
- [Commit message format](CONTRIBUTING.md)
- [MIT License](LICENSE)

The test suite covers compiled Breakout transitions, Matrix2/FibPower arithmetic, Native/WASM state comparisons and
browser behavior. A winning replay from the default start, host budget boundary cases and a final independent Consteval
clause audit remain separate follow-up work. The ignored `tmp/` directory is reserved for local scratch material and is
not part of the delivered contracts.
