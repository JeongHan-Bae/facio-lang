# FacIO example benchmark ledger

The archived measurements below compare the same requests on one macOS machine with Clang 20.1.8, Native `Release`
(`-O3`, `-march=native`, `-ftree-vectorize`, `-funroll-loops`, `-fno-omit-frame-pointer`) and a 500,000-instruction host
budget. The comparison uses pre-optimization and optimized FacIO sources compiled on that machine; the image SHA-256
values below identify the exact products. Later compiler changes produce different images. The
[Native snapshot executable](../../tests/bdd/matrix/native_snapshot.cpp) records whole-request Guest cycles through
HALT. Each request includes input handling, arithmetic, final output, one publication and halt. The
[cross-runtime Node test](../../tests/wasm-node/cross-runtime.test.mjs) compares Release WASM with Native without a
browser. Older ledger numbers came from different images and are not used as this comparison's baseline.

| Image | Baseline Cells / bytes | Optimized Cells / bytes |
| --- | ---: | ---: |
| U128 | 65,123 / 737,461 | 15,500 / 201,572 |
| Matrix2 | 76,108 / 854,701 | 26,485 / 318,825 |
| FibPower | 95,097 / 1,081,960 | 46,729 / 562,044 |

A separate Native build of commit `6bd73bc` produced these image lengths. These are image observations; the execution
cycles and timings in the archived comparison above and below were not remeasured for them.

| Image | Cells | SHA-256 |
| --- | ---: | --- |
| U128 | 13,960 | `9dee3f560dbff902308e85b4203dd3fbdf121fbef4578d39dc97b6033a7cfe36` |
| Matrix2 | 16,357 | `933fde2fe7004e701963b5b4e600c8c5425fb72cf2b64f0a9c839b226e101502` |
| FibPower | 38,095 | `c2cca14c4f2f6ce546b6eb0ad5856bbc1f2a60a20be613a36864e4d755628900` |

SHA-256 identifies the exact compiler-produced JSON files used in the measurements:

| Image | Baseline SHA-256 | Optimized SHA-256 |
| --- | --- | --- |
| U128 | `4d22835b740b15ac8a397191f98535416d12fef848c0a760521b24e8af2403b` | `12e02ce22f0cc09aff5b94853bf9040c1e06c3f382b7249aaeb4044eb8cb34d1` |
| Matrix2 | `90f8817e931c4ef1a796583f1fb24808af834a908a44a3e1035d50219f7bb17c` | `11743ed89c941b6e3eccede9b4badbf15944b561864e36c8de007183461fc022` |
| FibPower | `30afa15f0a1fda83c74ef642bae103153fb1ab1d26a5f22d6c61839d291349ea` | `488617ad34b7464e7609c1a75fe9ec8c7f21baa3d831c7205b66fcf1072a90b6` |

| Whole-request scenario | Baseline Guest cycles | Optimized Guest cycles |
| --- | ---: | ---: |
| General Matrix2, nonsymmetric AB | 15,949,857 | 76,411 |
| FibPower multiply, Q² × Q³ | 27,924,412 | 47,824 |
| FibPower square, (Q⁵)² | 27,923,975 | 72,928 |
| FibPower power, n=187, default seed | 76,445,632 | 1,022,331 |

The four published results and `frame_ready → halted` event sequence matched across the two images. The measured optimized
image does fewer Guest cycles, but the table alone does not isolate Fast Doubling from the U128 rewrite, removal of
unused shift procedures, or the default-seed fast path.

To separate the changes, the [variant preparation fixture](../../tests/perf/prepare_fibpower_variants.py) combines
the baseline and optimized FacIO sources into two temporary intermediate programs. Both were compiled with the same
Release `facioc` used for the final image, run through the same Native benchmark entry and checked against 15
independent Python BigInt expectations. The requests and 500,000-instruction budget are identical in every row. The
current BDD adapter generates those expectations once and executes the compiled image through one loaded Native Machine.

| n=187 default-seed source variant | Guest cycles | Image Cells | Image SHA-256 |
| --- | ---: | ---: | --- |
| Earlier right-shift U128, binary power and seed calculation | 76,445,632 | 95,097 | `30afa15f0a1fda83c74ef642bae103153fb1ab1d26a5f22d6c61839d291349ea` |
| Horner U128 and retired shift helpers; binary power and old seed calculation | 1,745,418 | 45,474 | `9b74269fc8fe861e2cd7ba31948b30745b547d70bbc77f12549e78f3de496194` |
| Horner U128 and Fast Doubling; old seed calculation | 1,024,922 | 46,468 | `ed37efb72b44d6fb27ac04909515c3236720243653b3a2cdf41272dedfc46c75` |
| Horner U128, Fast Doubling and direct default-seed result | 1,022,331 | 46,729 | `488617ad34b7464e7609c1a75fe9ec8c7f21baa3d831c7205b66fcf1072a90b6` |

Under this sequence, the U128 rewrite accounts for 74,700,214 fewer Guest cycles, the power rewrite for 720,496,
and the default-seed branch for 2,591. These are whole-request differences between the listed images, including any
code-layout effects; they are not an isolated instruction cost for each operation. Native Release changes elapsed host
time but not the Guest cycles of a fixed image.

The [same-machine U128 measurement fixture](../../tests/perf/measure_u128.py) modifies only the request in each image,
executes the corresponding Release Native VM, verifies all four words against Python integers modulo `2^128`, and
reads the HALT cycle count. Inputs are fixed in the fixture.

| U128 multiplication input | Baseline Guest cycles | Optimized Guest cycles |
| --- | ---: | ---: |
| 2 × 3 | 1,993,426 | 10,083 |
| 3 × 2^95 | 1,995,665 | 171,706 |
| 7 × (2^96 + 1) | 1,997,244 | 179,371 |
| Fixed dense four-word operands | 2,069,118 | 262,154 |

The two-field `FibPower` value uses 8 Cells per power and a general `Matrix2` value uses 16. The image-size
difference is not a direct measurement of record storage. The FibPower operation rows also build legal Q powers and
calculate a published Fibonacci value, so they are not isolated multiplication or square timings.

The aggregate-copy example's compiler-produced image has 17,437 Cells. Its output is a 256-Cell array; that output
length is a language contract, while the image length is a build measurement.

Build the current Native images and run the direct Node comparison. To reproduce the archived measurements, use the
corresponding source and compiler revisions with the same toolchain and Release flags; the image SHA-256 values above
identify the measured products.

```sh
cmake --preset native-release
cmake --build --preset native-release --target facio-matrix-native-snapshot facio-fib-power-perf -j4
./build-native-release/facio-fib-power-perf build-native-release/fib-power.subleq.json
bash .github/workflows/test-scripts/build-wasm.sh release
bash .github/workflows/test-scripts/build-sample.sh
node --test tests/wasm-node/cross-runtime.test.mjs
```

With a separate pre-optimization source tree available, `prepare_fibpower_variants.py` accepts its `fib_power.facio`,
the current `fib_power.facio`, and a temporary output directory. Compiling the resulting sources with one current
`facioc` produces a new same-compiler comparison; it does not recreate the archived image hashes.
`measure_u128.py` accepts two compiler images and their Native VM paths for the fixed four-input comparison.
