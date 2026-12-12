# FacIO Language Specification

FacIO is a statically typed, statically allocated programming language designed for embedded systems, virtual hardware,
and resource-constrained computational environments. It defines target-independent program semantics, whole-value data,
structured I/O, and compile-time computation. [Language design](language-design.md) explains these choices; this
document defines syntax and observable behavior.

SUBLEQ and GNU89 are implemented compilation targets. [subleq-vm](../machine-spec/README.md) executes the SUBLEQ Program Image.
The [compiler architecture](architecture.md) describes the implementation. The
[language optimization contract](optimization-contract.md) defines mandatory properties of the public Mid IR.

## 1. Language scope

FacIO expresses stateful computation with statically analyzable storage and explicit communication boundaries. It
provides Int32 and boolean scalars, named aggregates, fixed-size arrays, structured control flow, nonrecursive runtime
procedures, compile-time functions, and typed external input and output. A target implementation must preserve these
source semantics.

Dynamic allocation, pointer access, recursive calls, character or string types, and operating-system calls are outside
the source language. Host interaction uses the declared input/output roots and control operations. Data-dependent loops
and external waits remain possible, so execution time is not statically bounded. The current grammar has no
floating-point or `do ... while` form.

## 2. Lexical rules

- Source is UTF-8. Keywords, identifiers and operators use ASCII and are case-sensitive. ASCII spaces, tabs, carriage
  returns and newlines separate tokens. `//` starts a line comment; strings and block comments are unsupported.
- An identifier matches `[A-Za-z_][A-Za-z0-9_]*`. The scanner first matches the complete identifier spelling, then
  looks it up in the reserved-word table. A reserved word cannot be a user-declared name in any scope, including a
  struct field, parameter, template value formal, local variable, type or callable. Its spelling cannot be shadowed.
  A longer spelling such as `into_value` remains an ordinary identifier. A decimal integer token matches
  `0|[1-9][0-9]*`; there is no octal, hexadecimal or digit separator. A minus sign is always a separate unary operator.
- Scanning uses longest match. `<=`, `>=`, `==`, `!=`, `&&`, `||`, `+=` and `-=` are single tokens. A lone `&` or `|` is
  a lexical error.
- The reserved words are `int`, `bool`, `const`, `input`, `output`, `struct`, `procedure`, `consteval`, `function`,
  `into`, `template`, `requires`,
  `if`, `else`, `while`, `for`, `return`, `break`, `continue`, `unpack`, `true`, `false`, `present`, `yield`, `halt`,
  `wait_input` and `trap`. The five intrinsic call names are reserved even in a declaration that does not call them.
  Newlines do not terminate statements; required semicolons are explicit.

## 3. Grammar

In this EBNF, `{ X }` repeats zero or more times, `[ X ]` is optional, `|` selects an alternative, quoted text is a
literal token, and `IDENT` and `DECIMAL` are lexer tokens. The productions below describe the current single-file
language.

