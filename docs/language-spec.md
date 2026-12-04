# FacIO Language Specification

FacIO is a statically typed, statically allocated programming language designed for embedded systems, virtual hardware,
and resource-constrained computational environments. It defines target-independent program semantics, whole-value data,
structured I/O, and compile-time computation. [Language design](language-design.md) explains these choices; this
document defines syntax and observable behavior.

SUBLEQ is the implemented compilation target, and [subleq-vm](machine-abi.md) executes its Program Image.
The [compiler architecture](architecture.md) describes the implementation. [Breakout](breakout.md) is an end-to-end
application, not the definition of FacIO's scope.

## 1. Language scope

FacIO expresses stateful computation with statically analyzable storage and explicit communication boundaries. It
provides Int32 and boolean scalars, named aggregates, fixed-size arrays, structured control flow, nonrecursive runtime
procedures, compile-time functions, and typed external input and output. A target implementation must preserve these
source semantics.

Dynamic allocation, pointer access, recursive calls, and character or string types are outside the language model by
design. Data-dependent loops and external waits remain possible, so execution time is not statically bounded. The
current grammar has no floating-point or `for` form; their absence is a current language rule and is not by itself a
permanent design declaration.

## 2. Lexical rules

- Source is UTF-8. Keywords, identifiers and operators use ASCII and are case-sensitive. ASCII spaces, tabs, carriage
  returns and newlines separate tokens. `//` starts a line comment; strings and block comments are unsupported.
- An identifier matches `[A-Za-z_][A-Za-z0-9_]*`. Reserved words cannot be identifiers. A decimal integer token matches
  `0|[1-9][0-9]*`; there is no octal, hexadecimal or digit separator. A minus sign is always a separate unary operator.
- Scanning uses longest match. `<=`, `>=`, `==`, `!=`, `&&`, `||`, `+=` and `-=` are single tokens. A lone `&` or `|` is
  a lexical error.
- The reserved words are `int`, `bool`, `const`, `input`, `output`, `struct`, `procedure`, `consteval`, `function`,
  `if`, `else`, `while`, `return`, `break`, `continue`, `unpack`, `true`, `false`, `present`, `yield`, `halt`,
  `wait_input` and `trap`. Newlines do not terminate statements; required semicolons are explicit.

## 3. Grammar

In this EBNF, `{ X }` repeats zero or more times, `[ X ]` is optional, `|` selects an alternative, quoted text is a
literal token, and `IDENT` and `DECIMAL` are lexer tokens. Section 9 extends the initial `program`, `constant_decl` and
expression productions for Consteval.

```ebnf
program          = { global_item }, { procedure_def }, { statement }, EOF ;

global_item      = constant_decl | struct_def | variable_decl | host_decl ;
struct_def       = 'struct', IDENT, '{', field_decl, { field_decl }, '}', ';' ;
field_decl       = type, IDENT, [ array_extent ], ';' ;
host_decl        = 'input', type, IDENT, [ array_extent ], ';'
                 | 'output', type, IDENT,
                   [ array_extent ], [ initializer ], ';' ;
variable_decl    = type, IDENT, [ array_extent ], [ initializer ], ';' ;
constant_decl    = 'const', type, IDENT, '=', expression, ';' ;
type             = 'int' | 'bool' | IDENT ;
array_extent     = '[', expression, ']' ;
initializer      = '=', expression ;

procedure_def    = 'procedure', IDENT, '(', [ parameters ], ')', block ;
parameters       = parameter, { ',', parameter } ;
parameter        = type, IDENT ;
block            = '{', { local_decl }, { statement }, '}' ;
local_decl       = variable_decl | constant_decl ;

statement        = assignment, ';'
                 | parallel_assignment, ';'
                 | unpack_stmt, ';'
                 | procedure_call, ';'
                 | intrinsic_call, ';'
                 | if_stmt
                 | while_stmt
                 | 'return', ';'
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
procedure_call   = IDENT, '(', [ arguments ], ')' ;
arguments        = expression, { ',', expression } ;
intrinsic_call   = ( 'present' | 'yield' | 'halt'
                   | 'wait_input' | 'trap' ), '(', ')' ;
if_stmt          = 'if', '(', expression, ')', block,
                   [ 'else', ( block | if_stmt ) ] ;
while_stmt       = 'while', '(', expression, ')', block ;

expression       = logical_or ;
logical_or       = logical_and, { '||', logical_and } ;
logical_and      = equality, { '&&', equality } ;
equality         = relation, [ ( '==' | '!=' ), relation ] ;
relation         = additive, [ ( '<' | '<=' | '>' | '>=' ), additive ] ;
additive         = multiplicative, { ( '+' | '-' ), multiplicative } ;
multiplicative   = unary, { ( '*' | '/' | '%' ), unary } ;
unary            = ( '!' | '-' ), unary | postfix ;
postfix          = primary, { '.', IDENT | '[', expression, ']' } ;
primary          = DECIMAL | 'true' | 'false' | IDENT
                 | record_literal | array_value | '(', expression, ')' ;
record_literal   = IDENT, '{', field_initializer,
                   { ',', field_initializer }, '}' ;
field_initializer = IDENT, ':', expression ;
array_value      = '[', expression, { ',', expression }, ']'
                 | '[', expression, ';', expression, ']' ;
```

