# FacIO compiler and VM architecture

The FacIO language core returns target-independent Mid IR. `facioc` selects either the SUBLEQ backend with its JSON
writer or the GNU89 backend with its C writer. `subleq-vm` executes a SUBLEQ Program Image on Native or WASM. This document defines the stage and ownership
boundaries. See the [language specification](language-spec.md) for source behavior and the [machine ABI](../machine-spec/README.md)
for the SUBLEQ image.

The compiled state machine exposes transitions to a host. The host owns storage provisioning, input/output transport,
execution requests and the state machine's lifecycle. The current SUBLEQ VM implements those duties through its
Runtime Ports; other target integrations must provide equivalent boundaries.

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
        ast --> semantic[Semantic AST] --> high[High IR] --> mid[Optimized Mid IR]
    end

    mid --> target[TargetBackend Port: generate Mid IR]
    subgraph backend[Current SUBLEQ backend]
        op[Op IR] --> codegen[Codegen] --> assembly[Assembly]
    end
    target --> op
    assembly --> image[SUBLEQ Program Image]
    image --> writer[ArtifactWriter Port] --> stream[std::ostream]
    json[JSON adapter] -.-> writer

    subgraph gnu89[GNU89 target]
        layout[Target frame layout] --> cgen[C codegen] --> cartifact[Single-file C artifact]
    end
    target --> layout
    cartifact --> cwriter[GNU89 ostream writer] --> stream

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
| Semantic AST                         | AST → `semantic_ast::Program`                      | Resolve names, types, program-boundary roots, value eligibility, assignments and effects; retain source node indices.                         |
| High IR construction                 | Semantic AST → `typed_ir::Program`                 | One-to-one source expressions, places, statements and blocks with origin; no optimization or Cell layout.                                     |
| High IR sanitizing                   | High IR → acyclic High IR                          | Reject by-value type and callable dependency cycles before admitting the program to Mid IR, including independently constructed High IR.      |
| Mid IR Lowering                      | High IR → `mid_ir::Program`                        | Validate type extents/references; lower structured control to jumps, calls and suspension continuations.                                      |
| Mid IR Optimization and Verification | Mid IR → validated Mid IR                          | Preserve source effects and traps; prove compile-time execution boundaries.                                                                   |
| Consteval and materialization        | Validated Mid IR → Mid IR constants                | Execute compiler-only functions on Mid IR and materialize results.                                                                            |
| Mid IR Simplification                | Materialized Mid IR → runtime-reachable Mid IR     | Remove completed compile-time paths; simplify aggregate projections, remove unreachable runtime code and procedure bodies after `into` expansion, then prune unused typed nodes and verify the export. |
| Target Backend Port                  | Mid IR → backend-owned artifact or enum error      | Its required interface is `generate(Mid IR)`; a backend may lower to its own operations or generate an artifact directly.                     |
| SUBLEQ backend pipeline              | Mid IR → Op IR → symbolic program → `ProgramImage` | This backend alone composes lowering, verification, codegen and assembly.                                                                     |
| GNU89 backend pipeline                | Mid IR → target layout → C codegen → C artifact   | Target-specific storage and C emission stay behind the same backend Port. |
| Artifact writing                     | Target artifact → `std::ostream`                   | Each selected backend's `pipeline.hpp` provides a `Writer` alias. The CLI consumes that alias; the SUBLEQ JSON adapter uses nlohmann_json, while the Port requires neither JSON nor a SUBLEQ image. |

Within `compiler/backends/gnu89/`, `lowering/` owns storage planning, `codegen/` owns C generation,
`artifact/` owns the target result, and `writer/` owns the ostream adapter. `pipeline.hpp` composes those stages
behind the existing TargetBackend Port. The CLI selects it explicitly with `--target gnu89`.

The AST → Semantic AST pass registers at most one `input` root and one `output` root, validates each complete recursive
type and source read/write permission, and rejects a second root at its declaration. These roots are FacIO language
values, not VM ports. The public Mid IR retains their resolved symbols and `present()` publication semantics; it does
not carry SUBLEQ addresses or transport rules. A backend maps the complete input and output values to its environment.
The implemented SUBLEQ host may transport cells or merge external partial updates, but the language observes complete
input snapshots and publishes the complete output root, including unchanged fields.