```ebnf
program          = { top_level_decl }, { statement }, EOF ;
top_level_decl   = global_item | procedure_def | template_def ;

global_item      = constant_decl | struct_def | variable_decl | host_decl
                 | consteval_function ;
struct_def       = 'struct', IDENT, '{', field_decl, { field_decl }, '}', ';' ;
field_decl       = type, IDENT, [ array_extent ], ';' ;
host_decl        = 'input', type, IDENT, [ array_extent ], ';'
                 | 'output', type, IDENT,
                   [ array_extent ], [ initializer ], ';' ;
variable_decl    = type, IDENT, [ array_extent ], [ initializer ], ';' ;
constant_decl    = 'const', type, IDENT, [ array_extent ], '=', expression, ';' ;
type             = 'int' | 'bool' | IDENT | template_id ;
array_extent     = '[', expression, ']' ;
initializer      = '=', expression ;

procedure_def    = 'procedure', IDENT, '(', [ parameters ], ')', block ;
consteval_function = 'consteval', 'function', type, [ array_extent ], IDENT,
                   '(', [ value_parameters ], ')', block ;
template_def     = 'template', '<', value_parameter, { ',', value_parameter }, '>',
                   [ 'requires', expression ],
                   ( struct_def | procedure_def | consteval_function ) ;
value_parameter  = type, IDENT, [ array_extent ] ;
template_id      = IDENT, '<', template_argument, { ',', template_argument }, '>' ;
template_argument = expression ;
parameters       = parameter, { ',', parameter } ;
value_parameters = value_formal, { ',', value_formal } ;
value_formal     = [ 'const' ], type, IDENT, [ array_extent ] ;
parameter        = value_formal | 'into', type, IDENT, [ array_extent ] ;
block            = '{', { local_decl }, { statement }, '}' ;
local_decl       = variable_decl | constant_decl ;

statement        = assignment, ';'
                 | parallel_assignment, ';'
                 | unpack_stmt, ';'
                 | procedure_call, ';'
                 | intrinsic_call, ';'
                 | if_stmt
                 | while_stmt
                 | for_stmt
                 | 'return', ';'
                 | 'return', expression, ';'
                 | 'break', ';'
                 | 'continue', ';'
                 | block ;
assignment       = lvalue, ( '=' | '+=' | '-=' ), expression ;
parallel_assignment = '(', lvalue, ',', lvalue, { ',', lvalue }, ')',
                      '=', '(', expression, ',', expression,
                      { ',', expression }, ')' ;
unpack_stmt      = 'unpack', '{', field_binding,
                   { ',', field_binding }, '}', '=', expression ;
field_binding    = IDENT, ':', lvalue ;
lvalue           = IDENT, { '.', IDENT | '[', expression, ']' } ;
procedure_call   = ( IDENT | template_id ), '(', [ arguments ], ')' ;
arguments        = expression, { ',', expression } ;
intrinsic_call   = ( 'present' | 'yield' | 'halt'
                   | 'wait_input' | 'trap' ), '(', ')' ;
if_init          = type, IDENT, [ array_extent ], '=', expression ;
for_decl         = type, IDENT, [ array_extent ], [ '=', expression ] ;
if_stmt          = 'if', '(', [ if_init, ';' ], expression, ')', block,
                   [ 'else', ( block | if_stmt ) ] ;
while_stmt       = 'while', '(', expression, ')', block ;
for_stmt         = 'for', '(', for_decl, ';', expression, ';', assignment, ')', block ;

expression       = logical_or ;
logical_or       = logical_and, { '||', logical_and } ;
logical_and      = equality, { '&&', equality } ;
equality         = relation, [ ( '==' | '!=' ), relation ] ;
relation         = additive, [ ( '<' | '<=' | '>' | '>=' ), additive ] ;
additive         = multiplicative, { ( '+' | '-' ), multiplicative } ;
multiplicative   = unary, { ( '*' | '/' | '%' ), unary } ;
unary            = ( '!' | '-' ), unary | postfix ;
postfix          = primary, { '.', IDENT | '[', expression, ']' } ;
primary          = DECIMAL | 'true' | 'false' | IDENT | call_expression
                 | record_literal | array_value | brace_initializer
                 | '(', expression, ')' ;
call_expression  = ( IDENT | template_id ), '(', [ arguments ], ')' ;
brace_initializer = '{', '}' | '{', expression, { ',', expression }, '}'
                 | '{', field_initializer, { ',', field_initializer }, '}' ;
record_literal   = ( IDENT | template_id ), '{', field_initializer,
                   { ',', field_initializer }, '}' ;
field_initializer = IDENT, ':', expression ;
array_value      = '[', expression, { ',', expression }, ']'
                 | '[', expression, ';', expression, ']' ;
```

Top-level declarations of every kind may appear in any order before the entry statements. The compiler registers all
top-level names, types and callable signatures before resolving bodies and executable statements; references to later
declarations are valid. Dependency cycles remain errors. Procedure, `if`, `while` and `for` bodies require braces. `else if`
means `else` followed by a complete `if_stmt`, so there is no dangling `else`. In every Block, local declarations
precede statements. A local becomes visible at its declaration and remains visible through the end of its Block.
Initializers run in declaration order before the Block's statement region. Entry statements execute in source order.
The grammar admits `host_decl` among top-level declarations, while Semantic AST enforces at most one `input` and one
`output` declaration in a program.

