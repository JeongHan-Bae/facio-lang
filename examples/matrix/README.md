# Matrix2 and Fibonacci acceptance

The current executable examples are [`u128.facio`](u128.facio), [
`matrix2.facio`](matrix2.facio), and [`fib_power.facio`](fib_power.facio). All
compile with `facioc` to versioned JSON Program Images and run on Native `subleq-vm`. The FibPower source passes full
custom U128 seed, single-instruction budget, and independent iterative-oracle checks on
Native. [Node machine tests](../../tests/wasm-node/cross-runtime.test.mjs) compare the same compiled Matrix2 and FibPower
images with the WASM Runner directly, without a page.

Each example exposes at most one `request` Input root and one `response` Output root. The named fields flatten in
declaration order inside each root; the JSON `exports` object itself has no member-order semantics. U128 arithmetic
uses a request containing the operation and two four-word operands. Matrix2 uses a request containing two matrices and
an alias mode, then publishes one complete matrix response. FibPower uses one request for exponents and optional seed
words, then publishes one response containing the Fibonacci value and the two-field power.

Four signed Int32 words represent a value modulo \(2^{128}\), least significant word first. Addition and subtraction
propagate across all four words. Multiplication scans the multiplier from its highest nonzero bit, discards high bits
and snapshots its by-value operands. The [U128 Gherkin feature](../../tests/bdd/matrix/u128.feature) checks fixed carry,
borrow, sign-bit and truncation results; its independent Python BigInt sidecar supplies 57 boundary and fixed-seed
expectations for the compiler-produced image.

`Matrix2` is a four-field named record of U128 values. `multiply_matrix(x, y)` computes the standard ordered product
\(xy\) with exactly eight calls to `mul_u128` and four calls to `add_u128`. Each product is copied immediately from the
shared result slot. The four output fields are staged in local U128 values before one whole `matrix_result` assignment.
The two matrix parameters are passed by value; `alias_mode` explicitly exercises a result target holding the left or
right input before the call. The [Matrix2 feature](../../tests/bdd/matrix/matrix2.feature) checks zero, identity, diagonal,
nonsymmetric \(AB\) and \(BA\), left/right aliasing and in-place square. For \(A=\begin{pmatrix}1&2\\2&3\end{pmatrix}\),
\(B=\begin{pmatrix}4&5\\5&6\end{pmatrix}\), the ordered product has off-diagonal fields 17 and 23, whereas \(BA\) has 23
and 17.

The separate [Matrix2 Python BigInt oracle](../../tests/bdd/matrix/matrix2_bigint_oracle.py) evaluates 12 directed and
fixed-seed matrices, including high-word overflow and all alias modes. Python writes the complete expected vector set
once; the Native BDD resets one Machine loaded from the compiler-generated Program Image and compares all 16 published
signed words with the Python-integer matrix product modulo \(2^{128}\). The temporary expected-value rows are removed
after the suite. The Gherkin feature remains the source of fixed reviewed expectations.

`FibPower` is a distinct named record containing **only** `(current, previous)`. Its matrix value is
\(\begin{pmatrix}b+c&b\\b&c\end{pmatrix}\), where `next = current + previous` is a temporary when needed. The delivered
program constructs it only from \(I=(0,1)\), \(Q=(1,0)\), whole-value copies, specialized products and specialized
squares. Each result slot receives both fields before any read. The
compiler's [nominal-type test](../../tests/tdd/compiler_pipeline.cpp) rejects direct `Matrix2`/`FibPower` assignment and
by-value parameter mixing. Public FibPower literals remain permitted by the approved language design, so the
construction invariant applies to this delivered program.

Let \(b,c\) be the first input's current/previous and \(e,f\) the second's. With temporary sums \(b+c\), \(e+f\),
compute \(p=be\), \(q=cf\), \(s=(b+c)(e+f)\). The specialized product stores only `(current, previous) = (s-q, p+q)`
modulo \(2^{128}\): three U128 multiplications, three additions and one subtraction, counting the two input sums. If a
consumer needs `next`, it computes `current + previous` locally. The independent `fib_square` computes \(p=b^2\),
\(q=c^2\), \(s=(b+c)^2\), and stores only `(s-q, p+q)`; this takes three multiplications, two additions and one
subtraction. The [FibPower feature](../../tests/bdd/matrix/fib_power.feature) checks six legal products and squares against
fixed two-field results and all four fields of the separately compiled general Matrix2 product; the test derives the
general matrix's upper-left field from the two stored values. It also supplies complete four-word operands for
\(Q^{93}Q^{94}=Q^{187}\), comparing all 16 general Matrix2 Cells against the reconstructed specialized result. Its 18
Fibonacci examples cover powers-of-two neighbors, the `186/187` four-word boundary, custom scalar seeds `3/7`, single
publication and negative-exponent trap. The independent iterative Python BigInt oracle checks 15 cases, including full
U128 custom seeds, against both published fields and the final Fibonacci output.

The production `fib_power` computes powers from the highest set exponent bit. It starts at `Q` for a positive exponent,
calls the production `fib_square` for each remaining bit, and turns an odd doubled power `(s,t)` into `(s+t,s)`.
Exponent zero returns the two-field identity `(0,1)`. The U128 multiplication used by all three single-file matrix
examples scans multiplier words from `w3` to `w0`, advances each word through Int32 wraparound, and updates the
accumulator by `2r + bit × multiplicand` modulo `2^128`. Zero and one operands return complete four-word values.
For the default Fibonacci seed, the final result is already `power.current`; custom seeds retain the two U128 products
and addition.

The one-instruction budget test now has two requests. Mode 0 with `n=3` executes the highest-bit doubling path and
returns `Q^3`. Mode 1 with left exponent 2 and right exponent 1 executes a production `fib_square` to obtain `Q^2`,
then passes that value to production `fib_multiply` in the same execution. Both requests compare a single-instruction
run with a large-budget run over the complete frame, memory, PC, cycles and `frame_ready → halted` events.
The second request has a source-mapped production path: [mode 1 dispatch](fib_power.facio#L240) calls
`fib_power(2)` and saves its result as `first_power`; inside that call the [square step](fib_power.facio#L219)
passes `Q` to `fib_square`, then the [completed power](fib_power.facio#L231) is copied to `first_power`.
The dispatch next computes `fib_power(1)` and calls [production `fib_multiply`](fib_power.facio#L242) with
`first_power=Q²` and `second_power=Q`. The single compiled run has no reset or `present()` between those calls;
the [only publication](fib_power.facio#L265) follows the final result assignment. The BDD submits exactly that
request and compares its large- and single-instruction executions.

The `response` root contains `out` as four signed Int32 words, least significant first, followed by `power` as two
four-word values: `current` and `previous`. The frame publishes all twelve Cells together. `next` is neither stored in
`FibPower` nor published; the consumer can obtain it by U128 addition of those two values.

Scenario measurements and image sizes are recorded in the [example benchmark ledger](../docs/benchmark.md).