The Parser retains the order of top-level declarations before the entry statement region. Semantic AST first registers
all top-level names, types and callable signatures, then resolves bodies and entry statements. Top-level declaration
position does not determine visibility or storage identity. Each Block retains separate declaration and statement
regions. Name lookup advances through its declarations, while initializers run in declaration order before any Block
statement. These declaration rules belong to the language front end; Mid IR, target Ports and the VM ABI retain their
existing contracts.

Brace initialization is context-typed at a declaration, field or array element. The Parser distinguishes an empty
`{}` as a Zero Initializer AST node from nonempty positional and named aggregate initializers. Semantic AST resolves
the expected type and rejects incomplete nonempty record initializers; a Zero Initializer directly requests recursive
zero for the entire expected object. Nonempty arrays retain their square-bracket list and semicolon-repeat forms, with
element completeness and exact repeat count checked in Semantic AST. High IR preserves zero as a typed `ZeroValue`,
complete record constructors, and the existing array list or repeat constructors. Mid IR preserves initialization order and complete values through optimization. The target backend consumes
those values; it never decides how to fill a missing explicit field or element. Runtime Load and Reset reproduce the
same complete initialized state on Native and WASM. These rules do not initialize caller-bound `into` formals.

### Structured scopes and control exits

Semantic AST assigns stable identities to source blocks, headed conditions, `for` headers and iterations, and callable
owners. Public Mid IR carries the scope tree, ordered initialization plans and control-flow ownership. A static
`ScopeId` may be entered many times; each entry creates a fresh dynamic instance. The compiler derives a transfer's
exited and entered instances from the longest common prefix of its source and target active paths. Every runtime
basic block has a code range, innermost scope, and explicit successor edges. Call and suspension blocks also retain
their exact continuation PC; HALT, TRAP and returns have no ordinary successor. MidLowering constructs this graph,
and IntoExpander reconstructs it after generating calls and clones. Export verification derives the graph again and
rejects mismatched ranges, edges, scope transitions or resume points. `break` and `continue` keep
their nearest loop target, `return` restores one caller continuation, and suspension preserves the current instance.
The `enter_block` instruction marks a dynamic entry; MidExecutor and SUBLEQ lowering execute that scope's ordered
initialization plan exactly once. Export verification checks the plan against the corresponding typed declarations.
No paired scope exit instruction or bulk zeroing is required.
Generated `into` clones keep a binding record for each caller-owned output place. It identifies the original formal,
bound place, caller scope, preparation scope and both generated call edges. Export verification checks those identities
and confirms that a borrowed local belongs to the active caller's lexical ancestry. The static call chain preserves
that caller and its frozen selectors while the clone runs or suspends.
`check_places` records whether it validates a read-only source projection or a writable output target. The final
verifier matches a dynamic borrowed path to its earlier source check, including root, path, selector definition,
source position and argument order. Preparation statements and checks carry an argument ordinal; verification uses
this ordinal and instruction order rather than comparing source interval starts. The same source-check requirement
applies to a dynamic projection retained as a snapshot. Known immutable indices need no preparation slot; changing a
checked dynamic selector or replacing its check with an unrelated output check invalidates the exported program.
Export verification also rechecks the final runtime call graph for cycles and rejects writes to any root marked
effectively read-only. These checks run after expansion, so a transformation cannot rely solely on source-level
permission and acyclicity checks.
It traverses runtime expressions and places against the instruction's active lexical scope. Materialized constants
are available without a live local binding. Generated preparation code may read its retained caller frame, while a
clone may write only the explicitly bound external place. An initializer may read earlier initialized declarations,
but cannot read itself or a later declaration in the same plan.
For every executable assignment, the export verifier also compares the evaluation plan with its typed statement:
target order, right-value order, old-value capture, frozen locations, commit policy and phase order must agree.
Scope and control facts are approved public language semantics. Template candidates, unresolved dependencies and
prerequisite-only expressions remain private to template resolution and never enter exported Mid IR.

