# FacIO compiler and VM architecture

The FacIO language core compiles source through semantic AST, High IR, Mid IR optimization, Consteval and Mid IR
simplification. It returns target-independent Mid IR. The current `facioc` composition selects the SUBLEQ backend, which
lowers that Mid IR into its own Op IR, generates and assembles a Program Image, then selects the JSON output adapter.
The independent `subleq-vm` executes conforming images on Native or
WASM. [Program Image and machine ABI](machine-abi.md) define only this target's public
boundary; [FacIO Breakout Showcase](breakout.md) is the complete browser example.

[FacIO language design](language-design.md) defines the motivation for its static resource model;
the [language specification](language-spec.md) defines syntax and observable semantics. This architecture describes the
currently implemented SUBLEQ backend. It does not define FacIO by SUBLEQ or imply that another backend already exists.

## Foundation and adapter dependencies

STL and JH-Toolkit are Foundation Layer dependencies and may appear in core contracts. `jh::meta::expected` uses an enum
error, and tiny-test runs independent cases and aggregates failures. Flex, Bison, nlohmann_json, and Emscripten stay in
their respective adapters. The Flex adapter owns scanner buffers for their complete lifetime; the Bison adapter converts
generated types to stable compiler contracts at its boundary.

## Dependency direction and boundaries

```mermaid
flowchart TD
    subgraph language[FacIO language core]
        source[FacIO source] --> scanner[Scanner Port] --> parser[Parser Port] --> ast[AST]
        ast --> high[High IR] --> mid[Optimized Mid IR]
    end

    mid --> target[TargetBackend Port: generate Mid IR]
    subgraph backend[Current SUBLEQ backend]
        op[Op IR] --> codegen[Codegen] --> assembly[Assembly]
    end
    target --> op
    assembly --> image[SUBLEQ Program Image]
    image --> writer[ArtifactWriter Port] --> stream[std::ostream]
    json[JSON adapter] -.-> writer

    subgraph runtime[Independent SUBLEQ VM]
        load[Runtime Load Port] --> machine[Machine implementation]
        machine --> execution[Execution Port]
        machine --> host[HostExchange Port]
    end
    image --> load
    native[Native adapter] --> machine
    wasm[WASM adapter] --> machine
```

The dotted edge shows that the JSON adapter implements the ArtifactWriter Port. Native and WASM each compose a Machine
instance through the Runtime Ports.

Domain and Port contracts do not include Flex/Bison generated types, nlohmann_json types or browser/filesystem adapters.
`SourceSpan`, machine `SourceSite` and light tagged IDs are checked with JH-Toolkit `jh::pod::pod_like`; sites needing
zero values explicitly use `{}`. A tagged ID contains a `uint32_t`, a `tag_type`, a default constructor that does not
invent an identifier, and a constructor for a supplied raw ID. The Bison adapter supplies complete kind and span when
constructing AST nodes.

Bison's C++ skeleton generates Parser and token types inside `facio::compiler::adapters::generated`. CMake declares
generated `parser.hpp` as a target file and adds its build directory to the Parser target's include search path.
Handwritten code calls a stable `parse_tokens` boundary and never relies on generated global token constants. Flex-local
`ScannerCode` values convert to Domain `TokenKind` at the adapter.

| Stage                                | Input → output                                     | Contract                                                                                                                                      |
|--------------------------------------|----------------------------------------------------|-----------------------------------------------------------------------------------------------------------------------------------------------|
| Scanner                              | Source text → `TokenSequence`                      | Flex remains in the Scanner adapter.                                                                                                          |
| Parser                               | Tokens → `ast::Program`                            | Bison types remain in the Parser adapter.                                                                                                     |
| Semantic AST                         | AST → `semantic_ast::Program`                      | Resolve names and types, constant facts, assignments and effects; retain source node indices.                                                 |
| High IR construction                 | Semantic AST → `typed_ir::Program`                 | One-to-one source expressions, places, statements and blocks with origin; no optimization or Cell layout.                                     |
| High IR sanitizing                   | High IR → acyclic High IR                          | Reject by-value type and callable dependency cycles before admitting the program to Mid IR, including independently constructed High IR.      |
| Mid IR Lowering                      | High IR → `mid_ir::Program`                        | Validate type extents/references; lower structured control to jumps, calls and suspension continuations.                                      |
| Mid IR Optimization and Verification | Mid IR → validated Mid IR                          | Preserve source effects and traps; prove compile-time execution boundaries.                                                                   |
| Consteval and materialization        | Validated Mid IR → Mid IR constants                | Execute compiler-only functions on Mid IR and materialize results.                                                                            |
| Mid IR Simplification                | Materialized Mid IR → runtime-reachable Mid IR     | Final FacIO language-core result; remove completed compile-time paths.                                                                        |
| Target Backend Port                  | Mid IR → backend-owned artifact or enum error      | Its required interface is `generate(Mid IR)`; a backend may lower to its own operations or generate an artifact directly.                     |
| SUBLEQ backend pipeline              | Mid IR → Op IR → symbolic program → `ProgramImage` | This backend alone composes lowering, verification, codegen and assembly.                                                                     |
| Artifact writing                     | Target artifact → `std::ostream`                   | The CLI selects a writer for the selected artifact. The current adapter uses nlohmann_json; the Port does not require JSON or a SUBLEQ image. |

