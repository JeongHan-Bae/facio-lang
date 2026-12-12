# FacIO Language Optimization Contract

This document defines target-independent postconditions of the final public Mid IR produced by the FacIO language core.
The [language specification](language-spec.md) defines source syntax and observable behavior. A successful `compile()`
returns Mid IR that already satisfies this contract before any TargetBackend Port receives it. Correct runtime output
alone does not establish conformance to a mandatory Mid IR optimization.

## One public pipeline

Every successful compilation uses the same language-core optimization and verification pipeline.
The language core has no performance optimization level or `-O` switch. Resource limits for compile-time execution and
template expansion remain separate options. A backend may offer its own target-specific optimization
settings, but cannot restore work that this contract requires the public Mid IR to remove.
Instruction budgets, physical addresses, machine code and wall-clock time are target
properties; they are not required to be identical across targets.

Assess each rule against the bound source program before a redundant copy is introduced.
The final exported Mid IR must satisfy the corresponding postcondition.

| Proven precondition | Required public Mid IR result |
| --- | --- |
| A runtime body is unreachable from the entry through all control, call and resume edges. | Remove its executable instructions and procedure body. Retain source identity needed for diagnostics. |
| A stable aggregate is only projected to a field or checked element. | Read the final subobject directly; do not materialize or copy the entire aggregate for that read. Evaluate a dynamic index once and retain its bounds fault and source origin. |
| A known constant element is selected by a known index. | Fold the scalar result while preserving any earlier required evaluation or fault. |
| A scalar expression has known operands and no required evaluation effect. | Fold its Int32 or boolean result after Consteval materialization, including arithmetic used as an aggregate index. Preserve wraparound and truncating division semantics. |
| A division or remainder right operand is proven nonzero for the current value version. | Remove that operation's zero check in final public Mid IR and target output. Evaluate the left operand, then the right operand, retaining their independent faults and source origins. |
| An explicitly initialized local `const` has an evaluated scalar or aggregate value. | Carry its value through language-core constant analysis without allocating permanent target storage. Direct scalar reads and constant aggregate projections retain the same facts after each refresh. |
| A caller-private local has an unchanged live instance, a provably separate output path, and a read-only value formal. | Reuse the original value version across the call, including suspension; eliminate the whole-object preparation and formal copies. |
| A capture source remains valid on every path to each dependent read, including input-latch and resume edges. | Reuse that version or an equivalent stable representation. |
| A later write, input relatch, dynamic overlap, or instance end may invalidate a source before a read. | Preserve the call-time value with a snapshot or another already stable version. Accept the legal source program. |
| A local default zero is never read before a complete definition or scope exit. | Omit that redundant zero write after a checked proof. |
| A trap-free local store has no observable read on any successor path. | Remove the dead store without changing faults, events, or source diagnostics. |
| A wrapper scope has no binding, initialization, or distinct control role. | Remove its redundant runtime entry while preserving child lifetimes and resume targets. |

The compiler need not solve arbitrary predicates. A case satisfying a stated, finite
precondition cannot be classified as unknown because an analysis was omitted, an
implementation is incomplete, or a target requests less optimization. When a snapshot
remains, the analysis must identify the concrete uncertainty or invalidating event.

## Ordered arithmetic facts

Known value and fault freedom are separate facts. For `L / R` and `L % R`, the
language core evaluates `L` first and `R` second. The operation can fault if `L`
faults, if `R` faults after `L` succeeds, or if the completed `R` may be zero.
A known nonzero divisor removes only the final zero risk. A known zero divisor
still faults at the operation's source location, after any earlier operand fault.
A projected operand may have a known value while evaluating its enclosing aggregate
can still fault. The final verifier accepts that pair of facts only when the
projection analysis reproduces the value and fault; execution retains the inner
fault before using the known result.
Logical `&&` and `||` retain their short-circuit paths; an unexecuted right
operand cannot introduce a fault.