Global items occur before runtime procedures, and entry statements follow procedures. Named struct declarations in one
program are prebound for field type references, so a field may name a later struct; other type uses require a completed
declaration at their source point. Procedures may refer to a later procedure. Procedure, `if` and `while` bodies require
braces. `else if` means `else` followed by a complete `if_stmt`, so there is no dangling `else`. Local declarations
precede statements in their block. Top-level statements execute in source order.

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
| 8                       | `                                                   |                                             |` | Left associative, short-circuit, `bool` |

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

A `const`, array extent or other required-constant position must be determined from literals and previously visible
constants, except for the Consteval extension in Section 9. Analysis distinguishes `Known(value)`, `NotConstant` and
`WouldTrap(error)`; the latter two fail in a required-constant context. An unreachable runtime branch must not execute a
latent trap during constant analysis.

The parser preserves raw operand order. The bound Semantic AST classifies multiplication as `BothConstant`,
`LeftConstant`, `RightConstant` or `Dynamic`, retaining the known value and side for `x*4`, `4*x`, `x*(2+2)` and
`x*STEP`. Addition, subtraction, division and remainder retain operand constant attributes too. A mutable variable
becomes known only after IR analysis proves its **specific value**, accounting for loops, calls and field or array
writes. One assignment site or an apparently invariant spelling is insufficient. Inferred constants do not become source
`const` declarations. No classification may discard bounds checks, division traps, short-circuit behavior or host
events.

## 5. Declarations, arrays and scope

- A `const` is initialized and has `int` or `bool` type in the initial grammar. An extent is a positive compile-time
  `int`; zero-length arrays are invalid.
- A global initializer uses earlier constants and compile-time evaluable record or array constructors. Uninitialized
  variables and array elements begin at zero/false. A local initializer may use runtime expressions; arrays can be
  initialized by whole value.
- `input` and `output` may be global scalars, fixed arrays or named structs whose recursively expanded host-visible
  leaves are all `int`. Input is written by the host and read by the program; it has no source initializer and starts at
  zero. Output is written by the program and read by the host. Ordinary globals are not exported. Host-visible names are
  unique.
- An array index must be `int`. An index outside `0 ≤ index < length` traps before any target write. Arrays may occur in
  structs and copy by whole value.
- An array value is `[e1, e2, ...]` or `[value; count]`; `[]` is invalid. List elements evaluate in source order, have
  one type and form `T[n]`. Repetition requires a positive compile-time count, evaluates `value` once and copies it to
  all elements. Assignment requires equal element type and length. Arrays are not procedure parameters.
- Each block creates a lexical scope. A local becomes visible after its declaration. Duplicate names in one scope fail;
  an inner block may shadow an outer local. Procedure and host-visible global names cannot be shadowed.

### 5.1 Named structs and whole values

A `struct` has at least one named field. A field may hold `int`, `bool`, a named struct in the same program, or fixed
arrays thereof. Struct equivalence is nominal: identical field lists under different names still differ. The by-value
dependency graph must be acyclic, including edges through fixed arrays. Direct self-containment and any longer path back
to the starting type are compile errors, even when no value is instantiated. All field types are bound and checked
before recursive layout expansion. A struct literal supplies every field exactly once; field expressions evaluate in *
*written order**, and missing, repeated or mistyped fields fail compilation.