HALT and top-level fallthrough have no program successor and invalidate all active source instances in O(1) logical
work. They leave host-owned storage and the last published frame intact. TRAP also has no successor; it freezes the
fault reason, source origin, active source call chain and pre-fault frame state before the host observes it. A repeated
run cannot resume either terminal state. Reset creates a new execution instance in existing storage. Target backends
must retain enough call-site and clone provenance to reconstruct distinct paths to the same fault instruction. The
SUBLEQ VM remains language-independent; source call-site decoding belongs to compiler-produced metadata and host
adapters.
The SUBLEQ backend writes source procedure entry PCs, return-address Cell locations and call continuation PCs to an
optional Program Image debug section. On a language trap, the host-side decoder starts from the actual fault PC and
follows active return Cells to the entry owner. It omits generated trampolines and maps clones back to source
procedures. The VM reads none of these source identities while executing instructions.

Data reads and writes, branches, possible traps, terminal exits, host events and input-version changes are distinct
analysis facts. The source loop-body check first accepts a reachable write to a preexisting object or a reachable
control exit or possible fault. It then distinguishes host-only effects from proven private, normally completing work;
uncertain cases remain valid. This proof compares one entered body with an empty block and never removes a whole loop
as a consequence. Control-flow and lifetime analysis preserve these distinctions through optimization and lowering.

### Target frame layout

The GNU89 target assigns object storage after Mid IR export. It counts each type in 32-bit cells, then gives every
scope its own live bindings plus the maximum size of any one lexical child. Sibling scopes share the child region;
parent bindings remain live throughout child execution. The entry owner and each procedure have separate frame sizes.
For each reachable call edge, the callee base is at least the caller base plus the caller frame size. A topological
pass over the final acyclic call graph chooses the maximum required base for a callee with several callers. The
persistent global region precedes this workspace. All size arithmetic and the configured object-cell limit are
checked before emission. The target layout also reserves indexed expression results, place locations, return slots,
pending input, the published output frame, its staging buffer and fixed control fields. Frozen selectors are generated local bindings
inside their owner frame. A second configured limit checks the complete state size, including these target-owned
regions; no target buffer uses a runtime heap.

### GNU89 flat artifact contract

The complete generated C translation unit defines only `facio_init`, `facio_reset`, `facio_submit`, `facio_run`,
`facio_read_frame`, and `facio_last_fault`. The source program and host ABI functions use assignments, labels,
unconditional `goto`, and `if (condition) goto label` for control flow. Generated C contains no `for`, `while`, `do`,
`switch`, `break`, `continue`, extra helper function, recursive call, or explicit `memcpy`, `memmove`, `memset`, or
compiler built-in memory operation. The C++ code generator owns reusable `emit_copy` and `emit_zero` behavior;
these are generation methods, not emitted C functions.

The target expands transfers of at most 16 cells at their use site. Larger transfers become local label-and-goto
blocks. `init`, `reset`, `submit`, and `read_frame` complete their transfers synchronously. In `facio_run`, each
transfer backedge returns through the charged dispatch point. Static target state saves transfer progress, source,
destination, and the enclosing Mid IR PC, so a budget return resumes at the next cell without reevaluating the
source or destination. A second output buffer receives the next publication while the previous complete buffer
remains readable; the active buffer changes only after its entire transfer completes. The source
procedure body never becomes a separate C function. The output is compiled and exercised under GNU89 pedantic
options at both `-O0` and `-O3`; a generated-C token check enforces the structural boundary.

Input has two pending buffers. At the start of a budgeted latch, GNU89 pins one complete buffer and its version.
`facio_submit` writes the other buffer while that copy is in progress; the pinned source remains unchanged. Completion
records the pinned version, leaving a newer submitted version pending for the next eligible latch. This applies to
initial execution, post-publication resume and `wait_input` consumption. Guest instructions resume only after the
selected complete version has been copied.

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

