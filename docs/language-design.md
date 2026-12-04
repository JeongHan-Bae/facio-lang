# Why FacIO exists

FacIO is a statically typed, statically allocated programming language for embedded systems, virtual hardware,
deterministic simulation, and other environments with explicit resource and communication boundaries.

Its language model favors analyzable storage, whole-value ownership, structured input and output, deterministic Int32
arithmetic, and compile-time computation. These choices belong to FacIO. They do not follow from the instruction set of
its current target.

## Name and identity

The home page uses **facIO** as a styled wordmark; **FacIO** remains the language name in prose. Latin *facio* means “I
do” or “I make.” The capital **IO** points to the language's explicit input and output. *Facta non verba.* (“deeds, not
words”) is the project's engineering motto. *Better than Strings.* is its slogan for computing with typed structures
instead of treating text as the default data carrier.

**Static Resources. Structured I/O. Target-independent Computation.** states the technical identity behind both phrases:
storage can be analyzed, communication uses declared values, and source semantics are independent of the implemented
SUBLEQ target.

## Static resource model

Fixed-size arrays and named aggregates make object sizes known during compilation. Types and operations are checked
before execution. Runtime procedures form an acyclic call graph, so a call cannot require an unbounded stack of
recursive frames. The source language exposes no pointer or arbitrary-address operation and provides no runtime heap
allocation. Whole-value struct and array operations make copying and mutation boundaries explicit.

Character and string types are deliberately outside this structured-data model. Dynamic allocation and recursive calls
are prohibited by design. These are language constraints, not promises to add general-purpose features later. Other
choices in the current syntax, such as using `while` rather than `for` and distinguishing result-free runtime procedures
from result-bearing compile-time functions, are specified for the current language; this document does not declare every
such choice permanent.

**Static resource allocation does not imply statically bounded execution time.** Data-dependent loops can run for an
unbounded number of iterations, programs can continuously publish state, and `wait_input()` can suspend for an external
event. A target runtime may enforce an instruction budget per call without claiming a bound on an entire program.

## Structured communication

FacIO declares host-visible `input` and `output` values as typed scalars and fixed aggregates. A complete input version
is presented at a defined execution boundary; `present()` publishes a complete output state. The language defines what
the program can observe and publish. A target ABI decides how values are laid out, transported, latched, and copied.

This model is useful for memory-mapped devices, simulator state, control systems, and virtual hardware interfaces.
The [language specification](language-spec.md) defines the source semantics; the
current [SUBLEQ Program Image ABI](machine-abi.md) is one implementation of that interface.

## Compile-time computation

`consteval function` evaluates deterministic work with known inputs in the compiler and materializes its result as a
static value. This supports lookup tables, configuration aggregates, and precomputed mathematical data without runtime
allocation or initialization algorithms. The feature remains meaningful on targets with native multiplication, division,
or other rich instructions.

Compile-time execution and runtime procedures share the language's AST → High IR → Mid IR semantics.
The [architecture](architecture.md#consteval-pipeline-contract) defines where the compiler executes and verifies
Consteval; the [acceptance matrix](consteval-acceptance.md) records observable checks.

## Targets and independent products

FacIO program semantics are independent of a target instruction set. The language core produces simplified Mid IR; the
implemented SUBLEQ backend lowers that result through its own Op IR to a Program Image. Another target could use its own
lower IR or generate an artifact directly from Mid IR, while preserving source semantics. This is an architectural
extension point; SUBLEQ is the only shipped backend.

`subleq-vm` is independently specified virtual hardware. It accepts a conforming Program Image from `facioc` or another
producer. FacIO likewise need not be defined by this VM: the Program Image is their connection for the current SUBLEQ
target. The VM's 32-bit cells, instruction triples, negative control targets, memory capacity, and host transport
are [target ABI](machine-abi.md) facts, not FacIO syntax.

Breakout is an end-to-end application that exercises aggregate state, integer geometry, compile-time tables, structured
I/O, suspension, and browser rendering. Its [game rules and evidence](breakout.md) demonstrate the toolchain; they do
not define the language's application scope.