At the outermost level of each template argument list, binary `<` and `>` comparisons require parentheses around the
comparison: `Flag<(1 < 3)>` is valid, while `Flag<1 < 3>` and `Flag<(1) < (3)>` are syntax errors. Parentheses are
optional for `<=`, `>=`, `==` and `!=`. Comparisons inside a function call's parentheses use the ordinary expression
grammar. The rule applies again inside each nested template argument list. A missing pair of parentheses is a parser
error, never `template_ambiguity`.

## 4. Expressions and types

| Precedence, high to low | Operators                                           | Associativity and result                    |
|-------------------------|-----------------------------------------------------|---------------------------------------------|
| 1                       | Parentheses, field and array access, record literal | Nested or left to right, value or subobject |
| 2                       | Unary `-`, `!`                                      | Right associative, `int` or `bool`          |
| 3                       | `*`, `/`, `%`                                       | Left associative, `int`                     |
| 4                       | `+`, `-`                                            | Left associative, `int`                     |
| 5                       | `<`, `<=`, `>`, `>=`                                | Non-chainable, `bool`                       |
| 6                       | `==`, `!=`                                          | Non-chainable, `bool`                       |
| 7                       | `&&`                                                | Left associative, short-circuit, `bool`     |
| 8                       | `\|\|`                                              | Left associative, short-circuit, `bool`     |

`int` is signed Int32. Addition, subtraction and multiplication wrap modulo 2^32; division truncates toward zero. Except
for `INT32_MIN / -1`, quotient and remainder satisfy the ordinary integer relation `a=bq+r`; wraparound gives the
corresponding Cell result. Division by zero traps. `INT32_MIN / -1` returns `INT32_MIN` with remainder zero.

An unsigned decimal spelling may have magnitude up to 2147483648. Bare `2147483648` is invalid as an `int`, while unary
`-2147483648` is valid. Other constant expressions use Int32 wraparound. `bool` has only `false` and `true`. Conditions
and logical operands accept either `bool` or `int`; zero is false and nonzero true, and logical results have type
`bool`. `&&` and `||` evaluate left to right and skip an unselected right operand. Arithmetic and ordering require
`int`; equality operands must have the same scalar type. Assignment and initialization do not implicitly convert `int`
and `bool`. Chained comparisons such as `a < b < c` are not grammar forms. Expression evaluation is left to right,
including traps from array reads and division.

### 4.1 Constant qualification

A `const`, array extent or other required-constant position uses eligible source values and compile-time functions as
defined in Sections 8 and 10. An executed trap is a compile error. A value inferred by optimization does not turn a
mutable variable into a source `const` or make it eligible for a template argument. Constant analysis preserves bounds
checks, division faults, short-circuit behavior and host events.

## 5. Declarations, arrays and scope

- A `const` is initialized and may have any fully materializable type. An extent is a positive compile-time
  `int`; zero-length arrays are invalid.
- A global initializer may use any acyclic top-level constant and compile-time evaluable record or array constructor,
  regardless of declaration order. A local initializer may use runtime expressions; arrays can be initialized by whole
  value. Ordinary declarations without an initializer begin at their type's default value: `int` is zero, `bool` is
  false, record fields are initialized recursively, and every fixed-array element receives its element type's default.
  Local initializers run in declaration order, so an earlier default-initialized local may be read by a later initializer.
  A later local is not visible to an earlier initializer.
- Top-level constants are resolved by dependency rather than source order. A direct or longer constant dependency cycle
  reports `cyclic_compile_time_dependency` with a closed sequence of source-located edges; a shared acyclic dependency is valid.
- `input` and `output` each declare at most one complete scalar or aggregate root. Input is read-only and has no source
  initializer; output is writable and may be initialized. A second root of either direction fails at its declaration.
  Section 7 defines their publication behavior.