Reading a struct creates an independent value. Same-type assignment, initialization and by-value parameter passing copy
all fields, including arrays, without mutable aliasing. An uninitialized struct recursively starts with zeros and false
values. `.field` uses the declared type; an absent field is a compile error. Mixed paths such as `bricks[i].bounds`
evaluate and check each step from left to right.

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

### 5.2 Nominal matrix types

`Matrix2` and `FibPower` are distinct named structs. Assigning one directly to the other or passing one to a parameter
of the other type is a type error. Public struct literals remain legal, including a `FibPower` literal with arbitrary
field values; FacIO does not yet define closed constructors for user types.

The separately delivered Fibonacci program must establish its own stronger invariant: each `FibPower` used in an
operation comes from the identity `I=(1,0,1)`, `Q=(1,1,0)`, specialized multiplication, specialized squaring, or a
whole-value copy of an established value. The triple order is `(next,current,previous)`; arithmetic is modulo 2^128.
Before first use, default-initialized objects, array elements, result slots, and field writes must have received a
complete valid value. An acyclic type graph alone cannot prove this invariant: a public literal for `2I` is well-typed
but is not a power of `Q`.

## 6. Calls and control flow

A runtime `procedure` has no result and can be called only as a statement. Parameters are `int`, `bool` or named structs
by value; arguments evaluate left to right and must match count and type. Struct parameters have no mutable alias to the
caller. Parameters and the procedure's outermost local declarations share one scope. Procedures may read and write
visible globals, and a call may target a later declaration. The call graph over all runtime procedures and compile-time
functions must be acyclic. Every bound call in every well-formed branch counts, including a constant-false branch and an
unused callable. A terminating base case does not permit recursion; a loop may repeatedly call an acyclic helper.

A `while` condition is reevaluated before each iteration; `if` executes only its selected branch. `return;` exits a
runtime procedure and is invalid at top level. `break;` and `continue;` apply only inside the nearest loop. Entering a
block reexecutes its local declarations; resuming a suspended block does not reenter or reinitialize it.

`present()` publishes current readable outputs and suspends. `yield()` suspends without publishing. `wait_input()` waits
for a newer complete host input. `halt()` terminates normally; `trap()` terminates abnormally. Empty files,
comments-only files and declaration-only programs are valid. Falling off the top-level entry ends normally as an
implicit HALT; falling off a procedure body returns to its caller. The parser retains a truly empty source entry and
does not invent an AST statement.

The `procedure-boundaries` composed tiny-test compiles a two-level call chain and repeated leaf call sites to real
SUBLEQ. Two leaf `present` suspensions resume at different continuations; caller locals survive nested calls, while
by-value parameters and leaf locals reinitialize. Six publications have values `0,20,41,41,64,88`, and Reset replays
them before HALT. Source-labelled checks now report real paths for every cyclic component before Mid IR, including
unused callables and constant-false branches. Public compiler and independent High IR tests cover the boundary.

## 7. Structured I/O and publication

`input` and `output` declarations expose typed host-visible state. Their scalar leaves are Int32 in the current
language. A program reads input and writes output; ordinary globals remain internal. `present()` publishes the complete
current output state at one observable suspension point. `yield()` suspends without publication, and `wait_input()`
waits for a newer complete input. Resumption does not restart the current block or repeat a completed statement.

The language requires whole-value aggregate behavior and a coherent publication event. Its target ABI chooses Cell
layout, input-version transport, frame copying, and control encoding. For the implemented SUBLEQ target, those choices
are specified in the [Program Image and VM contract](machine-abi.md). A different target must preserve the same
source-visible values, evaluation order, traps, and publication sequence.

The [Breakout application](breakout.md) demonstrates these rules with one structured Frame and a direction input. Its
data layout, collision geometry, brick selection, score, and win/loss rules belong to the application contract rather
than the FacIO language definition.

## 8. Accepted v1 choices

Procedures accept by-value `int`, `bool` and named structs but have no return. Conditions accept Int32 zero/nonzero
while assignment remains strictly typed. Entry fallthrough halts normally. Host-visible scalar, fixed array and named
struct leaves are Int32; `present()` publishes a complete output record. The five source control intrinsics are
`present()`, `yield()`, `halt()`, `wait_input()` and `trap()`; `print`, `breakpoint` and string output are outside this
grammar.