Source and High IR acyclicity checks precede the mandatory Mid IR constant optimizer. A call in a constant-false
branch is rejected with its dependency witness before optimization. The
[language optimization contract](optimization-contract.md) defines required final public Mid IR properties; the
language core has one production pipeline and no performance optimization switch.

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
   Values**. Simplification removes evaluated calls and calculations, prunes unreachable compile-time values, places,
   statements, blocks, symbols and types, and remaps the surviving language graph. Source-only declaration ordering is
   discarded after its language checks. Export verification rejects any surviving compile-time call, formal or zero
   initializer. Stable field and element projections are rewritten to read the final subobject directly from its root;
   eligible known constant elements become scalar values. A runtime scalar-facts pass follows materialization,
   refreshes known values and ordered fault effects, and folds trap-free scalar arithmetic before aggregate projection.
   Projection and scalar facts iterate as newly folded indexes expose further constant elements. The same Int32
   arithmetic function serves this pass and MidExecutor; the pass does not interpret AST or Consteval functions.
   Unused intermediate aggregate values and their aligned evaluation flows are removed and all surviving references
   are remapped. After `into` expansion and projection simplification, runtime reachability starts at the entry and
   follows control, call and suspension continuations.
   It removes unreachable instructions and executable procedure bodies, then compacts the remaining scopes, places,
   values, statements, types and evaluation flows. A live clone keeps the source procedure ID, name and formal
   provenance independently of its new runtime procedure ID; this does not keep the original body executable.
   Control blocks and scope transitions are derived again and the exported graph is verified. Ordinary wrapper scopes
   without bindings or initialization are collapsed after source checks; child lifetimes, control roles, events, faults,
   jump destinations and resume points remain distinct. A conservative runtime-CFG pass removes trap-free whole-object
   local stores only when the bound object is dead on every successor path. Dead-store
   removal can expose stable constants, so scalar facts, projection simplification, reachability and graph pruning
   repeat with dead-store cleanup until no effective definition or dependent fact changes, within a finite bound.
   A later pass can omit a local declaration's default-zero write only when no path reads the object before a complete
   definition or scope exit; export verification repeats that proof. Bounds checks retain source order and failure
   locations. Independent by-value snapshots remain where writes or other observable effects require them.
   Runtime dataflow starts each owner with an explicit empty first-entry fact, propagates caller continuation liveness
   to normal returns, and invalidates value versions when a dynamic scope exits or is recreated. `present()` is both a
   publication and suspension boundary. These facts are recomputed after changes to runtime code or bindings.
   The resulting runtime-reachable Mid IR is the language-core output and proceeds to the selected
   TargetBackend Port. Executed compile-time bodies, loops, locals and call frames never become guest operations,
   instructions or runtime data slots. Reset restores static data without recomputing.
6. The public Composition Root orders these stages. Unit, composed and real-machine tests prove stage order, compile
   errors, final static values, absence of guest generator code and Native/WASM agreement. Native `facioc` performs
   Consteval; WASM `subleq-vm` consumes the image only.

High and Mid IR share the `typed_ir` value contract; MidLowering gives compiler-only functions their own code region.
One `MidExecutor` shares value, place, assignment and step behavior between reference execution and Consteval.
`OpLowering` excludes compile-time local symbols.
The [Consteval acceptance matrix](../tests/consteval-acceptance.md) indexes the stage-boundary tests.

The Consteval pass also walks values referenced by runtime Mid code, including nested calls, selectors and Block
initializers. It evaluates their compile-time calls through MidExecutor, stores each result as a typed static constant,
and replaces the call with a read before the target backend runs. This walk excludes compiler-only function code:
an unexecuted branch inside a compile-time function cannot trigger an eager error. A call needing a runtime value is a
source-located `invalid_constant` error.

Global aggregate constants are type-checked as whole values in Semantic AST and flattened in declaration-field order by
IRGen. High IR and Op IR symbols carry static Cells; Op IR verification checks length and read-only status, and Codegen
places them directly in Program Image data without generating `InitSymbol`. Reference execution initializes from the
same Cells. Consteval temporary Cell accounting includes named compiler-only symbols, evaluation stack, arguments,
indexed base values and parallel RHS snapshots. RAII accounting objects release each scoped temporary allocation.
An anonymous Consteval aggregate that remains dynamically indexed keeps a materialized, addressable root; a fixed
known element may fold to a scalar without allocating that root in a target. A local `const` retains its declaration
extent, lexical binding and initialization plan. Target layouts choose storage for retained local constants and
addressable anonymous roots without treating a local name as a global object.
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

### Call argument normalization and `check_places`