- An array index must be `int`. An index outside `0 ≤ index < length` traps before any target write. Arrays may occur in
  structs and copy by whole value.
- An array value is `[e1, e2, ...]` or `[value; count]`; `[]` is invalid. List elements evaluate in source order, have
  one type and form `T[n]`. Repetition requires a positive compile-time count, evaluates `value` once and copies it to
  all elements. Assignment and parameter binding require equal element type and length.
- Each block creates a lexical scope. A local becomes visible after its declaration. Duplicate names in one scope fail;
  an inner block may shadow an outer local. Procedure and host-visible global names cannot be shadowed.

### 5.1 Named structs and whole values

A `struct` has at least one named field. A field may hold `int`, `bool`, a named struct in the same program, or fixed
arrays thereof. Struct equivalence is nominal: identical field lists under different names still differ. The by-value
dependency graph must be acyclic, including edges through fixed arrays. Direct self-containment and any longer path back
to the starting type are compile errors, even when no value is instantiated. All field types are bound and checked
before recursive layout expansion. A struct literal supplies every field exactly once; field expressions evaluate in
**written order**, and missing, repeated or mistyped fields fail compilation.

Reading a struct creates an independent value. Same-type assignment, initialization and by-value parameter passing
preserve every field value, including arrays, without mutable aliasing. A backend may elide a physical copy only when
the same value behavior remains observable. `.field` uses the declared type; an absent field is a compile
error. Mixed paths such as `bricks[i].bounds`
evaluate and check each step from left to right.

Every ordinary declaration without an initializer has a complete recursive zero value. Explicit `{}` is a Zero
Initializer for the whole context-typed object, including primitive, struct and fixed array objects; it does not mean
an incomplete aggregate. Primitive `{value}` contains exactly one expression of the same type. A nonempty struct
initializer names every field exactly once, including nested fields; unknown, repeated or missing members are errors.
Nonempty arrays retain `[a, b, ...]` and `[value; count]`, where the count is a compile-time integer equal to the
declared length and the value is evaluated once before copying. `[{x: 12, y: 20}; 3]` and `[{}; 3]` initialize struct
arrays; nonempty array braces such as `{1, 2}` are invalid. Primitive `{1, 2}` and `{{1}}` are syntax errors. The
language core materializes complete typed values before any target backend sees them.

`unpack { field: target, ... } = expression;` accepts a struct RHS and may select a subset of unique fields. Every
target must be declared and writable. Parallel assignment `(l1,l2,...)=(r1,r2,...);` has at least two targets and the
same number of RHS expressions. In both forms, statically known overlap is a compile error; dynamic overlap traps before
writes. Overlap compares storage ranges of objects and subobjects, not textual path spelling.

All assignment forms share the following order. First locate and freeze **all** targets and dynamic indices in source
order, checking each array's bounds. Then check target overlap. A compound assignment captures its already-located old
value once. Next evaluate and snapshot all RHS expressions in source order. Finally commit complete writes; the commit
stage cannot introduce a language trap. Thus `(i,data[i])=(i+1,0)` locates with the old `i`, and `(x,y)=(y,x)` swaps old
values. A trap in locating or evaluating a statement changes none of that statement's targets, but previously completed
statements are not rolled back. Budget suspension can occur during generated writes; the host still observes output only
after `present`. Different fields of the same array element do not overlap, while a whole object and any subobject do.
Reading a target as an RHS is allowed and sees the pre-commit value. Known projection does not license skipping other
fields of a base literal that might trap.

`+=` and `-=` are distinct syntax nodes and locate a field/index target once. Failed target location or RHS evaluation
leaves it unchanged.

## 6. Calls and control flow

