# Minimal control-flow example

[`minimal.facio`](minimal.facio) publishes one frame and halts. After building the compiler and VM as described in the
[build guide](../../BUILD.md#native-products), run:

```sh
./build-compiler/compiler/facioc --target subleq examples/counter/minimal.facio -o build-compiler/minimal.subleq.json
./build-runtime/runtime/subleq-vm build-compiler/minimal.subleq.json
```

Expected statuses: `FRAME_READY`, then `HALTED`.
