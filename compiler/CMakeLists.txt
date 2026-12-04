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

add_library(facio_high_ir STATIC
    implementations/ir_generation/generator.cpp
    implementations/ir_generation/sanitizer.cpp)
target_include_directories(facio_high_ir PUBLIC include PRIVATE .)
target_link_libraries(facio_high_ir PUBLIC jh::jh-toolkit)

add_library(facio_mid_lowering STATIC
    implementations/lowering/mid_lowering.cpp
    implementations/lowering/mid_verifier.cpp
    implementations/lowering/mid_consteval_pass.cpp
    implementations/lowering/mid_executor.cpp)
target_include_directories(facio_mid_lowering PUBLIC include PRIVATE .)
target_link_libraries(facio_mid_lowering PUBLIC jh::jh-toolkit)

if(FACIO_BUILD_SUBLEQ_BACKEND)
add_library(facio_subleq_op_lowering STATIC
    backends/subleq/lowering/op_lowering.cpp
    backends/subleq/lowering/op_verifier.cpp
    backends/subleq/lowering/op_executor.cpp)
target_include_directories(facio_subleq_op_lowering PUBLIC include PRIVATE .)
target_link_libraries(facio_subleq_op_lowering PUBLIC subleq::machine_spec)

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
    facio_semantic_ast facio_high_ir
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
