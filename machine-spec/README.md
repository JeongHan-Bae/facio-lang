# SUBLEQ Program Image and VM host ABI

This document defines the execution and interoperability contract of the **SUBLEQ target**. `subleq-vm` is independent
virtual hardware; `facioc` is one producer of conforming Program Images, and another compiler or assembler may produce
them too. The ABI's instruction triples, Cell addresses, memory layout, and control-event encoding do not define FacIO
source semantics or constrain a future target.

The shared C++ contract is [`machine-spec/include/subleq/machine.hpp`](include/subleq/machine.hpp).
Native and WASM adapters convert serialized images to the same `ProgramImage`. The machine core depends on neither JSON
nor browser types. See [FacIO language design](../docs/language-design.md) for the source-level resource and communication
model.

## Instruction and control contract

- A Cell and Address are signed 32-bit integers. Subtraction wraps modulo 2^32. Before a write, the VM fetches all three
  instruction operands `A`, `B`, `C`. It then executes `mem[B] = mem[B] - mem[A]`; if the signed result is at most zero,
  execution branches to `C`, otherwise the PC advances by three.
- Instruction fetch, operand addresses and nonnegative branch targets are checked dynamically. A failing instruction
  commits neither its write nor a guest cycle.
- The JSON identity is `format: "subleq-program"`, `version: 1`, `abi: 1`, and `machine.cell_bits: 32`. Compiler and VM
  allocate absolute addresses after all code and data layout is known.
- Negative control targets are `-1 halt`, `-2 yield`, `-3 wait_input`, `-4 present`, `-5 breakpoint`, `-6 output_event`,
  and `-7 program_trap`. The FacIO source language exposes `halt`, `yield`, `wait_input`, `present` and `trap`.
- `Status` represents normal execution and suspension. Invalid addresses, ABI state or branches return `MachineError`. A
  FacIO bounds, overlap, division-by-zero or explicit trap becomes a `LanguageTrap` only when the `program_trap` control
  event executes.

## Program Image fields

| JSON field                            | Meaning                                                                                   |
|---------------------------------------|-------------------------------------------------------------------------------------------|
| `machine.memory_cells`, `entry_point` | Declared guest capacity and first instruction address                                     |
| `image`                               | Initial contiguous Int32 cells; omitted trailing cells start at zero                      |
| `exports[name]`                       | Absolute `address`, contiguous `length`, `type: "i32"`, and `access: "read"` or `"write"` |
| `source_sites[id]`                    | Half-open source byte span `begin`, `end`                                                 |
| `diagnostic`                          | Optional `reason_address` and `site_address` guest cells                                  |
| `source_calls`                        | Optional source-call unwind descriptors; ignored by the instruction executor             |

JSON objects, including `exports`, have no member-order contract. Export bindings are resolved by name. Native and
WASM adapters explicitly sort export names by unsigned UTF-8 bytes before creating their indexed binding and frame
arrays; the resulting arrays have a defined order because they are arrays, not because of the source object's layout.
The `image`, `source_sites`, `source_calls.procedures` and `source_calls.calls` arrays retain their declared element
order. Reordering members of any JSON object must
not change loaded machine behavior.

Each `source_calls.procedures` element gives an entry PC, a return-address Cell, an optional source procedure ID and
its source name. Index `p` describes runtime procedure owner `p + 1`; owner zero is the entry. Each call element gives
its continuation PC, caller owner, callee owner and a `source_sites` index for the call expression. These are absolute
guest addresses after assembly. Native JSON loading retains this optional metadata, while the SUBLEQ instruction
executor ignores it. The SUBLEQ backend's `SourceCallDecoder` uses the fault PC, return Cells and continuation entries
to reconstruct the complete active source call chain automatically, omitting generated procedures without a source ID.
Missing metadata does not change execution or invalidate an otherwise conforming image; it prevents that source-call
reconstruction. The independent VM's `LanguageTrap` contains the reason and source span; the decoded call chain is a
separate diagnostic view of the stopped machine state.

