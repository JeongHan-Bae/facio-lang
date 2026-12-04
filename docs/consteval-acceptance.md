# Consteval v1 acceptance matrix

This page indexes tests for the [required Consteval pipeline](architecture.md#consteval-pipeline-contract). Native
`facioc` executes a `consteval function` on validated shared Mid IR; the VM reads only the resulting static Program
Image data. CE identifiers retain the agreed acceptance numbering. Links point to executable repository tests.

Consteval belongs to FacIO's target-independent [static resource model](language-design.md#compile-time-computation):
known computations become static values without runtime allocation or initialization code.

| Clause | Observable requirement                                                                                                    | Test evidence                                                                                                                                                                           |
|--------|---------------------------------------------------------------------------------------------------------------------------|-----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------|
| CE-001 | A function declares a result type; omitting it is a syntax error.                                                         | [Parser unit](../tests/tdd/unit/parser.cpp), `parser consteval result required`                                                                                                         |
| CE-002 | Call arguments are known at compile time; a host input argument returns `invalid_constant`.                               | [Compiler pipeline](../tests/tdd/compiler_pipeline.cpp), `consteval public errors` and `consteval argument forms`                                                                       |
| CE-003 | A compile-time function cannot read Input/Output or publish a host event.                                                 | [Semantic AST unit](../tests/tdd/unit/semantic_ast.cpp), `semantic consteval effects`; [Mid verifier unit](../tests/tdd/unit/mid_lowering.cpp) on malformed input reads and host events |
| CE-004 | It cannot read/write mutable globals or write Output.                                                                     | `semantic consteval effects` and `mid consteval verification`                                                                                                                           |
| CE-005 | Direct and indirect recursive calls fail at compile time.                                                                 | `semantic consteval effects`, both call cycles, returning `recursive_call`                                                                                                              |
| CE-006 | An infinite loop exhausts Fuel with a dedicated error.                                                                    | [Mid consteval composed](../tests/tdd/composed/mid_consteval.cpp), `mid consteval finite resources`                                                                                     |
| CE-007 | Named storage, expression results, call arguments and parallel RHS all count against temporary Cells.                     | `mid consteval finite resources`: adjacent limits for a 16-Cell aggregate, indexed base value, two aggregates and nested argument; failure retains SourceOrigin                         |
| CE-008 | Array bounds failure is a source-located compile error with no partial image.                                             | `mid consteval finite resources` and `consteval public errors`, public `consteval_array_bounds`                                                                                         |
| CE-009 | Division by zero is a source-located compile error.                                                                       | `mid consteval language error` and `consteval public errors`, source span of `1 / 0`                                                                                                    |
| CE-010 | Return and destination types, lengths and static layout match; aggregate size and temporary storage have separate limits. | `semantic consteval function`, `mid consteval finite resources`, `consteval materialized array` and [Native machine](../tests/tdd/composed/consteval_machine.cpp)                       |
| CE-011 | Identical source and constant arguments produce identical values and image bytes.                                         | `mid consteval calls` and `consteval deterministic image`, comparing two complete serialized images                                                                                     |
| CE-012 | Function bodies, loops and temporaries do not enter Runtime code or data slots.                                           | `mid consteval Op boundary`, `consteval materialized array` and `consteval loop image` against a literal image and Reset                                                                |

Internal stages that need only an enum error use `jh::meta::expected<Value, ErrorEnum>`. Public `compile()` returns a
mutually exclusive `CompileResult`: success contains target-independent, simplified Mid IR; failure contains a
`CompileFailure` with an error code, SourceOrigin, and any dependency-cycle witnesses. The selected backend separately
turns Mid IR into its own artifact. [Pipeline tests](../tests/tdd/compiler_pipeline.cpp) check that the inactive result
branch cannot be read. The CLI prints byte spans for source-located errors. Early syntax or internal errors with no
proven origin retain an empty span.

Real-machine evidence includes an independently
checked [1,536-entry integer-square-root table](../tests/bdd/consteval/sqrt_table.feature) through `facioc` JSON and
Native Gherkin BDD, folded Int32 wraparound and Reset of static values.
The [Node WASM static-table test](../tests/wasm-node/compiled-images.test.mjs) loads the same Native-compiled image
directly, checks every published value against an independent integer square root and verifies Cell-by-Cell Reset.
The [Breakout Native/WASM Node comparison](../tests/wasm-node/cross-runtime.test.mjs) checks complete memory, PC, cycles
and frames for the game image using the Consteval lookup table. The WASM Runner contains only Runtime code; it does not
execute the table generator.

Reproduce with:

```sh
cmake --build build-native -j4
ctest --test-dir build-native --output-on-failure -j4
ctest --test-dir build-compiler --output-on-failure -j4
bash .github/workflows/test-scripts/build-sample.sh
node --test tests/wasm-node/*.test.mjs
```

Type extents still require simple constants known during Semantic Analysis; complex Mid IR Consteval results cannot
retroactively determine an unbuilt type. A [Native machine case](../tests/tdd/composed/consteval_machine.cpp) passes a
known constant to an ordinary runtime `procedure` and verifies that its call code remains in the image and executes on
SUBLEQ. Runtime language traps use the machine diagnostic ABI and remain distinct from compile-time Consteval errors.