### Acyclic declaration contract

The compiler must bind all named struct declarations and callable declarations to stable IDs before checking their
dependencies. A struct field contributes an edge to the next named struct it contains by value, including through fixed
arrays; primitive fields end the path. A call expression or statement contributes an edge from its enclosing runtime
procedure or compile-time function to its bound callee. Every call site retains its source span. Check all declarations,
including unused ones, and every well-formed branch before constant-branch pruning or inlining. A normal `while`
control-flow back edge is not a callable dependency.

One shared, explicit-stack graph validator checks both kinds of resolved-edge graph. It finds strongly connected
components and emits one actual closed edge path for each cyclic component, not merely the component's member list. A
self-edge is a one-step witness; a longer witness must list each real dependency and its source span. The closing edge
is the primary error location, with earlier edges as related locations. Recursive type layout and recursive calls have
separate error categories. Diamonds and repeated noncyclic dependencies remain legal.

High IR sanitizing is the final pass/fail boundary before Mid IR. After parsing, the public compiler also checks
source-labelled type and call dependencies before Semantic AST can expand a recursive layout; Semantic AST uses the same
explicit-stack graph rule for its resolved type and call edges. Named structs are prebound, and acyclic types are
reordered dependency-first before Mid IR. Independently supplied High IR is checked at the final boundary by structural
traversal of blocks, statements, places and values. The source and High IR extractors share the SCC validator. Public
source diagnostics and independent High IR checks return actual closed paths with a primary closing-edge origin.

`CompileOptions::optimize_mid_constants` controls the later Mid IR constant optimizer. Source and High IR acyclicity
checks precede that option, so a call in a constant-false branch is rejected with the same witness when optimization is
on or off.

### Consteval pipeline contract

The following order is mandatory when implementing or reviewing compile-time functions. A new stage or Composition Root
change must update this contract and its boundary tests.

```mermaid
flowchart TD
    subgraph core[FacIO language core]
        source[Source] --> lexer[Lexer] --> parser[Parser] --> ast[AST]
        ast --> semantic[Semantic Analysis] --> high[High IR Construction]
        high --> mid[Mid IR Lowering] --> optimize[Mid IR Optimization]
        optimize --> verify[Mid IR Verification] --> evaluate[Consteval Execution]
        evaluate --> materialize[Constant Aggregate Materialization]
        materialize --> simplify[Mid IR Simplification]
    end

    simplify --> output[Target-independent Mid IR]
    output --> target[TargetBackend Port]
    subgraph subleq[Current SUBLEQ backend]
        lower[SUBLEQ Lowering] --> opverify[Op IR Verification]
        opverify --> codegen[Codegen] --> assembly[Assembly]
    end
    target --> lower
    assembly --> image[SUBLEQ Program Image]
    image --> writer[ArtifactWriter Port] --> stream[std::ostream]
    json[JSON adapter] -.-> writer
```

1. Scanner and Parser create Tokens and AST. AST retains source semantics. Semantic Analysis checks type, name, purity,
   result and calls. No parser action, AST constructor or direct AST interpreter executes `consteval`.
2. Runtime procedures and compile-time functions share AST → High IR → Mid IR language semantics. Names, types, values,
   locals, assignments, branches, loops and nonrecursive calls are implemented once. Their effects and return contracts
   differ explicitly. Known arguments do not turn a runtime procedure into a compile-time function.