A `read` export is program-owned data published for the host; a `write` export is host-supplied input. Records and fixed
arrays flatten to contiguous Cells. Export length counts Cells, and hosts do not depend on compiler symbol slots. A
small independently authored [example image](../tests/fixtures/runtime/independent-image.json) publishes `result=[42]`
and then halts; it proves the VM can consume a conforming image without the FacIO compiler.

The Native JSON adapter and TypeScript host validate shape and Int32 ranges before VM loading. Native parsing caps text
at 32 MiB, nesting at 32 levels and parsed nodes at 1,500,000; the Web fetch path also caps 32 MiB before
`JSON.parse`. These adapter limits are separate from machine capacity. Machine limits have `#ifndef` defaults and CMake
overrides; see [Build and test](../BUILD.md#configurable-machine-limits). The default guest capacity is 393,216 Cells, with
at most 4,096 exports and 131,072 source sites. Sum of export lengths cannot exceed the configured guest capacity, even
when ranges overlap. The VM checks format/ABI versions, declared size, entry point and export bounds. Self-modifying
code is checked at the point the modified instruction executes.

Diagnostic reasons are `1 explicit_trap`, `2 array_bounds`, `3 target_overlap`, `4 division_by_zero`. The site Cell is a
nonnegative index into `source_sites`. Generated checks write reason and source index before executing `-7`; a budget
stop between those writes is not yet a language trap. On `-7`, the VM validates both cells and stores a durable
`LanguageTrap`. Invalid diagnostic state returns `invalid_diagnostic`. Reset clears it.

## Input, publication and budgets

- The VM has no background execution or timer. The host advances it with `run(budget)`; each call returns at a budget
  boundary, suspension, publication, terminal state or error. Machine instructions execute only during that call.
- `submit_inputs()` accepts a **complete** named snapshot and checks every name and length before replacement. Each
  successful submission gets a new version, even when values are unchanged. Before latching, the newest complete version
  wins.
- First execution latches the newest version or uses initial image values. Resumption after `present` latches a newer
  version if one exists. `yield` and budget exhaustion preserve the current version. If `wait_input` executes with a
  newer complete version already pending, it latches that version and continues without returning a waiting event;
  otherwise it waits and resumes only after a newer version is submitted.
- `run(0)` on a resumable machine changes no instruction, input version or event. A call above the configured
  `max_instruction_budget` returns `invalid_budget` without advancing the VM. Several bounded calls can resume a long
  computation. Halt and language trap are persistent terminal states.
- `present` copies every readable export to an immutable `FrameSnapshot`. A previously held frame remains unchanged
  after guest writes, later publications and Reset.

The WASM bridge uses a flat C ABI for image words, export triplets, source spans and diagnostic addresses. TypeScript
retains original export names and maps them to stable bridge indices. It validates complete input versions and copies
published output from the VM snapshot. The bridge exposes its compiled machine limits so the Web loader checks against
the actual module rather than a hard-coded default. No adapter-specific type enters the shared machine contract.

## Evidence and boundaries

Native tiny-tests cover fetched-before-write self-modification, dynamic operand failures, budget resume and Reset. A
test writes an instruction's own C Cell: the current instruction still uses the fetched old C, while the next fetch sees
the new word. Other tests patch later A/B operands and verify faults do not change the target or cycle count. Dual
Native/WASM instances keep memory, PC, input versions, frames and diagnostics isolated through interleaved events and
Reset.

[`aggregate_copy.facio`](../tests/fixtures/aggregates/aggregate_copy.facio) copies a 256-Cell array to one output. Native
1/7/31-instruction slices and browser 1/7-instruction slices can pause during guest writes; the published frame remains
empty until `present`. Resumption then agrees with an uninterrupted run on output, memory, PC and cycles. Its measured
image size is in the [example benchmark ledger](../examples/docs/benchmark.md).

The compiler calculates `element_stride × length` and record accumulation in `uint64_t`, rejecting images above the
configured Cell cap before emission. Dynamic array access checks signed `0 ≤ index < length` before stride
multiplication and base addition. Once verified, the object and image sizes stay below the signed Address range.
Composed Native tests cover first/last/negative/out-of-range/Int32-extreme indices with adjacent sentinels and
source-located traps. Breakout's compiled image and cross-runtime evidence are documented separately
in [Breakout](../examples/breakout/contract.md).
