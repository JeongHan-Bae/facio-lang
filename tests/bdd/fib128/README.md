# Fibonacci-128 machine BDD

Two FacIO sources exercise the compiler and SUBLEQ VM: [`fib128.facio`](fib128.facio) computes
Fibonacci modulo 2^128, and [`add128.facio`](add128.facio) tests the same four-word addition
independently. `facioc` compiles both to real Program Images. Native and WASM execute identical image bytes.

## Feature-owned expected values

[`fibonacci128.feature`](fibonacci128.feature) contains the Fibonacci results: all 187 exact values F0–F186,
five wrapped values at n=187, 188, 200, 256 and 1000, and two negative-input cases.
[`addition128.feature`](addition128.feature) owns the ten directed four-word addition vectors.
Each output word is a signed Int32 bit pattern in low-word-first order. Native JH-Simple-Cucumber runs both features;
the direct [Node WASM test](../../wasm-node/fib128.test.mjs) reads the Fibonacci feature. Tests maintain no separate
expected-value JSON file.

Build targets compile each source once, storing the Program Image and its SHA-256 under
`build-native/tests/bdd/fib128/`. JSON supplies the **machine program being executed**, not an independent expected
answer. Node tests read the build artifact directly; the browser showcase does not carry Fibonacci fixtures.

## Coverage

- Native Gherkin runs 202 Fibonacci scenarios and one addition scenario for fixed values, negative-input traps,
  addition and operand exchange, Reset,
  self-modified instruction recovery, zero budget, pending input versions and repeated terminal calls.
- n=2, 48, 140 and 187 run with one large budget, single-instruction slices, fixed seven-instruction slices and
  fixed-seed random slices. Publication and HALT order must agree.
- Node WASM replays all fixed vectors and compares Native/WASM snapshots for n=2, 187 and -1 at entry, seven-instruction
  cut, pending input, `present`, HALT or trap. It directly compares full guest memory, PC, cycles, input versions,
  status, error, frame and source diagnostic. The n=187 case submits a newer input in the middle of computation.
- The `machine-arithmetic-model` tiny-test runs compiled SUBLEQ for signed Int32 addition, subtraction, multiplication,
  division, remainder, comparison, constant multiplication on either side, multiplication by zero without dropping an
  array-bounds trap, and division by zero without dropping its trap. `machine-arithmetic` adds fixed-seed random cases.

The machine arithmetic suite separately checks all 49 ordered pairs from seven boundary values with each of six comparison
operators: 294 real-machine comparisons. It also checks division and remainder involving `INT32_MIN` and 1, 2,
`INT32_MIN`, plus ±1 divided by `INT32_MIN`. Each operator source is compiled once and receives inputs case by case.

Full Native/WASM state comparison applies to the three selected inputs and common checkpoints. Every one of the 192
fixed Fibonacci values is checked against the feature independently on both platforms.

## Reproduction

```sh
cmake --preset native -DFETCHCONTENT_FULLY_DISCONNECTED=ON
cmake --build build-native -j4
ctest --test-dir build-native -R 'fib128|machine-arithmetic-model|machine-arithmetic' --output-on-failure
bash .github/workflows/test-scripts/build-wasm.sh release
node --test tests/wasm-node/fib128.test.mjs
```