3. Semantic Analysis may evaluate simple constants needed for type construction, such as extents. Complex Mid IR
   Consteval results cannot determine an unbuilt type. Mid IR analysis distinguishes known constants, evaluable
   expressions, required Consteval calls and runtime-dependent expressions. General propagation/folding and Consteval
   have distinct invocation rules even if they share a value representation.
4. After Mid IR optimization and verification, the Consteval engine **interprets Mid IR directly** in compiler-owned
   temporary storage. It has finite step Fuel, temporary Cell, aggregate-value and call-depth limits. It follows FacIO
   Int32 wraparound, truncating division, short-circuit and aggregate semantics; layout and index arithmetic are
   checked. Division by zero, bounds failure, resource exhaustion, missing return and forbidden effects produce
   source-located compile errors, not runtime traps or partial images. The evaluation API selects exactly one branch: a
   value or an error code with SourceOrigin. An output diagnostic parameter or a struct error forced into enum-only
   `jh::meta::expected` violates this boundary.
5. Constant Aggregate Materialization writes validated scalar, record, array or nested values as **Mid IR Constant
   Values**. Simplification removes evaluated calls and calculations. The resulting runtime-reachable Mid IR is the
   language-core output and proceeds to the selected TargetBackend Port. Executed compile-time bodies, loops, locals and
   call frames never become guest operations, instructions or runtime data slots. Reset restores static data without
   recomputing.
6. The public Composition Root orders these stages. Unit, composed and real-machine tests prove stage order, compile
   errors, final static values, absence of guest generator code and Native/WASM agreement. Native `facioc` performs
   Consteval; WASM `subleq-vm` consumes the image only.

High and Mid IR share the `typed_ir` value contract; MidLowering gives compiler-only functions their own code region.
One `MidExecutor` shares value/place/assignment/step behavior between reference execution and Consteval. After Mid IR
Lowering, public `compile()` safely folds scalar expressions in compile-time bodies only when known and free of
observable traps, analyzes global constant calls, verifies runtime and compiler-only regions and effects, executes
Consteval, materializes aggregates and simplifies. `OpLowering` excludes compile-time local symbols. The 1,536-value [
`consteval_sqrt_table.facio`](../examples/grammar/consteval_sqrt_table.facio) matches an independent integer oracle on
Native and WASM; [CE-001–CE-012](consteval-acceptance.md) index the acceptance tests.

Global aggregate constants are type-checked as whole values in Semantic AST and flattened in declaration-field order by
IRGen. High IR and Op IR symbols carry static Cells; Op IR verification checks length and read-only status, and Codegen
places them directly in Program Image data without generating `InitSymbol`. Reference execution initializes from the
same Cells. Consteval temporary Cell accounting includes named compiler-only symbols, evaluation stack, arguments,
indexed base values and parallel RHS snapshots. RAII accounting objects release each scoped temporary allocation.
Aggregate size and call depth have separate error paths. The logical Cell budget is not a byte limit on all C++ heap
metadata; unavoidable allocation failure becomes `out_of_memory`.

Where an internal phase needs only an enum, it returns `jh::meta::expected<Value, ErrorEnum>`. Public `compile()`
returns a closed language result: success contains simplified Mid IR; failure contains a `CompileFailure` with an error
code, SourceOrigin, and any dependency-cycle witnesses. The selected target pipeline returns its own artifact or enum
error. Tests reject reading the inactive branch. The CLI prints a known source byte span, but leaves it empty when an
early syntax/internal error has no proven origin.

## Target-independent semantics and backend boundary

Lexing, parsing, Semantic AST, High IR, Mid IR, Mid IR verification, Consteval and Mid IR simplification define or
preserve FacIO behavior without assuming SUBLEQ instruction triples, guest addresses or the SUBLEQ memory cap.
`facio_language` builds this path without linking an Op, machine-layout, codegen or assembler target. The separately
built SUBLEQ backend consumes the Target Backend Port at Mid IR. The compiler's SourceOrigin and diagnostics are
target-independent; the `ProgramImage` type occurs only in the SUBLEQ backend and its output adapter.

