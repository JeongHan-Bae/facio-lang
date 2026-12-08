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

## Candidate toolchain products

- GNU C89 backend
  - [ ] Define a callable state-machine interface for host-provided storage, input, output and bounded transitions.
  - [ ] Emit GNU C89 code while preserving FacIO Int32, value, trap and publication semantics.
  - [ ] Verify the generated program against current language and host-boundary cases on a compatible C toolchain.
- LLVM IR backend
  - [ ] Define target data-layout and host-binding rules for LLVM-supported targets.
  - [ ] Emit LLVM IR from the public Mid IR and preserve FacIO's source-level semantics.
  - [ ] Compare behavior across selected LLVM targets and the current semantic reference.
- Standalone static analyzer
  - [ ] Define its source diagnostics and public interface independently of program-image generation.
  - [ ] Compose the Scanner, Parser, AST and semantic binding stages as an analyzer product.
  - [ ] Verify diagnostics on valid and invalid FacIO sources without selecting a backend.

Every new backend would recompile the source for its target and expose bounded host requests; host storage and I/O remain explicit.
LLVM IR alone is not a portable executable.
Runtime cost and resource limits may differ between targets, while conforming source-level computation must agree.

## Candidate language-core optimizations

- Redundant default-zero writes
  - [ ] Prove a complete first overwrite before every observable use on every reachable path.
  - [ ] Omit the physical zero write only when that proof preserves default-initialization behavior.
- Constant propagation and folding
  - [ ] Extend value proofs through immutable copies and pure expressions without dropping faults or host events.
  - [ ] Keep an inferred value distinct from a source `const` and from template-argument eligibility.
- Physical copy elision
  - [ ] Identify storage reuse that preserves independent by-value behavior after later writes.
  - [ ] Verify the same values, traps and publications before and after elision.

FacIO specifies value behavior, not a required number of machine copy instructions.
Floating-point syntax and semantics are not planned at present; the current Breakout example uses integer fixed-point values with an explicit scale.

## Possible repository organization

- Dedicated GitHub organization
  - [ ] Decide whether to move the FacIO repository to a dedicated organization.
  - [ ] If approved, migrate the repository and update its published links and workflows.
- Independent `subleq-vm` repository
  - [ ] Decide whether to split the VM after the FacIO repository move.
  - [ ] If approved, separate its source, build and release workflow.
  - [ ] Preserve and test the Program Image and VM ABI as a cross-project contract.
