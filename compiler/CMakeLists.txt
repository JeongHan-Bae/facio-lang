find_package(FLEX REQUIRED)
find_package(BISON REQUIRED)

set(FACIO_GENERATED_PARSER_HEADER ${CMAKE_CURRENT_BINARY_DIR}/generated/parser.hpp)
BISON_TARGET(FacioParser adapters/flex_bison/parser.y
    ${CMAKE_CURRENT_BINARY_DIR}/generated/parser.cpp
    DEFINES_FILE ${FACIO_GENERATED_PARSER_HEADER})
FLEX_TARGET(FacioLexer adapters/flex_bison/lexer.l
    ${CMAKE_CURRENT_BINARY_DIR}/generated/lexer.cpp)
ADD_FLEX_BISON_DEPENDENCY(FacioLexer FacioParser)

if(FACIO_BUILD_SUBLEQ_BACKEND)
add_library(facio_subleq_symbolic_assembler STATIC
    backends/subleq/assembler/symbolic_assembler.cpp)
target_include_directories(facio_subleq_symbolic_assembler PUBLIC include PRIVATE .)
target_link_libraries(facio_subleq_symbolic_assembler PUBLIC subleq::machine_spec)
endif()

add_library(facio_semantic_ast STATIC implementations/semantic_ast/builder.cpp)
target_include_directories(facio_semantic_ast PUBLIC include PRIVATE .)
target_link_libraries(facio_semantic_ast PUBLIC jh::jh-toolkit)
set(FACIO_MAX_PREREQUISITE_DEPTH 128 CACHE STRING
    "Maximum active FacIO compile-time prerequisite stack depth")
if(NOT FACIO_MAX_PREREQUISITE_DEPTH MATCHES "^[1-9][0-9]*$" OR
   FACIO_MAX_PREREQUISITE_DEPTH GREATER 4096)
    message(FATAL_ERROR "FACIO_MAX_PREREQUISITE_DEPTH must be an integer from 1 to 4096")
endif()
target_compile_definitions(facio_semantic_ast PUBLIC
    FACIO_MAX_PREREQUISITE_DEPTH=${FACIO_MAX_PREREQUISITE_DEPTH})

add_library(facio_high_ir STATIC
    implementations/ir_generation/generator.cpp
    implementations/ir_generation/pruner.cpp
    implementations/ir_generation/semantic_compactor.cpp
    implementations/ir_generation/sanitizer.cpp)
target_include_directories(facio_high_ir PUBLIC include PRIVATE .)
target_link_libraries(facio_high_ir PUBLIC jh::jh-toolkit)

add_library(facio_dependent_graph STATIC
    implementations/template_resolution/dependent_graph.cpp)
target_include_directories(facio_dependent_graph PUBLIC include PRIVATE .)
target_link_libraries(facio_dependent_graph PUBLIC jh::jh-toolkit)

add_library(facio_template_ast_specializer STATIC
    implementations/template_resolution/ast_specializer.cpp)
target_include_directories(facio_template_ast_specializer PUBLIC include PRIVATE .)
target_link_libraries(facio_template_ast_specializer PUBLIC jh::jh-toolkit)

add_library(facio_template_definition_validator STATIC
    implementations/template_resolution/definition_validator.cpp)
target_include_directories(facio_template_definition_validator PUBLIC include PRIVATE .)
target_link_libraries(facio_template_definition_validator PUBLIC jh::jh-toolkit)

add_library(facio_mid_lowering STATIC
    implementations/lowering/into_expander.cpp
    implementations/lowering/mid_lowering.cpp
    implementations/lowering/mid_verifier.cpp
    implementations/lowering/mid_consteval_pass.cpp
    implementations/lowering/mid_runtime_pruner.cpp
    implementations/lowering/mid_executor.cpp)
target_include_directories(facio_mid_lowering PUBLIC include PRIVATE .)
target_link_libraries(facio_mid_lowering PUBLIC jh::jh-toolkit)