The implemented Op IR and its verifier belong to `compiler/backends/subleq/` and express operations needed by that
backend, including checked locations, staged assignment commits, effects, calls, and host controls. The public
`TargetBackend` concept requires only `generate(const mid_ir::Program&) noexcept` returning
`jh::meta::expected<Artifact, ErrorEnum>`. The independent `ArtifactWriter` concept requires
`write(const Artifact&, std::ostream&) noexcept` with its own enum error. The four stage concepts and `TargetPipeline`
helper constrain the SUBLEQ implementation; they are not required of another backend. A test-only target receives Mid IR
compiled from real `.facio` source, emits a procedure-count artifact with its own error enum, and writes it through its
own ostream writer, without linking a shipped backend. A different target can supply its own operations and artifact
while preserving the same source-visible values, traps, evaluation order, and publication semantics. Such a backend is
an architectural option, not a shipped product. Only the shipped JSON adapter uses nlohmann_json. The SUBLEQ Program
Image ABI is shared with the independent VM and does not constrain other target encodings.

## Source constructs and Lowering evidence

| FacIO construct                                                              | Target operation family                                    | Public entry evidence                                             |
|------------------------------------------------------------------------------|------------------------------------------------------------|-------------------------------------------------------------------|
| `int`/`bool`, names, grouping, unary negation/not                            | Scalar, root location/read, copy, unary                    | `public boolean grouped value`, `public boolean and arithmetic`   |
| Arithmetic, comparison and logical short-circuit                             | Binary, normalize, branches and SUBLEQ Int32 macros        | `public boolean and arithmetic`, `public dynamic failure source`  |
| Record/array list or repeated construction, field and checked index          | Construct, extract and checked-index operations            | `public value construction`, `math review public compilation`     |
| Root/field/index targets, ordinary/compound/parallel assignment and `unpack` | Locate, CheckDisjoint, Read, PrepareValue, Commit          | `public aggregate and dynamic index`, `public atomic assignments` |
| `if`, `while`, loop exits, by-value calls, explicit/fallthrough return       | Branch, Jump, Call, Return, InitSymbol, static return slot | `public loop exits`, `public procedure and control`               |
| Global/local/`const`/`input`/`output`, host fixed array and five controls    | Initialization, exports and control targets                | `public host fixed array`, `public control program`               |

[`math_review.facio`](../examples/grammar/math_review.facio) and [
`breakout_sketch.facio`](../examples/grammar/breakout_sketch.facio) compile through the public CLI to real JSON images.
The former covers nested records, aggregate `unpack` and parallel assignment; the latter covers frame shape, arrays,
procedures, loops, host I/O and suspension. Compilation establishes a construct-to-target path; L1–L8 machine
comparisons establish values, events, first error and budget semantics separately.

One-to-one indexing is only the unoptimized IRGen source-tracing constraint. Lowering can expand a node into many
operations or fold a proven constant, but every new operation retains SourceOrigin and preserves evaluation count,
short-circuit, traps and event order. Arena index order is not execution order. High IR uses a closed node set distinct
from parser AST; an aggregate's compile-time evaluability is separate from a scalar `Known(value)`. The test-only source
evaluator directly interprets Semantic AST for comparison, while actual codegen goes through Op IR.

Op IR defines independent ValueId, PlaceId, BlockId, TypeId, SourceSiteId and Effect contracts. It locates and checks
assignment targets before RHS evaluation, prepares all snapshots and commits in target order. The verifier recomputes
each operation's effect and requires exact agreement; division/remainder, dynamic index and explicit trap cannot be
marked trap-free. It enforces a consecutive `CheckDisjoint → evaluation → PrepareValue → Commit` protocol and
must-definition dataflow at control merges. It rejects missing successors at resumable ends and invalid source-site
references. It can validate a span's order and existence, but cannot prove the span matches a human's intended
expression.

Mid IR has explicit `branch_false`, `jump`, `call`, `return_void`, five host controls and block entry. `&&`/`||` branch
around unselected RHS. `mid_ir::Instruction` and `ValueInstruction` remain `jh::pod::pod_like` with complete
construction at use. `MidExecutor` freezes assignment places, checks overlap, snapshots compound old values and RHS,
then commits. Mid IR budget slicing occurs at instruction boundaries; Native/WASM L8 tests also cover cuts inside
expanded SUBLEQ macros.

