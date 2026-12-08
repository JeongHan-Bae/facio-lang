# FacIO language design

FacIO uses statically analyzable storage, whole values, structured I/O, deterministic Int32 arithmetic and compile-time
computation.

FacIO is designed as a tenant of an embedded or virtual host. Host code written in another language or assembly
provisions its declared storage, supplies input, invokes state transitions, receives output and control events, and
owns the lifecycle. FacIO source has no operating-system calls or clock and does not schedule its own execution. Its
arithmetic and state transitions are defined by the language contract.

## Static resource model

Fixed-size arrays and named aggregates make object sizes known during compilation. Types and operations are checked
before execution. Runtime procedures form an acyclic call graph, so a call cannot require an unbounded stack of
recursive frames. The source language exposes no pointer or arbitrary-address operation and provides no runtime heap
allocation. Whole-value struct and array operations make copying and mutation boundaries explicit.

Declaration placement does not define the global dependency graph or storage layout. FacIO collects top-level names
and signatures before resolving bodies, so a procedure may use a later global, type or callable. Each Block keeps a
declaration region before its executable statements. Local initializers run in declaration order, and each local name
becomes visible only from its declaration to the end of that Block.

Every ordinary object starts with a complete typed value. Omitting an initializer or using `{}` recursively chooses
zero or false for its entire shape. A nonempty aggregate initializer instead supplies every member explicitly. This
keeps zero initialization a source-level rule: the language core completes values before a target sees them, so target
code does not have to guess how to fill a missing field.

FacIO's signed Int32 arithmetic permits fixed-point conventions with an explicit scale.
The current language has no floating-point type; the [roadmap](../ROADMAP.md) records the present planning status.

Object sizes and the nonrecursive call graph make a program's state storage requirements analyzable. A `while` loop
may require an unbounded total number of steps, but execution advances only during host requests. The current
SUBLEQ VM limits each `run` call by an instruction budget and returns control on that boundary or a control event.
`present()`, `yield()` and `wait_input()` provide explicit suspension events. An infinite loop requires repeated host
requests; the state machine does not advance between them.

## Value semantics and optimization

Assignment and by-value parameters produce independent values. A backend may avoid a physical copy or reuse storage
only when later writes, traps and publications remain observationally equivalent. A mutable object does not become a
source `const` merely because analysis proves its value at one point.

Ordinary objects have a defined recursive default value. An implementation may omit a physical zero write only after
proving a complete overwrite before every observable use on every relevant path. Host and VM allocations, including
Program Image loading and published-frame storage, are separate from the source language's static object model.
Checked indexes and the absence of source pointers constrain source-level memory access; backend and host
implementations can still fail.
The [roadmap](../ROADMAP.md#possible-language-core-optimizations) records candidate optimizations.

## Structured communication

FacIO permits one optional `input` root and one optional `output` root per program. Each is a complete typed value:
`int`, `bool`, a named struct or a fixed array of supported values. A complete input version becomes visible at a
defined execution boundary. The program may change individual output fields, while `present()` publishes the complete
current output value and retains fields that were not changed. These are language-level program-boundary rules checked
during AST → Semantic AST binding. A target ABI decides how values are laid out, transported, latched and copied; a
host that transmits partial updates must merge them into complete input values before they become visible.

The [language specification](language-spec.md) defines these I/O semantics. The
[SUBLEQ Program Image ABI](../machine-spec/README.md) defines one transport for them.

An `into` parameter names a caller-owned output location while ordinary parameters snapshot values. The caller binds
and checks each output place before entering the procedure, then the procedure writes it at the assignment statement.
This makes computation reusable when only the storage destination differs, without giving the procedure general
pointers or mutable aliases. The exactly-once rule makes normal returns explicit; publication and traps still expose
already committed writes according to their source order. An early `return;` exits the procedure rather than the
whole program.

## Compile-time computation

`consteval function` evaluates work with known inputs in the compiler and materializes static values such as lookup
tables and configuration aggregates.

Value templates specialize named structs, runtime procedures and compile-time functions using explicit, eligible
value arguments. `requires` selects among same-signature candidates; it does not introduce overloads or declaration
order priority. Template values are resolved when an instance is demanded. A private dependency graph records the
unresolved prerequisites, while the existing Mid IR evaluator performs the actual compile-time arithmetic. This
keeps template choice, concrete layouts and compile-time computation inside the language core. A backend receives
only complete types and ordinary Mid IR operations.

Compile-time execution and runtime procedures share the language's AST → High IR → Mid IR semantics.
The [architecture](architecture.md#consteval-pipeline-contract) defines where the compiler executes and verifies
Consteval; the [acceptance matrix](../tests/consteval-acceptance.md) records observable checks.

## Targets and independent products

The language core produces simplified Mid IR. The shipped SUBLEQ backend translates it to a machine with one
instruction form. That translation demonstrates the expressibility of the current language semantics on a restricted
virtual machine; it is not a performance guarantee. The [architecture](architecture.md#target-independent-semantics-and-backend-boundary)
defines the backend port, and the [machine ABI](../machine-spec/README.md) defines the current image and VM.
