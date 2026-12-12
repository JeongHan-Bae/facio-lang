# Hello World: minimal host interaction

[`hello_world.facio`](hello_world.facio) declares one `output` root, assigns `42`, publishes the complete frame, then
halts. After building the compiler and VM as described in the
[build guide](../../BUILD.md#native-products), run:

```sh
./build-compiler/compiler/facioc --target subleq examples/hello_world/hello_world.facio -o build-compiler/hello_world.subleq.json
./build-runtime/runtime/subleq-vm build-compiler/hello_world.subleq.json
```

Expected statuses: `FRAME_READY`, `OUTPUT reply=[42]`, then `HALTED`.
The [BDD scenario](../../tests/bdd/hello_world/hello_world.feature) checks the published value and termination.