The [language specification](language-spec.md) defines output destinations and templates without adding a runtime return value,
target ABI, or second execution path. Semantic AST binds value-template families and authorizes template arguments by
declared source provenance. Its `source_eligible` expression fact propagates from declarations through pure operations,
aggregates and compile-time calls independently of `Known` and `compile_time_evaluable`; a folded result cannot turn a
runtime input or mutable variable into an eligible template argument. Semantic AST checks exactly-once writes through
each `into` formal before optimization; High IR sanitizing checks complete declaration graphs. After constant
materialization and simplification, the `into` expander emits a private caller trampoline that processes arguments
in source order. It freezes dynamic selectors, checks indexed source and output locations before entering the
procedure, and checks output overlap after all actuals succeed. A stable read-only ordinary source can remain a
bound projection; the final call planner borrows it or captures an old-value snapshot according to later writes.
The final call retains original source argument positions separately from compact
ordinary binding positions, so mixed `into` and value parameters preserve their
preparation checks and fault order after expansion.
A specialized ordinary procedure body writes each captured caller place; its normal
return, including an early return inside nested loops, resumes the trampoline and then the caller. Public Mid IR export
verification rejects remaining source-only output parameter modes and bound output actuals, and the SUBLEQ backend
repeats that check at its entry.

### Private template prerequisite protocol

Template candidates and source eligibility are collected in Semantic AST. A private Dependent Graph accompanies
Semantic AST and High IR; it is metadata for unresolved declaration IDs, typed template arguments, candidate sets,
`requires` expressions, type references, candidate-specific field projections, callable signatures, source origins and
dependency edges. It is not a second IR, has no arithmetic interpreter, is not part of the public `mid_ir::Program`, and
cannot reach a TargetBackend.

A demanded template argument may call a compile-time function before the compiler has visited every global
declaration body. Semantic AST binds that function body on demand in an isolated global scope, resolving referenced
constants through the normal declaration dependency path. Binding records types, names and source origins only; it
does not execute the function. The prerequisite extractor then converts reachable typed expressions, places,
declarations, Blocks and all legal compile-time control-flow statements to private Mid IR. It reuses the ordinary
High IR statement and place conversion; the existing MidExecutor performs the actual computation. Ordinary runtime
procedure analysis follows this binding phase so it cannot lend caller-local names to a compile-time function.

After independent definition and dependency validation, the language pipeline removes values and symbols that exist
only to type-check template heads and predicates. An already selected record instance must not leave its source value
formal in the High IR passed to Mid lowering. The pruner remaps every surviving expression and symbol reference; it
does not change source-visible evaluation or erase a reachable declaration. Public export also requires
callable instances and compile-time bodies to be reduced to concrete runtime operations.

The Semantic AST composition root first compacts source AST arenas to declarations, concrete procedures, compile-time
functions and entry statements that can reach High IR. It drops private template definition arenas after their
independent checks, remaps AST IDs and typed facts together, and rejects a missing fact on a reachable node. Selected
callable instances enter this graph as concrete declarations before compaction; parsing a template definition alone
does not emit its body.

Semantic AST records SymbolIds by global declaration, Block declaration and callable parameter position. High IR uses
those structural bindings instead of reconstructing identity from a name and SourceSpan. Multiple concrete instances
can retain the same original source locations for diagnostics without aliasing their parameter or local storage.

For a selected callable candidate with concrete scalar value arguments, the private AST specializer clones its
types, expressions, places, statements and Blocks into a uniquely named ordinary runtime procedure or compile-time
function. It substitutes only unshadowed value formals and preserves the original candidate for other instances.
Semantic AST binds the clone; the normal output-call expansion handles runtime `into` formals, while the existing
MidExecutor evaluates compile-time function bodies. Semantic AST compaction drops the uninstantiated source body
before High IR generation. Canonical typed argument keys reuse equal instances and count distinct instances
against `max_template_instances`. Declaration-level callable cycles, including changing-key template recursion, are
rejected with closed source-edge witnesses before expansion. Independent source name, type-name, reserved-name and
output-formal checks run on every candidate, including unused definitions; candidate-specific types and fields remain
for the selected concrete instance.

For each demanded instance, the compiler constructs a prerequisite-only private Mid IR expression program and evaluates
its arguments and every candidate predicate with the existing MidExecutor. This is the only authoritative compile-time
arithmetic path. A false predicate excludes its candidate; an executed trap or resource error remains an error. The
resolver selects exactly one true candidate, reports `template_no_match` for zero or `template_ambiguity` with every
satisfied candidate origin for more than one, then materializes concrete types and layouts. Candidate-specific field
lookup and callable-signature checking run after selection. Independent syntax, name, type-name, duplicate-field and
acyclicity errors in every definition are checked before selection, including unused candidates.

