# Example and test ownership

Every runnable source under `examples/` has a Gherkin entry that starts from a `facioc`-generated JSON Program Image and
checks the Native SUBLEQ runner. CMake declares each source as a dependency of its generated image; BDD executables load
that image through the runtime JSON adapter. The Gherkin feature carries fixed expected values and event order.

| FacIO example                                                                                                                                                                                      | Gherkin contract                                                                                                                                                         | Native CTest           |
|----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------|--------------------------------------------------------------------------------------------------------------------------------------------------------------------------|------------------------|
| [`breakout/breakout.facio`](../examples/breakout/breakout.facio)                                                                                                                                   | [`breakout.feature`](bdd/breakout/breakout.feature)                                                                                                             | `breakout-bdd`         |
| [`counter/minimal.facio`](../examples/counter/minimal.facio), [`host_binding.facio`](../examples/counter/host_binding.facio), [`trap_diagnostic.facio`](../examples/counter/trap_diagnostic.facio) | [`examples.feature`](bdd/counter/examples.feature)                                                                                                              | `counter-examples-bdd` |
| [`counter/input_versions.facio`](../examples/counter/input_versions.facio)                                                                                                                         | [`input_versions.feature`](bdd/counter/input_versions.feature)                                                                                                  | `input-versions-bdd`   |
| [`grammar/aggregate_copy.facio`](../examples/grammar/aggregate_copy.facio)                                                                                                                         | [`aggregate.feature`](bdd/aggregate/aggregate.feature)                                                                                                          | `aggregate-bdd`        |
| [`grammar/consteval_sqrt_table.facio`](../examples/grammar/consteval_sqrt_table.facio)                                                                                                             | [`sqrt_table.feature`](bdd/consteval/sqrt_table.feature)                                                                                                        | `sqrt-table-bdd`       |
| [`grammar/constrained_consteval_function.facio`](../examples/grammar/constrained_consteval_function.facio)                                                                                       | [`template_function.feature`](bdd/template_function/template_function.feature)                                                                                  | `template-function-bdd` |
| [`grammar/aggregate_template.facio`](../examples/grammar/aggregate_template.facio)                                                                                                               | [`template_function.feature`](bdd/template_function/template_function.feature)                                                                                  | `template-function-bdd` |
| [`grammar/math_review.facio`](../examples/grammar/math_review.facio), [`breakout_sketch.facio`](../examples/grammar/breakout_sketch.facio)                                                         | [`grammar.feature`](bdd/grammar/grammar.feature)                                                                                                                | `grammar-examples-bdd` |
| [`matrix/u128.facio`](../examples/matrix/u128.facio)                                                                                                                                               | [`u128.feature`](bdd/matrix/u128.feature), including 57 independent Python BigInt vectors over the same JSON image                                              | `u128-bdd`             |
| [`matrix/matrix2.facio`](../examples/matrix/matrix2.facio)                                                                                                                                         | [`matrix2.feature`](bdd/matrix/matrix2.feature), including 12 independent BigInt matrix products                                                                | `matrix2-bdd`          |
| [`matrix/fib_power.facio`](../examples/matrix/fib_power.facio)                                                                                                                                     | [`fib_power.feature`](bdd/matrix/fib_power.feature), including two-field products, iterative BigInt, general Matrix2 cross-checks and single-instruction resume | `fib-power-bdd`        |

The Fib128 companion sources reside under `tests/bdd/fib128/` and are driven by [
`fibonacci128.feature`](bdd/fib128/fibonacci128.feature). They are test fixtures, separate from the completed
Matrix2/FibPower examples under `examples/matrix/`.

## Native BigInt Oracle process boundary

The U128, Matrix2 and FibPower BDD drivers share [`oracle_process.hpp`](bdd/matrix/oracle_process.hpp). Each Python
script calculates its complete independent expected-vector set in one process and writes one temporary row file. The
Native BDD loads the compiler-produced image once, then resets and submits each request through that Machine; it
compares every complete published frame and removes the row file on all exits. No per-case Program Image rewrite or
Native VM process launch is needed. The shared adapter uses
JH-Toolkit's [
`jh::sync::ipc::process_launcher`](https://github.com/JeongHan-Bae/JH-Toolkit/blob/1.4.1-dev/include/jh/synchronous/ipc/process_launcher.h)
with a compile-time Python executable name. The helper starts Python, immediately waits, and states the BDD rule as
`outcome && outcome.value() == 0`: the Oracle must exit normally with code zero. Launch failure, abnormal termination
and a normal nonzero exit have distinct messages. The Toolkit owns platform-specific process handling; BDD owns the pass
condition. CTest runs those drivers from the interpreter's directory because the launcher resolves its executable
relative to the current directory. CMake passes the Oracle script and temporary row path as separate absolute
`start(args)` elements. The row filenames contain spaces to verify argument boundaries. This working-directory choice
is a path-binding cost of the Toolkit API, configured once in CMake.

The red test launches a Python fixture that exits normally with code `1`; the associated Gherkin scenario fails and
reports `Python BigInt Oracle exit code 1`.
`oracle-exit-red` passes only when both the BDD failure and that exit-code text are observed.

The [Matrix2/FibPower Node WASM test](wasm-node/cross-runtime.test.mjs) loads the exact compiler-produced JSON
copied by `.github/workflows/test-scripts/build-sample.sh`. A Native snapshot executable and the Release WASM Runner use
identical complete host inputs. It compares all published words, event order, HALT status, PC, split 64-bit cycle count
and every Guest Memory Cell for general multiplication, specialized multiplication, specialized square and `n=187` fast
power. No browser page is involved. Playwright is reserved for the Breakout game interface.

Tiny-test remains responsible for scanner, parser, AST/IR, lowering, code generation, compiler diagnostics and isolated
machine semantics. The [Breakout feature](bdd/breakout/breakout.feature) now drives the unattended default game
through the independent physics oracle, comparing every published Frame until terminal HALT. The remaining
`tests/tdd/composed/breakout_native.cpp` focuses on local physics, collision, state and budget probes over machine
snapshots. `tests/tdd/composed/consteval_machine.cpp` and `l8_budget.cpp` retain small inline sources to probe
compiler-stage and machine-state invariants. Their example-sized table and input-version scenarios have moved to BDD.

To reproduce the example BDD checks after a Native configure:

```sh
cmake --build build-native --target subleq-breakout-bdd subleq-counter-examples-bdd subleq-input-versions-bdd subleq-aggregate-bdd subleq-sqrt-table-bdd subleq-grammar-examples-bdd facio-u128-bdd facio-matrix2-bdd facio-fib-power-bdd -j4
ctest --test-dir build-native -R '^(breakout-bdd|counter-examples-bdd|input-versions-bdd|aggregate-bdd|sqrt-table-bdd|grammar-examples-bdd|u128-bdd|matrix2-bdd|fib-power-bdd)$' --output-on-failure
```