add_library(facio_prerequisite_evaluator STATIC
    implementations/template_resolution/prerequisite_evaluator.cpp
    implementations/template_resolution/candidate_resolver.cpp)
target_include_directories(facio_prerequisite_evaluator PUBLIC include PRIVATE .)
target_link_libraries(facio_prerequisite_evaluator PUBLIC
    facio_high_ir facio_mid_lowering)
target_link_libraries(facio_semantic_ast PUBLIC
    facio_prerequisite_evaluator facio_template_ast_specializer)

if(FACIO_BUILD_SUBLEQ_BACKEND)
add_library(facio_subleq_op_lowering STATIC
    backends/subleq/lowering/op_lowering.cpp
    backends/subleq/lowering/op_verifier.cpp
    backends/subleq/lowering/op_executor.cpp)
target_include_directories(facio_subleq_op_lowering PUBLIC include PRIVATE .)
target_link_libraries(facio_subleq_op_lowering PUBLIC facio_mid_lowering subleq::machine_spec)

add_library(facio_subleq_machine_layout STATIC
    backends/subleq/lowering/machine_layout.cpp)
target_include_directories(facio_subleq_machine_layout PUBLIC include PRIVATE .)
target_link_libraries(facio_subleq_machine_layout PUBLIC
    facio_subleq_op_lowering subleq::machine_spec)

add_library(facio_subleq_op_machine_codegen STATIC
    backends/subleq/codegen/op_machine_codegen.cpp)
target_include_directories(facio_subleq_op_machine_codegen PUBLIC include PRIVATE .)
target_link_libraries(facio_subleq_op_machine_codegen PUBLIC
    facio_subleq_machine_layout subleq::machine_spec)
endif()

add_library(facio_bison_parser STATIC
    adapters/flex_bison/bison_parser.cpp
    ${FACIO_GENERATED_PARSER_HEADER}
    ${BISON_FacioParser_OUTPUTS})
target_include_directories(facio_bison_parser PUBLIC include PRIVATE . adapters/flex_bison ${CMAKE_CURRENT_BINARY_DIR}/generated)
target_link_libraries(facio_bison_parser PUBLIC jh::jh-toolkit)

add_library(facio_flex_scanner STATIC
    adapters/flex_bison/flex_scanner.cpp
    ${FLEX_FacioLexer_OUTPUTS})
add_dependencies(facio_flex_scanner facio_bison_parser)
target_include_directories(facio_flex_scanner PUBLIC include PRIVATE . adapters/flex_bison ${CMAKE_CURRENT_BINARY_DIR}/generated)
target_link_libraries(facio_flex_scanner PUBLIC jh::jh-toolkit)

if(FACIO_BUILD_SUBLEQ_BACKEND)
add_library(facio_subleq_json_adapter STATIC adapters/json/writer.cpp)
target_include_directories(facio_subleq_json_adapter PRIVATE .)
target_link_libraries(facio_subleq_json_adapter
    PUBLIC subleq::machine_spec
    PRIVATE nlohmann_json::nlohmann_json)
endif()

add_library(facio_language STATIC application/language.cpp)
add_library(facio::language ALIAS facio_language)
target_include_directories(facio_language PUBLIC include PRIVATE .)
target_link_libraries(facio_language PUBLIC
    facio_flex_scanner facio_bison_parser
    facio_semantic_ast facio_high_ir facio_dependent_graph
    facio_template_definition_validator
    facio_mid_lowering)

if(FACIO_BUILD_SUBLEQ_BACKEND)
add_library(facio_subleq_backend INTERFACE)
add_library(facio::subleq_backend ALIAS facio_subleq_backend)
target_include_directories(facio_subleq_backend INTERFACE include .)
target_link_libraries(facio_subleq_backend INTERFACE
    facio_language facio_subleq_op_lowering
    facio_subleq_op_machine_codegen facio_subleq_symbolic_assembler)