Two known scalar operands are folded when their evaluation has no required
effect. This applies equally to literals, explicit constants and materialized
Consteval results, and to arithmetic inside a constant aggregate index.
Runtime propagation does not make a value eligible as a source-level template
argument or `const` declaration. A mutable value is treated as known only for
a proven reaching version; declaration count or source position alone is not
a version proof. Removing a dead write can make a previously unknown local
constant. The public simplification therefore refreshes dependent value, place
and statement fault facts after definition-changing passes, then repeats
projection, reachability and dead-store cleanup within a finite bound until
their facts are stable. The final verifier rejects a claimed safe divisor whose
completed value cannot be independently justified.
Convergence also requires each dependent pass to consume facts produced by the
preceding pass. A scalar constant discovered after projection must receive another
projection pass before the compiler declares the final Mid IR stable.
When a proven nonzero operand may fault during evaluation, a target must execute
that operand first, preserve its fault and source origin, and omit only the
outer operation's redundant zero check. SUBLEQ may then pass the completed
known value through a target-local scalar definition checked by its Op verifier.
This refresh includes the minimum signed Int32 literal and recomputes fault facts
of record and array constructors from their evaluated children. An enclosing
constructor cannot retain a stale fault after its only risky child is proved safe.
An evaluated aggregate literal needs no symbol name for a known scalar projection:
`[2][0]` and `P { n: 2 }.n` carry the same value fact as a named constant,
subject to the same evaluation and fault conditions.
For array repetition, the final verifier requires a concrete count equal to the
declared array length before any target receives the Mid IR.

## Runtime procedure argument bindings

Source-level ordinary arguments retain by-value semantics. In final public Mid IR, each
call has one authoritative binding for each ordinary formal, ordered as in source. A
binding is either `snapshot(value)` or `borrow(source, version, lifetime)`. An `into`
actual remains a separately bound write-only destination. A call may mix these modes.
Source expressions kept for diagnostics are never an alternative executable argument
list.

`snapshot` captures an independent value at the argument's source position. A writable
formal needs this independent value. `borrow` is allowed only for an effectively
read-only formal and a proven stable source. Its source instance, frozen field and index
path, capture point, value version and lifetime must be recoverable from the binding
and public graph. A call entered again, including from a loop, captures a new binding.
Suspension and budget exhaustion retain the current binding.

Arguments are processed left to right. A potentially faulting expression or path must
still be evaluated at its original position even if the formal is never read. A dynamic
index is evaluated and checked once, then frozen. Output-overlap checks occur only after
all argument processing succeeds. If `into` expansion introduces a preparation call,
the binding's proof must trace to the original actual; borrowing a copied preparation
temporary does not satisfy the reuse rule.

For a read-only ordinary argument such as `pick(a[index], output)`, a successful
source-position bounds check leaves a concrete selected element. If that element remains
live and no overlapping write or input relatch can change its value before the last
dependent read, the final call borrows the original element through the frozen index.
The possibility of a bounds fault before the call does not justify an aggregate snapshot
on the successful path. A possible overlapping write before that read still requires a
call-time value snapshot or an equivalent preserved old value.

The public optimizer makes the binding choice. The final verifier independently checks
formal identity and type, read-only authority, capture dominance, frozen selectors,
source lifetime and value-version stability across every relevant control, call, return,
suspension and input-latch edge. Invalid exported borrows are internal IR errors. A
backend does not choose between borrow and snapshot. When all calls borrow a formal,
the target must not allocate a dedicated whole-object copy slot for it.
For a dynamic indexed borrow, its source-position check and final borrowed place
must have the same root, path prefix and frozen selector. The checked path must
dominate the borrow, and the selector cannot be overwritten between check and use.
Checks retain the source argument order, so an earlier bounds failure cannot be
replaced by a later argument's fault. A known immutable selector may be used
directly without a generated freeze slot. A read-only source check does not grant
write permission to an `into` destination.
Generated preparation writes and place checks record their owning argument index.
Each final ordinary binding also records its original source argument index. This
index may differ from the compact binding index when an earlier `into` actual has
been removed. Check ordering uses original indices; formal matching uses binding
indices.
The final verifier checks those indices in execution order and validates dynamic
source checks for both borrowed and snapshotted arguments. Parentheses may change
source intervals but never the argument order.

## Acceptance

Language-core tests inspect the final public Mid IR without linking a backend. They
assert the required absence of aggregate copies, unreachable bodies, redundant stores
and whole-object formal copies, as well as retained checks and first-fault order.
Execution tests compare values, frames, faults and resume behavior under multiple
budgets. Target tests then verify that each backend consumes the same binding decisions.
