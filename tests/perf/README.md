# Benchmark evidence

All measured image sizes, Guest Cycle Counts, timings and memory-footprint observations for this repository belong here
or in the [example benchmark ledger](../../examples/docs/benchmark.md). Machine limits, build flags and semantic equality
checks are specified in their respective contract documents. Measurements below are observations from particular builds
and browser runs, not acceptance thresholds.

## Breakout image and Guest work

The real compiler produced these images at successive Breakout revisions. Initial image and declared memory sizes
happened to agree; the ABI does not require this.

| Program Image                                    | Initial image Cells | Declared memory Cells |
|--------------------------------------------------|--------------------:|----------------------:|
| Runtime binary square root                       |             253,552 |               253,552 |
| Lookup table only                                |             274,350 |               274,350 |
| Lookup and empty-row filter before Ready preview |             302,057 |               302,057 |
| Ready-preview image before public Mid IR optimization |        302,283 |               302,283 |
| Ready-preview image built from `6bd73bc`         |             126,905 |               126,905 |
| Fibonacci-128 baseline                           |               4,684 |                 4,684 |

The `6bd73bc` image has SHA-256 `f74eec123d33f2d91025309306fda2f9fef51c56a06cd2db1a512e0fdca4d330`.
At the default 393,216-Cell WASM CPU capacity, it leaves 266,311 Cells of headroom. The static
CPU array occupies 1,572,864 bytes (1.5 MiB). Observed linear-memory offsets for one build were 2,912 in Release and
70,720 in Debug; these offsets vary by build and instance. Earlier Debug stack-usage output reported static frames of
240 bytes for `Machine::load`, 224 bytes for Bridge `vm_load_full`, and 128 bytes for `Machine::run`. Those per-function
values do not establish whole-call-stack peak usage.

The [Breakout benchmark script](benchmark_breakout.py) checks 11 states against an independent 74-Cell
physics oracle before comparing Guest cycles. The shipped variant reduced the expensive corner and half-cleared cases
while slightly increasing some full-board cases. One vertical path after the rightmost two columns were cleared took
222,425 Guest instructions, above the earlier 200,000-instruction host callback cap. Raising the callback cap to 800,000
removed alternating publication in that observed state, and the user reported smoother ball movement in the CLion
preview. This is no worst-case proof for every reachable Tick.

## Debug and Release WASM timing

An earlier browser benchmark compared Debug and Release using the same compiled Breakout image from the initial frame
through LOSE at Tick 132. All 133 complete 74-Cell frames and every publication's Guest Cycle Count agreed; the final
count was 19,265,088. VM timing excluded module download, JSON parsing and page rendering. The browser-only machine
benchmark was retired when direct [Node WASM tests](../wasm-node/cross-runtime.test.mjs) took ownership of VM
comparison.

The 302,283-Cell Ready-preview image, run from the default initial frame through LOSE at Tick 132 with no preview inputs,
reached **19,272,173 Guest cycles**. Native and Release WASM snapshots agree at the selected events; direct
Debug/Release Node execution agrees on every published frame and Guest Cycle Count. Ready-preview publications
themselves have no wall-time measurement here.

| Observation                             |          Debug |        Release |
|-----------------------------------------|---------------:|---------------:|
| VM time for 133 publications            | 584.0–603.7 ms |   37.1–37.3 ms |
| Mean VM time for 132 game Ticks         |   4.40–4.55 ms | 0.281–0.282 ms |
| Mean visible interval after frame 30    | 16.16–16.17 ms | 16.16–16.17 ms |
| Longest visible interval after frame 30 |   25.7–26.4 ms |   31.0–31.4 ms |

Another Release run measured about 0.28 ms of VM work per Tick on the default 132-Tick LOSE path; a later browser run
measured about 0.32 ms. Visible frames after frame 30 averaged roughly 16 ms apart under the 60 Hz host scheduler.
Timings depend on the browser and machine. Automatic vectorization can improve Release execution without requiring an
SIMD instruction in every loop. The current direct comparison can be rerun with both WASM variants and
`node --test tests/wasm-node/cross-runtime.test.mjs`; it checks frames and cycles, not the historical browser wall
times.

## Matrix and Fibonacci examples

The same-machine baseline and optimized Native scenario-cycle, U128 boundary and JSON/image-size measurements are in
[examples/docs/benchmark.md](../../examples/docs/benchmark.md). Both source versions were built with the same Clang
20.1.8 toolchain and effective `-O3`, `-march=native`,
`-ftree-vectorize`, `-funroll-loops` and `-fno-omit-frame-pointer` flags for both VM and BDD translation units. All numbers below are individual local
observations, not performance thresholds. The [benchmark entry](fib_power_native.cpp) loads one compiler image, submits
the same fixed requests for either build and separates image parse, Machine load and execution time. It does not include
Python Oracle work in its run timer.

| Same-request phase | Baseline Release | Optimized Release |
| --- | ---: | ---: |
| FibPower JSON read and parse, once | 18,275 µs | 7,455 µs |
| Machine load for default n=187 | 58 µs | 17 µs |
| Default n=187, 500,000-instruction budget, VM run | 125,814 µs | 1,588 µs |
| Default n=3, 500,000-instruction budget, VM run | 23,387 µs | 26 µs |
| Default n=3, single-instruction budget, VM run | 57,298 µs | 56 µs |
| Q²×Q, 500,000-instruction budget, VM run | 23,447 µs | 41 µs |
| Q²×Q, single-instruction budget, VM run | 56,525 µs | 92 µs |

The single-instruction n=3 requests returned on budget exhaustion 15,953,451 times for the baseline image and 15,634
times for the optimized image. Q²×Q returned 15,955,230 and 25,818 times respectively. Within each image, normal and
single-instruction budgets finished with the same Guest cycles. The baseline's n=187 request took 76,445,632 Guest
cycles; the optimized request took 1,022,331. These are whole-request counts, not isolated multiplication timing.

The former independent 15-case Python adapter rewrote a complete JSON image and launched a Native VM for every case.
On the optimized image, that standalone adapter took 0.18 seconds in one local run. The current Native BDD launches
Python once to generate all expected rows, reuses one loaded Machine for every request, and removes the temporary rows
after comparison. In one warm isolated local Release run, the current `u128-bdd`, `matrix2-bdd`, and `fib-power-bdd`
tests took 0.04, 0.04, and 0.06 seconds respectively; the matching Debug run took 0.14, 0.39, and 0.59 seconds. The
same optimized FibPower image took 0.22 seconds in the earlier warm Release BDD
before batching. These are observed suite costs, including process startup and test setup, rather than isolated VM
execution timings.

Before Oracle batching, a warm isolated local `fib-power-bdd` run took 2.45 seconds on the earlier image and 0.22
seconds on the optimized image; the optimized test had an additional small-input budget scenario. Those are historical
suite observations, not an identical-workload algorithm ratio. The remote Debug CI result is not used to calculate a
Release speedup.

The [Node cross-runtime comparison](../wasm-node/cross-runtime.test.mjs) is the separate semantic equality gate for the
new image; it is not a wall-time benchmark.
