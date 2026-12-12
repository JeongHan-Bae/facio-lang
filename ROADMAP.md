# Development roadmap

FacIO is under active development.
The [language specification](docs/language-spec.md) defines current behavior; source syntax and semantics may change without forward or backward compatibility.
Checked items below have shipped and been verified.
Unchecked items are candidates, with no release date or implementation commitment.
HowDone progress measures these listed items, not overall product readiness.

## Available now

- [x] Compile FacIO source to target-independent, verified Mid IR through the language core.
- [x] Select the SUBLEQ backend explicitly and write a versioned Program Image.
- [x] Run conforming images on the independent Native and WASM `subleq-vm` with bounded host requests.
- [x] Provide a playable Breakout Showcase compiled from FacIO source.
- GNU89 backend
  - [x] Define a callable state-machine interface for host-provided storage, input, output and bounded transitions.
  - [x] Emit GNU89 code preserving FacIO Int32, value, trap and publication semantics.
  - [x] Verify generated C and host-boundary behavior under GCC at O0 and O3.
- Public Mid IR optimization
  - [x] Materialize compile-time constants, fold proven scalar expressions and indexes, and simplify stable aggregate projections before backend export.
  - [x] Remove proven trap-free dead stores and redundant local default-zero writes while preserving faults and source origins.
  - [x] Borrow stable read-only call sources and retain snapshots when writes, input relatching or uncertain paths can invalidate them.

## Candidate toolchain products

- LLVM IR backend
  - [ ] Define target data-layout and host-binding rules for LLVM-supported targets.
  - [ ] Emit LLVM IR from the public Mid IR and preserve FacIO's source-level semantics.
  - [ ] Compare behavior across selected LLVM targets and the current semantic reference.
- Standalone static analyzer
  - [ ] Define its source diagnostics and public interface independently of program-image generation.
  - [ ] Compose the Scanner, Parser, AST and semantic binding stages as an analyzer product.
  - [ ] Verify diagnostics on valid and invalid FacIO sources without selecting a backend.

Each additional backend would recompile the source for its target and expose bounded host requests; host storage and I/O remain explicit.
LLVM IR alone is not a portable executable.
Runtime cost and resource limits may differ between targets, while conforming source-level computation must agree.

## Planned language and analysis package

The following features are planned together for a future version; no release date is set.

- Nominal `enum` types
  - [ ] Define distinct enum identities and explicit conversions in both directions between an enum and `int`.
  - [ ] Reject implicit enum/int conversions, enum arithmetic as `int`, and direct comparisons between different enum types.
- Exhaustive `switch`
  - [ ] Accept only an enum control expression and cases belonging to that exact enum type.
  - [ ] Diagnose duplicate cases and missing enum members at compile time.
- Equality-based path analysis
  - [ ] Derive local facts from `a == b`, `a == 10`, and enum-member equality or inequality in the corresponding branch.
  - [ ] Invalidate facts when a depended-on object changes and retain only facts shared by all reachable predecessors at a merge.
  - [ ] Use the facts for constant propagation, equality reasoning, redundant and unreachable branch removal, and branch-aware storage analysis across `if`, `else if`, and `switch`.

The first analysis stage covers equality and inequality only.
Range inference, complex predicates, and cross-procedure relations remain separate future work.
Current lifecycle, constant, and loop-admission checks do not infer facts from branch predicates; they keep cases that
cannot be proved independently.

## Candidate language-core optimizations

- Broader value propagation
  - [ ] Extend value-version proofs through additional immutable-copy and control-flow cases without dropping faults or host events.
- Physical copy elision
  - [ ] Identify storage reuse that preserves independent by-value behavior after later writes.
  - [ ] Verify the same values, traps and publications before and after elision.

FacIO specifies value behavior, not a required number of machine copy instructions.
Floating-point syntax and semantics are not planned at present; the current Breakout example uses integer fixed-point values with an explicit scale.

## Candidate backend optimizations

- GNU89 control-flow cleanup
  - [ ] Remove transparent jumps left by eliminated stores when the target is the next executable block.
  - [ ] Verify that the generated C keeps the same values, faults, publication events and budget-resume behavior at O0 and O3.

## Possible repository organization

- Dedicated GitHub organization
  - [ ] Decide whether to move the FacIO repository to a dedicated organization.
  - [ ] If approved, migrate the repository and update its published links and workflows.
- Independent `subleq-vm` repository
  - [ ] Decide whether to split the VM after the FacIO repository move.
  - [ ] If approved, separate its source, build and release workflow.
  - [ ] Preserve and test the Program Image and VM ABI as a cross-project contract.
