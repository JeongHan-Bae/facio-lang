# Test ownership

Synthetic FacIO programs live in `tests/fixtures/`. Runtime BDD scenarios load images built by `facioc` from those
fixtures or from the shipped examples; template diagnostic scenarios check the compiler's source result directly.
TDD unit cases exercise one stage or verifier, while composed cases cross stage or target boundaries. Node tests own
direct WASM behavior; Showcase Playwright tests own browser interaction.

| Fixture or example | Gherkin contract | Native CTest |
| --- | --- | --- |
| [Hello World](../examples/hello_world/hello_world.facio) | [Fixed output](bdd/hello_world/hello_world.feature) | `hello-world-bdd` |
| `tests/fixtures/host_io/host_binding.facio` | [Host input](bdd/host_io/host_binding.feature) | `host-binding-bdd` |
| `tests/fixtures/fault_diagnostics/trap_diagnostic.facio` | [Trap origin](bdd/fault_diagnostics/trap_diagnostic.feature) | `trap-diagnostic-bdd` |
| `tests/fixtures/host_io/input_versions.facio` | [Input versions](bdd/host_io/input_versions.feature) | `input-versions-bdd` |
| `tests/fixtures/aggregates/aggregate_copy.facio` | [Aggregate copy](bdd/aggregate/aggregate.feature) | `aggregate-bdd` |
| `tests/fixtures/consteval/consteval_sqrt_table.facio` | [Consteval table](bdd/consteval/sqrt_table.feature) | `sqrt-table-bdd` |
| `tests/fixtures/templates/constrained_consteval_function.facio`, `aggregate_template.facio` | [Constrained templates](bdd/template_function/template_function.feature) | `template-function-bdd` |
| `tests/bdd/template_procedure/two_instances.facio` | [Procedure templates](bdd/template_procedure/template_procedure.feature) | `template-procedure-bdd` |
| `tests/fixtures/aggregates/aggregate_motion.facio` | [Aggregate motion](bdd/aggregate_motion/aggregate_motion.feature) | `aggregate-motion-bdd` |
| `tests/fixtures/host_io/breakout_sketch.facio` | [Structured frames](bdd/breakout_sketch/breakout_sketch.feature) | `breakout-sketch-bdd` |
| [Breakout](../examples/breakout/breakout.facio) | [Breakout](bdd/breakout/breakout.feature) | `breakout-bdd` |
| [U128](../examples/matrix/u128.facio) | [U128](bdd/matrix/u128.feature) | `u128-bdd` |
| [Matrix2](../examples/matrix/matrix2.facio) | [Matrix2](bdd/matrix/matrix2.feature) | `matrix2-bdd` |
| [FibPower](../examples/matrix/fib_power.facio) | [FibPower](bdd/matrix/fib_power.feature) | `fib-power-bdd` |
| `tests/bdd/fib128/fib128.facio`, `add128.facio` | [Fibonacci](bdd/fib128/fibonacci128.feature), [addition](bdd/fib128/addition128.feature) | `fib128-native-bdd` |

The Fib128 sources are test fixtures under `tests/bdd/fib128/`; the Matrix2/FibPower programs under
`examples/matrix/` are executable examples.
The Hello World BDD compiles the shipped example. The separate
`tests/fixtures/control_flow/minimal.facio` fixes instruction positions for the Native CLI trace check.

## Native BigInt Oracle process boundary

The U128, Matrix2 and FibPower BDD drivers share [`oracle_process.hpp`](bdd/matrix/oracle_process.hpp). Each Python
script calculates its complete independent expected-vector set in one process and writes one temporary row file. The
Native BDD loads the compiler-produced image once, then resets and submits each request through that Machine; it
compares every complete published frame and removes the row file on all exits. The shared adapter uses
JH-Toolkit's [
`jh::sync::ipc::process_launcher`](https://github.com/JeongHan-Bae/JH-Toolkit/blob/1.4.1-dev/include/jh/synchronous/ipc/process_launcher.h)
with a compile-time Python executable name. The helper starts Python, immediately waits, and states the BDD rule as
`outcome && outcome.value() == 0`: the Oracle must exit normally with code zero. Launch failure, abnormal termination
and a normal nonzero exit have distinct messages. The Toolkit owns platform-specific process handling; BDD owns the pass
condition. CTest runs those drivers from the interpreter's directory because the launcher resolves its executable
relative to the current directory. CMake passes the Oracle script and temporary row path as separate absolute
`start(args)` elements. The row filenames contain spaces to verify argument boundaries.

The red test launches a Python fixture that exits normally with code `1`; the associated Gherkin scenario fails and
reports `Python BigInt Oracle exit code 1`.
`oracle-exit-red` passes only when both the BDD failure and that exit-code text are observed.

The [Matrix2/FibPower Node WASM test](wasm-node/cross-runtime.test.mjs) loads the exact compiler-produced JSON
copied by `.github/workflows/test-scripts/build-sample.sh`. A Native snapshot executable and the Release WASM Runner use
identical complete host inputs. It compares all published words, event order, HALT status, PC, split 64-bit cycle count
and every Guest Memory Cell for general multiplication, specialized multiplication, specialized square and `n=187` fast
power. No browser page is involved. Playwright is reserved for the Breakout game interface.

Tiny-test checks scanner, parser, AST/IR, lowering, code generation, compiler diagnostics and isolated
machine semantics. The [Breakout feature](bdd/breakout/breakout.feature) drives the unattended default game
through the independent physics oracle, comparing every published Frame until terminal HALT. The remaining
`tests/tdd/composed/breakout_native.cpp` focuses on local physics, collision, state and budget probes over machine
snapshots. `tests/tdd/composed/consteval_machine.cpp` and `event_budget.cpp` use small inline sources to probe
compiler-stage and machine-state invariants.

To reproduce the example BDD checks after a Native configure:

```sh
cmake --build build-native --target \
  subleq-breakout-bdd subleq-hello-world-bdd subleq-host-binding-bdd \
  subleq-trap-diagnostic-bdd subleq-input-versions-bdd \
  subleq-aggregate-bdd subleq-sqrt-table-bdd \
  subleq-aggregate-motion-bdd subleq-breakout-sketch-bdd \
  facio-u128-bdd facio-matrix2-bdd facio-fib-power-bdd -j4
ctest --test-dir build-native -R \
  '^(breakout-bdd|(hello-world|host-binding|trap-diagnostic)-bdd|input-versions-bdd|aggregate-bdd|sqrt-table-bdd|aggregate-motion-bdd|breakout-sketch-bdd|u128-bdd|matrix2-bdd|fib-power-bdd)$' \
  --output-on-failure
```