When a `requires` expression calls a compile-time function template with an outer value formal, Semantic AST records
the eligible dependent call and checks its independent argument types without executing it. Selection substitutes the
concrete outer value into a private copy of each candidate predicate, binds any resulting function instance, and passes
the copied expression to the same MidExecutor prerequisite evaluator. The definition's original AST and source site
remain intact, so a true outer predicate cannot hide a missing inner instance.

Earlier value formals may determine later formal array extents or template record types. Definition binding validates
the names and source eligibility of those dependent references without creating a concrete nested instance. At each
use, the resolver substitutes earlier actuals, evaluates extents with MidExecutor, and checks the resulting complete
parameter types before candidate predicates run. High IR pruning removes definition-only symbols and types, so a
provisional definition type cannot consume a concrete instance budget or reach public Mid IR.

If a constraint refers to a field of a dependent formal, Semantic AST checks the constraint's independent expression
subtrees at definition time and records the field projection for later binding. The selected inner record layout
determines the field type at instantiation; the complete concrete predicate is then type-checked and evaluated by the
same prerequisite path. An absent field reports its original projection site, while an independent error in an unused
candidate still fails at definition time.

Concrete record and array template values use a private, typed read-only binding while the AST specializer substitutes
their formal names. The binding is keyed by nominal type and ordered Cells, so equal values reuse it and reversed array
contents do not. The ordinary High IR conversion gives any binding used by runtime code static Cells; private binding
metadata ends in Semantic AST. A selected record layout, procedure body or compile-time function body reads the same
bound value without adding an aggregate expression evaluator.

Candidate selection completes concrete High IR before public Mid IR generation. The Mid IR pipeline runs Optimization →
Verification → Consteval Execution → Constant Materialization → Simplification. Compaction removes template and
dependency metadata; the public Mid IR type has no representation for it. Export verification rejects residual
compiler-only calls, symbols, zero initializers and output bindings that remain representable in typed IR.

One compile-time dependency graph covers template instances, compile-time function instances, predicate evaluations
and layout obligations; an active
cycle returns `cyclic_compile_time_dependency` with a closed source-edge path. Finite nested instances and acyclic
diamonds remain valid. The Semantic AST prerequisite path uses `std::stack` backed by a reserved `std::vector` of
active node indices; a second reserved vector holds node names and incoming source edges. Cycle reporting reads the
indexed frames without copying the stack. The compile-time `FACIO_MAX_PREREQUISITE_DEPTH` limit (default 128) returns
`program_too_large` on a deeper request. Compile-time step, temporary-cell, aggregate-cell and template-instance
limits bound the other resources.

The public Mid IR includes `check_places`, which validates an ordered, nonempty list of bound locations at the caller
site. A singleton checks location and bounds as each output target or dynamically indexed read-only source
projection is prepared; source checks freeze their scalar selectors before the call. A group checks pairwise overlap
between output targets after all actual arguments succeed. The check neither reads an
old destination value nor commits a write or frame. It retains `array_bounds`/`target_overlap` reasons and caller
origins and is potentially trapping, so optimizers must preserve its order against effects and earlier faults.
MidExecutor and every consumer of the revised public Mid IR must handle it explicitly. The SUBLEQ backend lowers it to
its existing Locate and CheckDisjoint operations without Commit; its Op verifier distinguishes standalone checks from
assignment commit regions. The TargetBackend signature, SUBLEQ instructions, Program Image format and VM remain intact.

## Source constructs and Lowering evidence

| FacIO construct                                                              | Target operation family                                    |
|------------------------------------------------------------------------------|------------------------------------------------------------|
| `int`/`bool`, names, grouping, unary negation/not                            | Scalar, root location/read, copy, unary                    |
| Arithmetic, comparison and logical short-circuit                             | Binary, normalize, branches and SUBLEQ Int32 macros        |
| Record/array construction, field and checked index                           | Construct, extract and checked-index operations            |
| Root/field/index targets, assignment and `unpack`                            | Locate, CheckDisjoint, Read, PrepareValue, Commit          |
| `if`, `while`, loop exits, calls and returns                                  | Branch, Jump, Call, Return, static return slot             |
| Declarations, host I/O and five controls                                     | Initialization, exports and control targets                |

