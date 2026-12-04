# Minimal control-flow example

This minimal FacIO program publishes one frame and then halts. It is a compiler/VM smoke example rather than a counter
implementation.

```sh
cmake --preset compiler-only
cmake --build --preset compiler-only
cmake --preset runtime-only
cmake --build --preset runtime-only
./build-compiler/compiler/facioc examples/counter/minimal.facio -o build-compiler/minimal.subleq.json
./build-runtime/runtime/subleq-vm build-compiler/minimal.subleq.json
```

Expected statuses: `FRAME_READY`, then `HALTED`.
