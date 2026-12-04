# Productization and robustness

## Delivered scope

The current local package provides the FacIO compiler `facioc`, the independent Native/WASM `subleq-vm`, the
TypeScript/React **FacIO Breakout Showcase** browser example, and compiler-produced matrix/Fibonacci examples. Every
runnable source in `examples/` has a Gherkin path from `.facio` through a generated JSON Program Image to Native VM
output; [test ownership](testing.md) lists each path. The matrix package includes four-word U128 arithmetic, ordered
general Matrix2 multiplication, two-field FibPower multiplication and square, and iterative binary Fibonacci power. Its
language and mathematical contract is in [Matrix2 and Fibonacci acceptance](matrix-fibonacci.md).

The source, examples, and validation commands are available in this repository. Measurements are kept in
the [repository benchmark ledger](benchmark.md) and [example benchmark ledger](../examples/docs/benchmark.md).

## Reproducible acceptance

1. Configure and build the Native products with `cmake --preset native` and `cmake --build build-native -j4`.
2. Run `ctest --test-dir build-native --output-on-failure -j4`. The selected example BDD and related tiny-tests cover
   the compiler-produced images, independent BigInt and physics oracles, input versions, traps, Reset, aliases,
   whole-value publication and budget resume.
3. Build Release and Debug WASM with `bash .github/workflows/test-scripts/build-wasm.sh release` and
   `bash .github/workflows/test-scripts/build-wasm.sh debug`, then run
   `bash .github/workflows/test-scripts/build-sample.sh` and `node --test tests/wasm-node/*.test.mjs`. Node compares
   complete frames, memory, PC, cycles, events and HALT status from the same compiler images on Native and WASM.
4. Run `npm --prefix showcase run build` and `bash .github/workflows/test-scripts/test-web-e2e.sh --reporter=line`.
   Playwright exercises only the Breakout game page at Vite and nested `dist/index.html` entries.

These commands validate the current source. Gherkin features contain fixed expected values; independent Python BigInt
derives additional results without a stored expected-value JSON file. The BDD process adapter uses JH-Toolkit
`process_launcher`, treats only normal Oracle exit code zero as success, and has a red test for exit code one plus a
build-path-with-spaces green test.

## Product behavior and failure boundaries

- `facioc` reports source-located syntax, type, cycle and compilation errors without emitting a success image. The named
  `Matrix2` and `FibPower` types cannot be assigned or passed to each other directly. Public FibPower literals remain
  permitted under the approved language contract; the delivered Fibonacci source maintains its Q-power invariant by
  construction.
- `subleq-vm` accepts versioned images independently of the compiler. Expected failures use explicit error codes;
  runtime status and errors are separate. Language traps retain their source origin. Execution budgets suspend and
  resume the same machine state, and Reset restores the original image.
- The Native CLI prints publication and terminal events by default. `--trace` additionally shows PC, Guest Cycle Count
  and intermediate budget returns. Error and trap diagnostics remain visible in both modes. WASM emits no CLI text; Node
  tests inspect its machine state directly. The showcase page exposes only the game.
- The Web Host reads actual WASM machine limits, validates complete structured input versions and renders only published
  frames. The Breakout game logic remains in FacIO; React handles input, scheduling and Canvas drawing. Local full-game
  Gherkin compares every default published frame with an independent physics oracle through terminal HALT.

## Further productization and robustness work

The matrix/Fibonacci validation package is complete. The broader Breakout product still lacks a normal-input winning
replay from the shipped initial state; terminal WIN behavior is covered from a prepared state. Host callback budget
boundary cases and a final independent audit of the Consteval acceptance clauses remain separate follow-up gates. A
future general sealed-type design could prevent arbitrary user sources from constructing values named `FibPower`; the
current language permits public struct literals.

For a release, run the full gates above in the target environment, record the exact compiler and Emscripten versions,
and recheck generated assets. Release notes should link the two benchmark ledgers instead of copying measurements into
product or language contracts.
