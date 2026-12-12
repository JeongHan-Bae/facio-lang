# AGENTS.md

## Scope and contracts

This repository delivers the FacIO compiler `facioc`, the independent SUBLEQ VM `subleq-vm`, and the FacIO Breakout
Showcase as a complete browser example. `showcase/` is not language core. FacIO sources compile Breakout and
Matrix2/FibPower examples, which run on Native and WASM. Describe validation by its actual scope. A default-start
Breakout WIN replay, Web Host budget boundary, and final independent Consteval clause audit remain follow-up work.

Use `docs/language-spec.md`, `docs/language-design.md`, `docs/optimization-contract.md`, and
`docs/architecture.md` for the language and compiler;
`machine-spec/README.md` for the SUBLEQ ABI; and `BUILD.md` for builds. `tmp/` is ignored local scratch material.
Do not commit it or use it as a normative source.

## Architecture

- Use C++20. Keep shared Cell, Address, Instruction, execution ABI, and Program Image contracts in `machine-spec/`,
  without JSON, Flex/Bison, Emscripten, or browser types.
- FacIO language core ends at optimized, verified, materialized, simplified Mid IR. It does not depend on SUBLEQ Op IR,
  guest addresses, Program Image, or JSON. The TargetBackend Port requires `generate(Mid IR)` to return a backend-owned
  artifact or enum error. The ArtifactWriter Port requires `write(Artifact, std::ostream&)` to report success or an enum
  error. Backends choose their own lowering and output format. `compiler/backends/subleq/` owns the current Op IR,
  lowering, machine layout, code generation, assembly, and four-stage composition helper; the JSON adapter owns its
  output encoding. Compiler and Runtime do not depend on each other's internals. Only the SUBLEQ backend and Runtime use
  the shared machine contract.
- Normalize new FacIO syntax and its values in the language core before the TargetBackend Port. Unless an approved
  requirement explicitly extends the semantics of public Mid IR, do not change its operation contract. Do not move
  private syntax, template dependencies, or temporary IR into public Mid IR to avoid completing language-core
  normalization; a backend must never interpret them as source syntax. Every public operation must have explicit
  semantics for each consumer. Zero initialization must become complete typed values before export.
- `facio::compiler::compile()` returns language Mid IR or a source error and never selects a backend. In `facioc`,
  `main` maps the explicit target string to an enum with `jh::meta::lookup_map`, then composes the backend and writer in
  that enum branch. Reject missing and unknown targets; do not implicitly select SUBLEQ.
- Each backend's `pipeline.hpp` includes its own artifact-writer header and declares a capitalized `using Writer = ...`
  in that backend namespace. The CLI includes only enabled backend pipelines and uses their `Writer` aliases. CMake's
  backend list defaults to every supported backend; an explicitly empty list or unknown name is an error. Configure
  only selected backend targets, their adapters and their third-party dependencies. Keep the compiler language core
  buildable without a CLI backend, and keep Native Runtime JSON as an independent dependency. Share the native Release
  optimization policy across Compiler and Runner through `FACIO_NATIVE_RELEASE_OPTIMIZATION` rather than adding a second
  toolkit flag set.
- STL and JH-Toolkit form the Foundation Layer and may enter core contracts. Keep other third-party libraries in the
  implementations or platform adapters that need them; do not expose their proprietary types through public contracts.
- For an aggregate intended to remain trivial, initialize either none of its members or all of them, both in member
  declarations and at construction sites. With no explicit member initializers, each member follows its own default
  initialization. Never provide a partial member initializer list. When a known zero value is required,
  value-initialize the whole object with `{}` at the use site. Verify types that must
  satisfy JH-Toolkit's `jh::pod::pod_like` with static assertions; do not change type semantics to silence an analyzer.
- Preserve source semantics in AST. Perform analysis, optimization, and lowering in IR, with explicit input, output, and
  error contracts at each stage.