A runtime `procedure` has no result and can be called only as a statement. Ordinary parameters are passed by value;
`into` parameters are write-only caller-bound destinations. Arguments evaluate left to right and must match count and
concrete type. A by-value aggregate has no mutable alias to the caller. Parameters and the procedure's outermost local
declarations share one scope. Procedures may read and write
visible globals, and a call may target a later declaration. The call graph over all runtime procedures and compile-time
functions must be acyclic. Every bound call in every well-formed branch counts, including a constant-false branch and an
unused callable. A terminating base case does not permit recursion; a loop may repeatedly call an acyclic helper.

`const T` is a read-only by-value formal in both runtime procedures and compile-time functions. A write to the whole
formal or any subobject, including an `into` actual, is rejected at the target with the declaration location attached.
An ordinary `T` formal remains writable within its call, but the compiler records it as effectively read-only when no
bound source write targets it. This inferred fact does not alter the callable signature or make a runtime value eligible
for a template argument. `const` and `into` cannot be combined; template value formals retain their unqualified syntax.

A `while` condition is reevaluated before each iteration. A `for` initializes its declared header object once, checks
its condition before each iteration, and executes its assignment step after each completed iteration. `continue;`
reaches the `for` step; `break;` skips it. The `for` header, iteration and body have distinct nested scopes. A headed
`if` initializes its object once before its first condition and keeps it visible through the `else if` chain; a later
headed `else if` creates its own nested scope only when reached. Each entered body block initializes its declarations
anew. Suspension and budget exhaustion preserve the active scope and never replay completed initialization.

The first condition of a headed `if` and every condition evaluation of a `for` must read the declared header object on
every normally completing source evaluation path. Short-circuit paths count separately. A `for` step must write that
object or one of its subobjects. A direct `while(false)` or `while(0)`, including extra grouping parentheses, is
rejected. Each loop body is checked independently of its header, condition and step, even when its first iteration is
known not to execute. A structurally reachable write to an object already alive when the body is entered makes the
body valid. So does a reachable `break`, `continue`, `return`, `halt()`, `trap()`, or a possible implicit language trap.
The write may target a field or element of an outer object. Writes only to objects created inside this body do not
qualify. Calls contribute their bound write targets and control effects; a normal callee return is not a jump out of
the caller's body.

If no qualifying write or control effect exists, a body containing only harmless local work and normal completion is
`empty_loop_body`. If the remaining reachable effects are only `yield()`, `present()` and `wait_input()` with no data
controlling whether they occur, it is `host_only_loop_body`. A condition inside the body that reads data to choose an
event is not host-only. Any unexcluded fault, unknown write ownership, nonreturning nested execution or unresolved
control effect is retained. This tests whether one entry into the body is equivalent to an empty block; removing the
entire loop is a separate optimization proof. Current checks do not infer equality facts from `if` predicates or
solve ranges. A known false `while` condition inferred from a name or expression does not trigger the direct-literal
error, but its body is still checked. These checks precede optimization.

`if` executes only its selected branch. `return;` exits a runtime procedure and is invalid at top level. `break;` and
`continue;` apply only inside the nearest loop. Bare blocks are statements with their own local scope and no call
boundary.

A jump ends every dynamic scope instance outside its target's retained ancestor path. A later loop iteration creates
a new instance even when it reuses the same static scope. A procedure call retains the caller path; its `return`
ends only that call and resumes the saved caller continuation. A `break` or `continue` inside the callee never exits a
caller loop. These exits are logical lifetime changes and do not require clearing local storage.

`present()` publishes the current complete output root and suspends. `yield()` suspends without publishing. `wait_input()`
consumes a newer complete host input immediately if one is pending, or waits until one arrives. `halt()` terminates normally; `trap()` terminates abnormally. Empty files,
comments-only files and declaration-only programs are valid. Falling off the top-level entry ends normally as an
implicit HALT; falling off a procedure body returns to its caller.

HALT ends the whole execution, including active callers, without taking their return paths or publishing another
frame. TRAP freezes the actual active source call chain, fault reason and source location before returning to the host;
it cannot resume. Both are sticky until Reset or successful program replacement. Neither rolls back assignments made
before it. The host retains storage and the last published frame, while active source objects lose access eligibility.