add_executable(facioc adapters/cli/main.cpp)
target_link_libraries(facioc PRIVATE facio::subleq_backend facio_subleq_json_adapter)
install(TARGETS facioc RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR} COMPONENT facioc)
endif()

if(BUILD_TESTING)
    add_executable(facio-language-unit ../tests/tdd/unit/language_core.cpp)
    target_include_directories(facio-language-unit PRIVATE .)
    target_link_libraries(facio-language-unit PRIVATE facio_language jh::test::jh-tiny-test)
    add_test(NAME language-core-unit COMMAND facio-language-unit)

    add_executable(facio-check-places-unit ../tests/tdd/unit/check_places.cpp)
    target_include_directories(facio-check-places-unit PRIVATE . include)
    target_link_libraries(facio-check-places-unit PRIVATE facio::language jh::test::jh-tiny-test)
    add_test(NAME check-places-unit COMMAND facio-check-places-unit)

    add_executable(facio-into-syntax-unit ../tests/tdd/unit/into_syntax.cpp)
    target_include_directories(facio-into-syntax-unit PRIVATE . include)
    target_link_libraries(facio-into-syntax-unit PRIVATE facio::language jh::test::jh-tiny-test)
    add_test(NAME into-syntax-unit COMMAND facio-into-syntax-unit)

    add_executable(facio-interleaved-syntax-unit ../tests/tdd/unit/interleaved_syntax.cpp)
    target_include_directories(facio-interleaved-syntax-unit PRIVATE . include)
    target_link_libraries(facio-interleaved-syntax-unit PRIVATE facio::language jh::test::jh-tiny-test)
    add_test(NAME interleaved-syntax-unit COMMAND facio-interleaved-syntax-unit)

    add_executable(facio-declaration-order-composed ../tests/tdd/composed/declaration_order.cpp)
    target_include_directories(facio-declaration-order-composed PRIVATE . include)
    target_link_libraries(facio-declaration-order-composed PRIVATE facio::language jh::test::jh-tiny-test)
    add_test(NAME declaration-order-composed COMMAND facio-declaration-order-composed)
    set_tests_properties(declaration-order-composed PROPERTIES TIMEOUT 30)

    add_executable(facio-template-syntax-unit ../tests/tdd/unit/template_syntax.cpp)
    target_include_directories(facio-template-syntax-unit PRIVATE . include)
    target_link_libraries(facio-template-syntax-unit PRIVATE facio::language jh::test::jh-tiny-test)
    add_test(NAME template-syntax-unit COMMAND facio-template-syntax-unit)

    add_executable(facio-initialization-syntax-unit ../tests/tdd/unit/initialization_syntax.cpp)
    target_include_directories(facio-initialization-syntax-unit PRIVATE . include)
    target_link_libraries(facio-initialization-syntax-unit PRIVATE facio::language jh::test::jh-tiny-test)
    add_test(NAME initialization-syntax-unit COMMAND facio-initialization-syntax-unit)

    add_executable(facio-initialization-composed ../tests/tdd/composed/initialization.cpp)
    target_include_directories(facio-initialization-composed PRIVATE . include)
    target_link_libraries(facio-initialization-composed PRIVATE facio::language jh::test::jh-tiny-test)
    add_test(NAME initialization-composed COMMAND facio-initialization-composed)

    add_executable(facio-template-source-unit ../tests/tdd/unit/template_source.cpp)
    target_include_directories(facio-template-source-unit PRIVATE . include)
    target_link_libraries(facio-template-source-unit PRIVATE facio::language jh::test::jh-tiny-test)
    add_test(NAME template-source-unit COMMAND facio-template-source-unit)

    add_executable(facio-dependent-graph-unit ../tests/tdd/unit/dependent_graph.cpp)
    target_include_directories(facio-dependent-graph-unit PRIVATE . include)
    target_link_libraries(facio-dependent-graph-unit PRIVATE
        facio::language facio_dependent_graph jh::test::jh-tiny-test)
    add_test(NAME dependent-graph-unit COMMAND facio-dependent-graph-unit)

    add_executable(facio-prerequisite-evaluator-composed
        ../tests/tdd/composed/prerequisite_evaluator.cpp)
    target_include_directories(facio-prerequisite-evaluator-composed PRIVATE . include)
    target_link_libraries(facio-prerequisite-evaluator-composed PRIVATE
        facio::language facio_prerequisite_evaluator jh::test::jh-tiny-test)
    add_test(NAME prerequisite-evaluator-composed COMMAND facio-prerequisite-evaluator-composed)

    add_executable(facio-high-pruner-unit ../tests/tdd/unit/high_pruner.cpp)
    target_include_directories(facio-high-pruner-unit PRIVATE . include)
    target_link_libraries(facio-high-pruner-unit PRIVATE facio_high_ir jh::test::jh-tiny-test)
    add_test(NAME high-pruner-unit COMMAND facio-high-pruner-unit)

    add_executable(facio-semantic-compactor-unit ../tests/tdd/unit/semantic_compactor.cpp)
    target_include_directories(facio-semantic-compactor-unit PRIVATE . include)
    target_link_libraries(facio-semantic-compactor-unit PRIVATE
        facio::language facio_high_ir jh::test::jh-tiny-test)
    add_test(NAME semantic-compactor-unit COMMAND facio-semantic-compactor-unit)

    add_executable(facio-binding-ids-unit ../tests/tdd/unit/binding_ids.cpp)
    target_include_directories(facio-binding-ids-unit PRIVATE . include)
    target_link_libraries(facio-binding-ids-unit PRIVATE
        facio::language facio_high_ir jh::test::jh-tiny-test)
    add_test(NAME binding-ids-unit COMMAND facio-binding-ids-unit)

    add_executable(facio-ast-specializer-unit ../tests/tdd/unit/ast_specializer.cpp)
    target_include_directories(facio-ast-specializer-unit PRIVATE . include)
    target_link_libraries(facio-ast-specializer-unit PRIVATE
        facio::language facio_template_ast_specializer jh::test::jh-tiny-test)
    add_test(NAME ast-specializer-unit COMMAND facio-ast-specializer-unit)

    add_executable(facio-template-procedure-composed
        ../tests/tdd/composed/template_procedure.cpp)
    target_include_directories(facio-template-procedure-composed PRIVATE . include)
    target_link_libraries(facio-template-procedure-composed PRIVATE
        facio::language jh::test::jh-tiny-test)
    add_test(NAME template-procedure-composed COMMAND facio-template-procedure-composed)

    add_executable(facio-into-semantic-unit ../tests/tdd/unit/into_semantic.cpp)
    target_include_directories(facio-into-semantic-unit PRIVATE . include)
    target_link_libraries(facio-into-semantic-unit PRIVATE facio::language jh::test::jh-tiny-test)
    add_test(NAME into-semantic-unit COMMAND facio-into-semantic-unit)

    add_executable(facio-into-expansion-composed ../tests/tdd/composed/into_expansion.cpp)
    target_include_directories(facio-into-expansion-composed PRIVATE . include)
    target_link_libraries(facio-into-expansion-composed PRIVATE facio::language jh::test::jh-tiny-test)
    add_test(NAME into-expansion-composed COMMAND facio-into-expansion-composed)

    add_executable(facio-target-port-unit ../tests/tdd/unit/target_port.cpp)
    target_include_directories(facio-target-port-unit PRIVATE . include)
    target_link_libraries(facio-target-port-unit PRIVATE facio::language jh::test::jh-tiny-test)
    add_test(NAME target-port-unit COMMAND facio-target-port-unit)

    if(FACIO_BUILD_SUBLEQ_BACKEND)
    add_executable(subleq-symbolic-assembler-unit ../tests/tdd/unit/symbolic_assembler.cpp)
    target_include_directories(subleq-symbolic-assembler-unit PRIVATE .)
    target_link_libraries(subleq-symbolic-assembler-unit PRIVATE
        facio_subleq_symbolic_assembler jh::test::jh-tiny-test)
    add_test(NAME symbolic-assembler-unit COMMAND subleq-symbolic-assembler-unit)

    add_library(subleq_source_reference STATIC ../tests/reference/source_evaluator.cpp)
    target_include_directories(subleq_source_reference PUBLIC . ../tests include)
    target_link_libraries(subleq_source_reference PUBLIC subleq::machine_spec)

    add_executable(subleq-compiler-tests ../tests/tdd/compiler_pipeline.cpp)
    target_include_directories(subleq-compiler-tests PRIVATE .)
    target_compile_definitions(subleq-compiler-tests PRIVATE
        SUBLEQ_MATH_FIXTURE="${PROJECT_SOURCE_DIR}/examples/grammar/math_review.facio"
        SUBLEQ_BREAKOUT_FIXTURE="${PROJECT_SOURCE_DIR}/examples/grammar/breakout_sketch.facio")
    target_link_libraries(subleq-compiler-tests PRIVATE
        facio::subleq_backend facio_subleq_json_adapter jh::test::jh-tiny-test)
    add_test(NAME compiler-pipeline COMMAND subleq-compiler-tests)

    add_executable(subleq-scanner-unit ../tests/tdd/unit/scanner.cpp)
    target_include_directories(subleq-scanner-unit PRIVATE .)
    target_link_libraries(subleq-scanner-unit PRIVATE facio_flex_scanner jh::test::jh-tiny-test)
    add_test(NAME scanner-unit COMMAND subleq-scanner-unit)

    add_executable(subleq-scanner-robust ../tests/tdd/unit/scanner_robust.cpp)
    target_include_directories(subleq-scanner-robust PRIVATE .)
    target_link_libraries(subleq-scanner-robust PRIVATE facio_flex_scanner jh::test::jh-tiny-test)
    add_test(NAME scanner-robust COMMAND subleq-scanner-robust)

    add_executable(subleq-parser-unit ../tests/tdd/unit/parser.cpp)
    target_include_directories(subleq-parser-unit PRIVATE .)
    target_link_libraries(subleq-parser-unit PRIVATE facio_bison_parser jh::test::jh-tiny-test)
    add_test(NAME parser-unit COMMAND subleq-parser-unit)

    add_executable(subleq-scanner-parser-composed ../tests/tdd/composed/scanner_parser.cpp)
    target_include_directories(subleq-scanner-parser-composed PRIVATE .)
    target_compile_definitions(subleq-scanner-parser-composed PRIVATE
        SUBLEQ_MATH_FIXTURE="${PROJECT_SOURCE_DIR}/examples/grammar/math_review.facio"
        SUBLEQ_BREAKOUT_FIXTURE="${PROJECT_SOURCE_DIR}/examples/grammar/breakout_sketch.facio")
    target_link_libraries(subleq-scanner-parser-composed PRIVATE
        facio_flex_scanner facio_bison_parser jh::test::jh-tiny-test)
    add_test(NAME scanner-parser-composed COMMAND subleq-scanner-parser-composed)

    add_executable(subleq-semantic-ast-unit ../tests/tdd/unit/semantic_ast.cpp)
    target_include_directories(subleq-semantic-ast-unit PRIVATE .)
    target_link_libraries(subleq-semantic-ast-unit PRIVATE facio_semantic_ast jh::test::jh-tiny-test)
    add_test(NAME semantic-ast-unit COMMAND subleq-semantic-ast-unit)

    add_executable(subleq-irgen-unit ../tests/tdd/unit/irgen.cpp)
    target_include_directories(subleq-irgen-unit PRIVATE .)
    target_link_libraries(subleq-irgen-unit PRIVATE facio_high_ir jh::test::jh-tiny-test)
    add_test(NAME irgen-unit COMMAND subleq-irgen-unit)
    add_executable(subleq-acyclic-graph-unit ../tests/tdd/unit/acyclic_graph.cpp)
    target_include_directories(subleq-acyclic-graph-unit PRIVATE . include)
    target_link_libraries(subleq-acyclic-graph-unit PRIVATE
        subleq::machine_spec jh::test::jh-tiny-test)
    add_test(NAME acyclic-graph-unit COMMAND subleq-acyclic-graph-unit)
    add_executable(subleq-high-sanitizer-unit ../tests/tdd/unit/high_sanitizer.cpp)
    target_include_directories(subleq-high-sanitizer-unit PRIVATE .)
    target_link_libraries(subleq-high-sanitizer-unit PRIVATE
        facio_high_ir jh::test::jh-tiny-test)
    add_test(NAME high-sanitizer-unit COMMAND subleq-high-sanitizer-unit)

    add_executable(subleq-ast-irgen-composed ../tests/tdd/composed/ast_irgen.cpp)
    target_include_directories(subleq-ast-irgen-composed PRIVATE .)
    target_compile_definitions(subleq-ast-irgen-composed PRIVATE
        SUBLEQ_MATH_FIXTURE="${PROJECT_SOURCE_DIR}/examples/grammar/math_review.facio"
        SUBLEQ_BREAKOUT_FIXTURE="${PROJECT_SOURCE_DIR}/examples/grammar/breakout_sketch.facio")
    target_link_libraries(subleq-ast-irgen-composed PRIVATE
        facio_flex_scanner facio_bison_parser
        facio_semantic_ast
        facio_high_ir facio_mid_lowering jh::test::jh-tiny-test)
    add_test(NAME ast-irgen-composed COMMAND subleq-ast-irgen-composed)

    add_executable(subleq-mid-consteval-composed ../tests/tdd/composed/mid_consteval.cpp)
    target_include_directories(subleq-mid-consteval-composed PRIVATE .)
    target_link_libraries(subleq-mid-consteval-composed PRIVATE
        facio_flex_scanner facio_bison_parser
        facio_semantic_ast facio_high_ir
        facio_mid_lowering facio_subleq_op_lowering jh::test::jh-tiny-test)
    add_test(NAME mid-consteval-composed COMMAND subleq-mid-consteval-composed)

    add_executable(subleq-ast-irgen-boundaries ../tests/tdd/composed/ast_irgen_boundaries.cpp)
    target_include_directories(subleq-ast-irgen-boundaries PRIVATE .)
    target_link_libraries(subleq-ast-irgen-boundaries PRIVATE
        facio_flex_scanner facio_bison_parser
        facio_semantic_ast facio_high_ir jh::test::jh-tiny-test)
    add_test(NAME ast-irgen-boundaries COMMAND subleq-ast-irgen-boundaries)

    add_executable(subleq-mid-lowering-unit ../tests/tdd/unit/mid_lowering.cpp)
    target_include_directories(subleq-mid-lowering-unit PRIVATE . ../tests)
    target_link_libraries(subleq-mid-lowering-unit PRIVATE
        facio_mid_lowering jh::test::jh-tiny-test)
    add_test(NAME mid-lowering-unit COMMAND subleq-mid-lowering-unit)

    add_executable(subleq-op-lowering-unit ../tests/tdd/unit/op_lowering.cpp)
    target_include_directories(subleq-op-lowering-unit PRIVATE . ../tests)
    target_link_libraries(subleq-op-lowering-unit PRIVATE
        facio_subleq_op_lowering jh::test::jh-tiny-test)
    add_test(NAME op-lowering-unit COMMAND subleq-op-lowering-unit)

    add_executable(subleq-op-machine-unit ../tests/tdd/unit/op_machine_codegen.cpp)
    target_include_directories(subleq-op-machine-unit PRIVATE . ../tests)
    target_link_libraries(subleq-op-machine-unit PRIVATE
        facio_subleq_op_machine_codegen facio_subleq_symbolic_assembler
        jh::test::jh-tiny-test)
    add_test(NAME op-machine-unit COMMAND subleq-op-machine-unit)

    add_executable(subleq-high-op-composed ../tests/tdd/composed/lowering_stage_matrix.cpp)
    target_include_directories(subleq-high-op-composed PRIVATE . ../tests)
    target_compile_definitions(subleq-high-op-composed PRIVATE SUBLEQ_STAGE_FROM_HIGH=1)
    target_link_libraries(subleq-high-op-composed PRIVATE
        facio_mid_lowering facio_subleq_op_lowering jh::test::jh-tiny-test)
    add_test(NAME high-op-composed COMMAND subleq-high-op-composed)

    add_executable(subleq-mid-execution-composed ../tests/tdd/composed/mid_execution.cpp)
    target_include_directories(subleq-mid-execution-composed PRIVATE .)
    target_link_libraries(subleq-mid-execution-composed PRIVATE
        facio_flex_scanner facio_bison_parser
        facio_semantic_ast facio_high_ir
        facio_mid_lowering jh::test::jh-tiny-test)
    add_test(NAME mid-execution-composed COMMAND subleq-mid-execution-composed)

    add_executable(subleq-source-reference-composed ../tests/tdd/composed/source_reference.cpp)
    target_include_directories(subleq-source-reference-composed PRIVATE . ../tests)
    target_link_libraries(subleq-source-reference-composed PRIVATE
        subleq_source_reference facio_flex_scanner facio_bison_parser
        facio_semantic_ast facio_high_ir
        facio_mid_lowering jh::test::jh-tiny-test)
    add_test(NAME source-reference-composed COMMAND subleq-source-reference-composed)

    add_executable(subleq-op-ir-composed ../tests/tdd/composed/op_ir.cpp)
    target_include_directories(subleq-op-ir-composed PRIVATE .)
    target_link_libraries(subleq-op-ir-composed PRIVATE
        facio_flex_scanner facio_bison_parser
        facio_semantic_ast facio_high_ir
        facio_mid_lowering facio_subleq_op_lowering
        jh::test::jh-tiny-test)
    add_test(NAME op-ir-composed COMMAND subleq-op-ir-composed)

    add_executable(subleq-op-reference ../tests/tdd/composed/op_reference.cpp)
    target_include_directories(subleq-op-reference PRIVATE . ../tests)
    target_link_libraries(subleq-op-reference PRIVATE
        subleq_source_reference facio_flex_scanner facio_bison_parser
        facio_semantic_ast facio_high_ir facio_mid_lowering
        facio_subleq_op_lowering jh::test::jh-tiny-test)
    add_test(NAME op-reference COMMAND subleq-op-reference)

    add_executable(subleq-machine-layout-composed ../tests/tdd/composed/machine_layout.cpp)
    target_include_directories(subleq-machine-layout-composed PRIVATE .)
    target_link_libraries(subleq-machine-layout-composed PRIVATE
        facio_flex_scanner facio_bison_parser
        facio_semantic_ast facio_high_ir facio_mid_lowering
        facio_subleq_machine_layout jh::test::jh-tiny-test)
    add_test(NAME machine-layout-composed COMMAND subleq-machine-layout-composed)

    add_executable(subleq-op-machine-composed ../tests/tdd/composed/op_machine.cpp)
    target_include_directories(subleq-op-machine-composed PRIVATE .)
    target_link_libraries(subleq-op-machine-composed PRIVATE
        facio_flex_scanner facio_bison_parser
        facio_semantic_ast facio_high_ir facio_mid_lowering
        facio_subleq_op_machine_codegen facio_subleq_symbolic_assembler
        jh::test::jh-tiny-test)
    add_test(NAME op-machine-composed COMMAND subleq-op-machine-composed)
    endif()
endif()
