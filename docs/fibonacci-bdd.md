# Fibonacci-128 machine BDD

Two FacIO sources exercise the compiler and SUBLEQ VM: [`fib128.facio`](../tests/bdd/fib128/fib128.facio) computes
Fibonacci modulo 2^128, and [`add128.facio`](../tests/bdd/fib128/add128.facio) tests the same four-word addition
independently. `facioc` compiles both to real Program Images. Native and WASM execute identical image bytes.

## One source of expected values

[`fibonacci128.feature`](../tests/bdd/fib128/fibonacci128.feature) is the only checked-in table of expected numbers. Its
Gherkin DataTables specify all 187 exact values F0–F186, five wrapped values at n=187, 188, 200, 256 and 1000, two
negative-input cases, and ten four-word addition vectors. Each output word is a signed Int32 bit pattern in
low-word-first order. Native JH-Simple-Cucumber steps and the
direct [Node WASM test](../tests/wasm-node/fib128.test.mjs) read that feature. Tests do not maintain a second
expected-value JSON file.

Build targets compile each source once, storing the Program Image and its SHA-256 under
`build-native/tests/bdd/fib128/`. JSON supplies the **machine program being executed**, not an independent expected
answer. Node tests read the build artifact directly; the browser showcase does not carry Fibonacci fixtures.

## Coverage

- Native Gherkin runs 203 scenarios for fixed values, negative-input traps, addition and operand exchange, Reset,
  self-modified instruction recovery, zero budget, pending input versions and repeated terminal calls.
- n=2, 48, 140 and 187 run with one large budget, single-instruction slices, fixed seven-instruction slices and
  fixed-seed random slices. Publication and HALT order must agree.
- Node WASM replays all fixed vectors and compares Native/WASM snapshots for n=2, 187 and -1 at entry, seven-instruction
  cut, pending input, `present`, HALT or trap. It directly compares full guest memory, PC, cycles, input versions,
  status, error, frame and source diagnostic. The n=187 case submits a newer input in the middle of computation.
- The `arithmetic-machine-review` tiny-test runs compiled SUBLEQ for signed Int32 addition, subtraction, multiplication,
  division, remainder, comparison, constant multiplication on either side, multiplication by zero without dropping an
  array-bounds trap, and division by zero without dropping its trap. `machine-arithmetic` adds fixed-seed random cases.

The arithmetic review separately checks all 49 ordered pairs from seven boundary values with each of six comparison
operators: 294 real-machine comparisons. It also checks division and remainder involving `INT32_MIN` and 1, 2,
`INT32_MIN`, plus ±1 divided by `INT32_MIN`. Each operator source is compiled once and receives inputs case by case.

Full Native/WASM state comparison applies to the three selected inputs and common checkpoints. Every one of the 192
fixed Fibonacci values is checked against the feature independently on both platforms.

## Reproduction

```sh
cmake --preset native -DFETCHCONTENT_FULLY_DISCONNECTED=ON
cmake --build build-native -j4
ctest --test-dir build-native -R 'fib128|arithmetic-machine-review|machine-arithmetic' --output-on-failure
bash .github/workflows/test-scripts/build-wasm.sh release
node --test tests/wasm-node/fib128.test.mjs
```

Fibonacci-128 is an independent arithmetic baseline; the separate [Breakout contract](breakout.md) records the playable
Web program and its own verification limits.