`compiler/application/language.cpp` composes FlexScanner and BisonParser through constrained Scanner and Parser Ports,
then runs SemanticAstBuilder, HighIrGenerator, MidLowering and Consteval passes to produce Mid IR. The public
`compile()` stops there. `compiler/adapters/cli/main.cpp` maps the required target string with `jh::meta::lookup_map` to
an enum; its `subleq` switch branch directly instantiates the constrained SUBLEQ TargetBackend of OpLowering,
OpVerifier, OpMachineCodegen and SymbolicAssembler, then selects the JSON ArtifactWriter and file output. A missing or
unknown target is rejected; there is no implicit backend. Arithmetic machine tests cover two runtime operands, a
constant on either side and two constants; multiplication uses a fixed 32-bit scan, division/remainder a bounded
doubling table, including the `INT32_MIN / -1` wrapped result. Dynamic array access freezes and checks the signed index
before patching a later SUBLEQ operand word. Error macros write reason and source-site ID before `program_trap`; the VM
captures a `LanguageTrap` only at that event.

Six source multiplication forms (`x*4`, `4*x`, `x*-4`, `x*K` for `K=-4`, `2*3`, `x*x`) currently retain explicit Op IR
multiply and use the same SUBLEQ macro. At `x=INT32_MAX`, observed outputs are `-4,-4,4,4,6,1`. This is evidence of
correct wraparound, not evidence that general two-constant multiplication is folded to static data. `a[i]*0` must still
report invalid-index trap, and `0/y` must still report division by zero for `y=0`.

## Runtime and Web boundary

Runtime exposes three Ports in `runtime/include/subleq/runtime/ports.hpp`: ProgramLoader (`load`, `reset`), Executor (
`run`, status, PC, cycles and memory inspection), and HostExchange (complete input snapshots, published frames, input
versions and language traps). Native and WASM entry points instantiate a `RuntimeComposition` with the current `Machine`
serving all three roles; adapters call through those roles. The Port split does not introduce another execution
algorithm or change machine semantics. `submit_inputs()` validates a complete named input snapshot before replacement
and version increment. First execution, resumption after `present` and satisfied `wait_input` latch a new version;
`yield` and budget resume retain the current one. `run(0)` executes and latches nothing. `present` copies all readable
exports to an immutable frame; the host may keep old frames through later publications and Reset. `l8-budget` compares
large, one-instruction, random and macro-interior cuts on the same compiled image, anchoring input submission to actual
control events.

The Runner is header-only. `machine.hpp` includes `machine_impl.hpp`, whose implementation does not include the
declaration header back. Native and WASM each compile one `main.cpp`. The WASM Bridge stores fixed
`uint32_t[subleq::max_memory_cells]` CPU memory in static storage and leases it once via `CpuStorageResource` to
`jh::runtime_arr`; Run does not allocate and Reset restores in place. The default limit is 393,216 Cells, but
the [shared CMake setting](build.md#configurable-machine-limits) can change it. The Bridge exposes its compiled limits
to TypeScript. Single-TU and build configuration are in [WASM Runner](wasm-runner.md); measurements are in
the [benchmark ledger](benchmark.md).

The WASM adapter accepts image words, export triplets, source spans and diagnostic slots through a flat C ABI.
TypeScript retains export names, validates image structure and complete Int32 input versions, and reads immutable
published frames. [Node machine tests](../tests/wasm-node/) load the WASM Runner directly and compare Native/WASM state;
Playwright covers only the Breakout game page at Vite and nested `dist` entries. [Example BDD ownership](testing.md)
maps every runnable `examples/` source to a `facioc` JSON image, Gherkin feature and Native runner
check. [Fibonacci BDD](fibonacci-bdd.md) compares one compiled image and one feature table on
Native/WASM. [Breakout](breakout.md) additionally compares the real game's complete memory, PC, cycles, status and
frames at selected events. [`input_versions.facio`](../examples/counter/input_versions.facio) supplies a separate
`yield`/`wait_input` cross-runtime trace.

Nonrecursive procedures use one static return slot per procedure. Op IR evaluates arguments to independent values in
source order, copies each to a parameter slot, writes the post-assembly continuation address to the callee's return slot
and jumps to its entry. Return patches the C word of an unconditional jump from that slot. Parameters, locals and return
slots do not overlap. Entering the procedure block reinitializes locals; suspension retains PC and guest memory without
reentry. Source-labelled call checks reject direct and indirect cycles, including unused and constant-false bodies,
before the static return-slot model is lowered.