The top-level entry belongs to the hosted state machine, not an operating-system process. FacIO has no clock and does not
schedule its own execution. A host advances it through bounded requests; an infinite loop may need an unbounded number
of such requests, while each request returns control at its budget boundary or a control event.

## 7. Structured I/O and publication

The optional `input` root is one complete typed value supplied to the program at an input boundary. The optional
`output` root is one complete typed value visible to the host at publication. Both may contain Int32 and boolean leaves
in named structs and fixed arrays. The program may update output fields or elements independently; every `present()`
publishes the entire current output root, including fields unchanged since the previous publication. `yield()` suspends
without publication, and `wait_input()` waits for a newer complete input value. Host-side partial transport updates
must be merged into a complete input value before the program observes them. Resumption does not restart the current
block or repeat a completed statement.

For the same logical sequence of complete inputs and host resumes, conforming targets preserve FacIO's value results,
evaluation order, language traps and publication order. Programs must be recompiled for each target and fit its resource
limits. The language leaves transport, wall-clock scheduling and the external host API to each target; different host
inputs can therefore produce different runs. Instruction addresses and cycle counts are target-specific. The SUBLEQ
target's concrete choices are in the [Program Image and VM contract](../machine-spec/README.md).

## 8. Compile-time functions

`consteval function` is a separate callable category executed only in the compiler. It declares a result type and may
return `int`, `bool`, a named struct or a fixed array. A runtime `procedure` still has no result and can only be called
as a statement. A call expression binds only to a `consteval function`; `IDENT(...);` as a statement remains a procedure
call. Function-body `return expression;` and procedure-body `return;` are distinguished by their enclosing callable.

The call expression is a primary expression under the precedence above. Array extents must be positive compile-time
Int32 values. The function return type and receiving constant must match element type and length. A function can use
top-level constants and types regardless of declaration order. A template value argument requires eligible declared
sources as defined in Section 10; compile-time function bodies may use their own local values. Local variables, arrays
and structs retain ordinary whole-value semantics. Headed `if`, `for`, `while`, bare blocks, `const` value formals,
local assignment, array element writes and nonrecursive Consteval calls use the same source semantics and loop rules
as runtime code. Dynamic allocation is unavailable.