Bison generates the runtime grammar with shift/reduce and reduce/reduce conflicts treated as errors. Scanner, Parser and
their composition have separate tiny-tests. Independent mathematics scripts validate only their stated arithmetic and
geometry ranges; they do not substitute for compiler, VM or frontend tests.

## 9. Compile-time Consteval extension

`consteval function` is a separate callable category executed only in the compiler. It declares a result type and may
return `int`, `bool`, a named struct or a fixed array. A runtime `procedure` still has no result and can only be called
as a statement. A call expression binds only to a `consteval function`; `IDENT(...);` as a statement remains a procedure
call. Function-body `return expression;` and procedure-body `return;` are distinguished by their enclosing callable.

```ebnf
program               = { global_item | consteval_function },
                        { procedure_def }, { statement }, EOF ;
consteval_function    = 'consteval', 'function', type,
                        [ array_extent ], IDENT, '(',
                        [ consteval_parameters ], ')', block ;
consteval_parameters  = consteval_parameter,
                        { ',', consteval_parameter } ;
consteval_parameter   = type, IDENT, [ array_extent ] ;
constant_decl         = 'const', type, IDENT,
                        [ array_extent ], '=', expression, ';' ;
call_expression       = IDENT, '(', [ arguments ], ')' ;
consteval_return      = 'return', expression, ';' ;
```

The call expression is a primary expression under the precedence above. Array extents must be positive compile-time
Int32 values. The function return type and receiving constant must match element type and length. A function can use
previously declared constants and types. Compile-time calls require known constant arguments; local variables, arrays
and structs retain ordinary whole-value semantics. `if`, `while`, local assignment, array element writes and
nonrecursive Consteval calls are supported. No `for` or dynamic allocation is added.

Runtime procedures and Consteval functions share AST → High IR → Mid IR semantics. Complex compile-time execution
happens after Mid IR optimization and verification and before the selected TargetBackend Port, as required by
the [pipeline contract](architecture.md#consteval-pipeline-contract). The parser builds AST and never runs a function.
Semantic Analysis may evaluate simple constants required to construct types; a complex Mid IR result does not
retroactively determine an unfinished type. The evaluator has its own temporary values and implements Int32 wrap,
truncating division, short-circuit logic, bool and aggregate value semantics.

Division by zero, array bounds, missing return, type mismatch, host Input/Output reads or writes, mutable globals, host
events, recursive calls, Fuel exhaustion, temporary Cell or aggregate-size exhaustion are **source-located compile
errors**. They produce neither a runtime trap nor a partial target artifact. Every evaluation has finite IR steps,
temporary Cells, aggregate size and call depth. Equal source and constant arguments must yield equal values. Function
bodies, loops, temporaries and their computation are absent from the runtime target artifact; only the final constant
aggregate is materialized as static data. The current SUBLEQ target restores that data on Reset.

The fixed-radius lookup table has this form:

```facio
const int SCALE = 256;
const int RADIUS = 6 * SCALE;

consteval function int[RADIUS] generate_sqrt_table() {
    int table[RADIUS];
    int d = 0;
    while (d < RADIUS) {
        table[d] = integer_sqrt(RADIUS * RADIUS - d * d - 1);
        d += 1;
    }
    return table;
}

const int sqrt_table[RADIUS] = generate_sqrt_table();
```

`integer_sqrt` is a user-defined restricted compile-time function, not a built-in operator. Its argument already uses
squared fixed-point units and must not be multiplied by `SCALE` again. For `0≤d<1536`,
`sqrt_table[d]=isqrt(1536²-d²-1)`; entry `d=1280` is **849**. [
`consteval_sqrt_table.facio`](../examples/grammar/consteval_sqrt_table.facio) implements
it. [Native BDD](../tests/bdd/consteval/sqrt_table.feature) compiles the source to JSON, runs the VM, checks all 1,536
emitted values against an independent Int64 reference plus seven fixed feature entries, and checks Reset; WASM executes
the same static image without running the generator. Individual CE clauses and test entry points are
in [Consteval acceptance](consteval-acceptance.md).