- Before changing `consteval`, constant expressions, or aggregate constants, read the
  mandatory [Consteval pipeline contract](docs/architecture.md#consteval-pipeline-contract). Compile-time functions and
  runtime procedures share AST → High IR → Mid IR language semantics. Keep the order Mid IR Optimization →
  Verification → Consteval Execution → Constant Materialization → Mid IR Simplification → selected backend. Interpret
  Mid IR directly for compile-time execution; only runtime-reachable logic enters the SUBLEQ Op IR. Do not duplicate
  AST, High IR, or Consteval IR interpretation or put compile-time function bodies into Runtime images. Semantic
  Analysis may evaluate simple constants needed to construct types. Update the architecture document and stage-boundary
  tests when changing the composition root.
- Before changing templates, read the mandatory
  [private template prerequisite protocol](docs/architecture.md#private-template-prerequisite-protocol). The
  Dependent Graph is metadata, not another IR or evaluator. Use prerequisite-only private Mid IR with the existing
  MidExecutor, select one candidate, then complete concrete High IR before producing public Mid IR. Keep all dependent
  nodes and candidate-specific metadata out of the TargetBackend Port.
- Runtime executes only SUBLEQ. Its ProgramLoader, Executor, and HostExchange Ports separate load/reset,
  execution/state, and host interaction. Native and WASM compose the same Machine through these Ports. Preserve signed
  32-bit Cells, modulo-2^32 wraparound, complete instruction fetch before writes, dynamic address checks, versioned
  negative branch targets, and bounded instruction budgets.
- Keep Machine, CPU Memory, state, I/O, events, and the WASM Bridge header-only. Native and WASM each use one `main.cpp`
  translation unit; each TDD executable has one test entry. Do not restore a Runtime static library, split Machine into
  CPP files, or add `inline` mechanically for multiple translation units. WASM Guest Memory uses JH-Toolkit
  `runtime_arr<uint32_t, pmr>` bound to fixed storage; Load, Run, and Reset must not grow or relocate it.
  Follow [WASM Runner](runtime/README.md) for capacity, lifetime, and Debug/Release builds. Keep measurements only in
  the [repository benchmark](tests/perf/README.md) and [example benchmark](examples/docs/benchmark.md).
- Generate the delivered Breakout JSON with the real compiler. Small handwritten Program Images are acceptable for
  isolated Runtime tests.

## Development workflow

- When a design or safety concern is raised, identify the underlying invariant and inspect the relevant call chain
  before editing. Check the applicable formal contract in its owning directory, record the concrete deviation, and verify the
  correction.
- For a known Runner architecture mismatch, complete the change first, then validate the resulting compile commands,
  machine behavior, and browser result. An audit of the old design does not validate the replacement.
- Resource ownership follows “the acquirer releases within the same lifetime.” Resources include files, memory, handles,
  locks, temporary files, child processes, and third-party state. Identify the owner, lifetime, normal cleanup, and
  failure cleanup for every acquisition. Review creation, switching, interruption, and repeated calls. Manage Flex `yy`
  buffers and scanner state as one resource set. A smart pointer alone does not prove correct ownership.
- Before declaring `noexcept` or returning `expected`, inspect third-party exceptions, process termination, bounds, and
  integer conversions. Convert predictable failures to explicit error codes; do not let `noexcept` terminate
  unexpectedly or hide failures in a broad catch.
- The compiler front end includes scanning, parsing, and AST construction. Name Ports by responsibility, such as Scanner
  and Parser. Give Tokens, AST, semantic results, and each IR distinct contracts. Avoid a single “Frontend” interface
  that obscures those boundaries or empty stages that exist only to show layers.
- Declare Flex/Bison generated headers as CMake target files and add the generated directory to include paths.
  Handwritten C++ must not depend on generated global token constants. The generated Parser and tokens live in
  `facio::compiler::adapters::generated`.
- Work from current formal contracts and validated boundaries. Do not add abstractions or dependencies without a use
  case. When changing a contract, check compatibility across Compiler, Runtime, Program Image, tests, and formal
  documentation. Prefer Concepts, duck typing, and static composition for replaceable implementations.
- For declarations split between `.hpp` and `.cpp`, put applicable `[[nodiscard]]`, `[[maybe_unused]]`, and member
  `static` on the header declaration. Annotate a definition only when its declaration is local to the `.cpp`. Decide
  whether a result must be checked, an unused entity must remain, or a member needs object state. Do not use
  `[[maybe_unused]]` to hide removable code.
- Add tests for changed semantic boundaries, especially address errors, overflow, self-modifying code, budgets and
  resume, AST fidelity, effect preservation, and Native/WASM consistency.
- Return predictable core failures as `jh::meta::expected<Value, ErrorEnum>`. Keep execution status distinct from
  execution errors; an invalid address is an error, not a normal status. Convert unavoidable exceptions at boundaries to
  error codes or explicit CLI errors.
- A compile-time evaluation result that needs both an error code and SourceOrigin must choose exactly one branch: a
  value or a structured error. Success must not retain an out-parameter diagnostic, global side channel, or stale error.
  JH-Toolkit's `jh::meta::expected` accepts only enum errors; use a closed alternative result at this boundary, and test
  that only the selected branch can be read.
- Use JH-Toolkit tiny-test for unit and composed tests. Keep independent semantics in independent cases; do not abort an
  entire suite at its first failure with `assert`.
- Name each test file, case and BDD scenario for the behavior it actually checks. Keep isolated stage contracts in unit
  tests, cross-stage and cross-target behavior in composed tests, observable product scenarios in BDD, direct VM checks
  in Node, and browser interaction in Showcase Playwright. Move a case when its primary assertion belongs to another
  suite; do not preserve review codes or temporary phase names as permanent test identities.
- Write red-green TDD expectations from the language contract. A valid FacIO program must be asserted to compile and
  execute correctly; an invalid program must be asserted to produce its actual required diagnostic. Never make a valid
  case green by expecting `unsupported_feature`, adding an intentional source rejection, or weakening the assertion.
  Keep an unmet valid case red while implementing its behavior step by step, and update the checklist only after the
  contractual result passes. Do not invent labels such as "Protective Gate" to recast unfinished behavior, a failing
  test, or an incorrect result as an architectural decision. Report the observed result and unmet contract plainly.
- Configure local builds through CMake Presets, with separate Compiler and Runtime builds. Claim a build or test passed
  only after its actual target exists and ran.
- The `showcase/` Web Host uses TypeScript and React. Use Playwright only for Breakout page interaction at Vite and
  nested `dist/index.html` entries. Test WASM machine behavior, images, budgets, and Native/WASM state directly under
  `tests/wasm-node/` with Node. Build WASM before Showcase; do not open source `showcase/index.html` as a built
  artifact.
- When a development task has a Markdown checklist, read progress with HowDone and update leaf tasks according to
  todo-checkbox rules. A completion mark needs implementation and verification evidence.
- Give each detailed contract one owning document: source behavior in `docs/language-spec.md`, rationale in
  `docs/language-design.md`, mandatory public Mid IR optimization in `docs/optimization-contract.md`, composition and
  ownership in `docs/architecture.md`, machine ABI in `machine-spec/README.md`, and commands in `BUILD.md`. Other
  documents should link to that owner with only the context they need. Read prose against implementation and tests;
  correct stale claims, contradictions, vague assertions, repeated explanations, and empty rhetoric. Keep a negative
  contrast when it distinguishes a real alternative; delete an empty contrast and its preceding clause if both merely
  state the obvious. Use timeless negation for a standing rule instead of “no more” or “not again.” These editorial
  rules apply to project documentation, including product design; only the branding introduction in
  `README.md` is exempt.
- Follow [CONTRIBUTING.md](CONTRIBUTING.md) for commit message format. The public `main` history starts with one orphan
  initial commit. The maintainer will publish the branch with GitHub Desktop; do not push or publish from this workspace.