Compile-time execution follows the same Int32, short-circuit and aggregate value rules as runtime execution. Type
construction still requires simple constants known during Semantic Analysis; a complex compile-time result cannot
retroactively determine an unfinished type. The [pipeline contract](architecture.md#consteval-pipeline-contract)
defines when evaluation and materialization occur.

Division by zero, array bounds, missing return, type mismatch, host Input/Output reads or writes, mutable globals, host
events, recursive calls, Fuel exhaustion, temporary Cell or aggregate-size exhaustion are **source-located compile
errors** and produce no partial target artifact. Every evaluation has finite step, temporary Cell, aggregate-size and
call-depth limits. Equal source and constant arguments yield equal values. Only the final constant value enters the
runtime artifact. The [Consteval acceptance matrix](../tests/consteval-acceptance.md) links the executable tests.

## 9. Output destinations

A runtime procedure may mix ordinary by-value parameters with zero or more `into T name` parameters. `into` is a
parameter-mode keyword, not a type or user name. A compile-time function cannot declare or use an output parameter.
A runtime procedure returns no value; `return;` exits to the caller even from a nested loop. A value-bearing runtime
return and a top-level return are errors.

At a call, process actuals once from left to right. Capture each ordinary input's by-value result at its position. An output actual must
be an existing writable place of the exact concrete type, including nominal record and array shape. Bind its root,
then evaluate and check each field or index projection in source order. Each dynamic index is evaluated once and
immediately bounds-checked. Freeze the bound root and selectors for the invocation, including across `present()` and
`yield()`; later changes to a selector variable do not redirect the output. Binding does not read the destination's
old value. An ordinary input may overlap an output and retains its earlier value snapshot.

After all actuals succeed, check output locations pairwise. Statically provable overlap is a compile error. A dynamic
overlap traps with `target_overlap` before the first callee operation. A later value fault precedes a group-overlap
fault between earlier outputs; an earlier output index fault precedes a later value fault. Whole objects overlap their
subobjects, while distinct fields or array elements are disjoint. Binding and return do not publish frames.

An output formal may occur only as the complete left side of `name = expression;`. It cannot be read, projected,
indexed, compound-assigned, parallel-assigned, unpacked or forwarded to another call. A successful assignment commits
at its source statement. Earlier writes remain committed across publication, suspension, a later trap or halt; a call
is not a multi-output transaction.

For each output formal, the compiler checks all reachable control-flow paths before optimization. At least one direct
write site must be reachable; no reachable prefix may complete two writes; every normal return or fallthrough must
have completed exactly one. The count domain is `{0,1,2+}`, joined across branches and iterated to a fixed point over
loops. `break`, `continue`, early return and suspension continuation are included. Trap and halt have no normal-return
edge, and divergence is not treated as a return. An unused procedure or template candidate receives the same proof.
Missing or repeated writes report a source location.

## 10. Value templates and constrained families

Value templates apply to named structs, runtime procedures and compile-time functions. Every use supplies all value
arguments explicitly; there are no type parameters, default arguments, deduction, specialization or overloads. A
value formal may have any finite fully materializable type: `int`, `bool`, fixed array or named struct. Earlier formals
may determine later types or array bounds. A bound outer value formal can supply an inner template argument. The formal
is a declaration until a concrete instance is requested; its value is evaluated for that instance, not at definition
registration.

Template argument qualification is based on declared sources, separately from whether optimization later knows a
value. Literals, explicit `const` objects, outer value formals and pure expressions or compile-time calls built only
from eligible sources qualify. Mutable globals, runtime inputs, host places and runtime callables do not qualify, even
if a particular execution or constant-propagation pass would give them a fixed value. Name and type errors in a
short-circuited branch are still checked, but an unselected value-only dependency is not executed.

Global declaration names are unique across kinds, and FacIO has no function overloading. The sole same-name exception
is multiple candidates in one template family with the same declaration kind, ordered value-formal types and, for
callables, identical ordinary parameter modes and types and return type where applicable. Formal names may differ.
Changing parameter count, type, order or array extent, mixing a template and ordinary declaration, mixing declaration
kinds, or repeating an identical constraint returns `template_signature_mismatch` at the declarations before any
instance is requested. `template<int x> struct A` and `template<int x[30]> struct A` cannot coexist.

For a requested instance, evaluate typed arguments once and every candidate constraint independently with the existing
Mid IR compile-time evaluator. An absent `requires` is true. A present one must have type `bool`; left-to-right
short-circuit evaluation applies. An executed trap or exhausted resource is an error, not a false candidate. Zero true
candidates gives `template_no_match`, one selects that candidate, and multiple give `template_ambiguity` with every
satisfied candidate origin. There is no priority by declaration order, predicate length or implication. Independent
definition errors in unused candidates still fail; candidate-specific fields and signatures are checked after
selection. A selected instance is identified by definition ID and ordered typed argument values, so equal values
from different source spellings reuse the same instance. Aggregate keys include nominal type, shape and ordered Cells.

By-value type and callable dependency graphs are acyclic, including unused definitions and changing-key recursion.
Finite nested instances and shared acyclic dependencies remain legal. Compile-time prerequisites for constants,
constraints, calls and layouts also reject active mixed cycles with a closed source-edge path under
`cyclic_compile_time_dependency`. `CompileOptions::max_template_instances` counts distinct concrete record, procedure
and compile-time function instances and defaults to 4,096. `max_into_expansions` counts static output-call sites and
defaults to 10,000. The compiler also bounds compile-time steps, temporary Cells, aggregate Cells and call depth;
these limits do not change target VM memory. The prerequisite path has the separate CMake-configurable
`FACIO_MAX_PREREQUISITE_DEPTH` bound described in the [build guide](../BUILD.md).

The [architecture](architecture.md#call-argument-normalization-and-check_places) defines how the language core resolves these
constructs before the target backend receives Mid IR.
