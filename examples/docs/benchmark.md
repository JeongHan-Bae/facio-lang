# FacIO example benchmark ledger

The table records **whole-scenario** Native Guest cycles through HALT for real `facioc` Program Images. Each row
includes construction of its inputs, procedure calls, final output calculation and publication. These counts are not
isolated U128 multiplication timings. The [Native snapshot executable](../../tests/bdd/matrix/native_snapshot.cpp)
records the cycles; the [cross-runtime Node test](../../tests/wasm-node/cross-runtime.test.mjs) checks the same cycles
and complete machine state on Release WASM without a browser.

| Scenario                         | Guest cycles | Image Cells | JSON bytes |
|----------------------------------|-------------:|------------:|-----------:|
| General Matrix2, nonsymmetric AB |   15,974,692 |     178,791 |  2,114,867 |
| FibPower multiply, Q² × Q³       |   27,929,978 |     133,659 |  1,599,039 |
| FibPower square, (Q⁵)²           |   27,929,593 |     133,659 |  1,599,039 |
| FibPower fast power, n=187       |   76,451,354 |     133,659 |  1,599,039 |

The standalone U128 image has 64,861 Cells and occupies 737,351 JSON bytes. The compiled image sizes include code and
global temporaries. The two-field `FibPower` value uses 8 Cells per power and a general `Matrix2` value uses 16; the
image-size difference is not a direct measurement of record storage. The FibPower operation rows also build legal Q
powers and calculate a published Fibonacci value, so comparing their cycle counts as pure multiplication or square costs
would be misleading.

The aggregate-copy example's compiler-produced image has 17,437 Cells. Its output is a 256-Cell array; that output
length is a language contract, while the image length is a build measurement.

Build the Native images and snapshot, then run the direct Node comparison:

```sh
cmake --build build-native --target facio-matrix-native-snapshot -j4
bash .github/workflows/test-scripts/build-wasm.sh release
bash .github/workflows/test-scripts/build-sample.sh
node --test tests/wasm-node/cross-runtime.test.mjs
```
