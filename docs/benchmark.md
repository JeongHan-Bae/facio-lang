# Benchmark evidence

All measured image sizes, Guest Cycle Counts, timings and memory-footprint observations for this repository belong here
or in the [example benchmark ledger](../examples/docs/benchmark.md). Machine limits, build flags and semantic equality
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
| Current image with Ready paddle preview          |             302,283 |               302,283 |
| Fibonacci-128 baseline                           |               4,684 |                 4,684 |

At the default 393,216-Cell WASM CPU capacity, the current Breakout image leaves 90,933 Cells of headroom. The static
CPU array occupies 1,572,864 bytes (1.5 MiB). Observed linear-memory offsets for one build were 2,912 in Release and
70,720 in Debug; these offsets vary by build and instance. Earlier Debug stack-usage output reported static frames of
240 bytes for `Machine::load`, 224 bytes for Bridge `vm_load_full`, and 128 bytes for `Machine::run`. Those per-function
values do not establish whole-call-stack peak usage.

The [Breakout benchmark script](../tests/perf/benchmark_breakout.py) checks 11 states against an independent 74-Cell
physics oracle before comparing Guest cycles. The shipped variant reduced the expensive corner and half-cleared cases
while slightly increasing some full-board cases. One vertical path after the rightmost two columns were cleared took
222,425 Guest instructions, above the earlier 200,000-instruction host callback cap. Raising the callback cap to 800,000
removed alternating publication in that observed state, and the user reported smoother ball movement in the CLion
preview. This is no worst-case proof for every reachable Tick.

## Debug and Release WASM timing

An earlier browser benchmark compared Debug and Release using the same compiled Breakout image from the initial frame
through LOSE at Tick 132. All 133 complete 74-Cell frames and every publication's Guest Cycle Count agreed; the final
count was 19,265,088. VM timing excluded module download, JSON parsing and page rendering. The browser-only machine
benchmark was retired when direct [Node WASM tests](../tests/wasm-node/cross-runtime.test.mjs) took ownership of VM
comparison.

The current Ready-preview image, run from the default initial frame through LOSE at Tick 132 with no preview inputs,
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

The current Native scenario-cycle and JSON/image-size table is
in [examples/docs/benchmark.md](../examples/docs/benchmark.md). The same scenarios have equal Guest cycles, full frames,
PC, status and memory on Release WASM in the Node comparison.