One-to-one indexing is only the unoptimized IRGen source-tracing constraint. Lowering can expand a node into many
operations or fold a proven constant, but every new operation retains SourceOrigin and preserves evaluation count,
short-circuit, traps and event order. Arena index order is not execution order. High IR uses a closed node set distinct
from parser AST; an aggregate's compile-time evaluability is separate from a scalar `Known(value)`. The test-only source
evaluator directly interprets Semantic AST for comparison, while actual codegen goes through Op IR.

Op IR defines independent ValueId, PlaceId, BlockId, TypeId, SourceSiteId and Effect contracts. It locates and checks
assignment targets before RHS evaluation, prepares all snapshots and commits in target order. The verifier recomputes
each operation's effect and requires exact agreement. A division or remainder may omit its zero-fault edge only when
its right Op value has one concrete nonzero scalar definition; dynamic divisors retain the edge. Dynamic index and
explicit trap remain faulting operations. The verifier enforces a consecutive `CheckDisjoint → evaluation → PrepareValue → Commit` protocol and
must-definition dataflow at control merges. It rejects missing successors at resumable ends and invalid source-site
references. It can validate a span's order and existence, but cannot prove the span matches a human's intended
expression.

Mid IR has explicit `branch_false`, `jump`, `call`, `return_void`, five host controls and block entry. `&&`/`||` branch
around unselected RHS. `mid_ir::Instruction` and `ValueInstruction` remain `jh::pod::pod_like` with complete
construction at use. `MidExecutor` freezes assignment places, checks overlap, snapshots compound old values and RHS,
then commits. Mid IR budget slicing occurs at instruction boundaries; Native/WASM budget-slicing tests also cover cuts inside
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

Runtime multiplication forms use the SUBLEQ macro when they survive public scalar folding. At `x=INT32_MAX`,
`x*4`, `4*x`, `x*-4`, `x*K` for `K=-4`, and `x*x` produce `-4,-4,4,4,1`; pure `2*3` folds to `6`
in public Mid IR. `a[i]*0` must still
report invalid-index trap, and `0/y` must still report division by zero for `y=0`.

## Runtime and Web boundary

Runtime exposes three Ports in `runtime/include/subleq/runtime/ports.hpp`: ProgramLoader (`load`, `reset`), Executor
(`run`, status and machine inspection), and HostExchange (input snapshots, published frames and traps). Native and WASM
compose the same `Machine` through these roles. The host owns scheduling: it submits complete input snapshots, calls
`run` with a bounded instruction budget, then decides whether and when to resume from the returned state. FacIO code
never advances between calls. The [machine ABI](../machine-spec/README.md#input-publication-and-budgets) defines input latching,
publication and Reset behavior.

The Runner is header-only. `machine.hpp` includes `machine_impl.hpp`, whose implementation does not include the
declaration header back. Native and WASM each compile one `main.cpp`. The WASM Bridge stores fixed
`uint32_t[subleq::max_memory_cells]` CPU memory in static storage and leases it once via `CpuStorageResource` to
`jh::runtime_arr`; Run does not allocate and Reset restores in place. The default limit is 393,216 Cells, but
the [shared CMake setting](../BUILD.md#configurable-machine-limits) can change it. The Bridge exposes its compiled limits
to TypeScript. Single-TU and build configuration are in [WASM Runner](../runtime/README.md); measurements are in
the [benchmark ledger](../tests/perf/README.md).

The WASM adapter accepts image words, export triplets, source spans and diagnostic slots through a flat C ABI.
TypeScript retains export names, validates image structure and complete Int32 input versions, and reads immutable
published frames. [Node machine tests](../tests/wasm-node/) compare the Native and WASM Runtime state directly;
[test ownership](../tests/README.md) records the example and browser checks.

Nonrecursive procedures use one static return slot per procedure. Op IR evaluates arguments to independent values in
source order, copies each to a parameter slot, writes the post-assembly continuation address to the callee's return slot
and jumps to its entry. Return patches the C word of an unconditional jump from that slot. Parameters, locals and return
slots do not overlap. Entering the procedure block reinitializes locals; suspension retains PC and guest memory without
reentry. Source-labelled call checks reject direct and indirect cycles, including unused and constant-false bodies,
before the static return-slot model is lowered.
