find_package(FLEX REQUIRED)
find_package(BISON REQUIRED)

set(FACIO_GENERATED_PARSER_HEADER ${CMAKE_CURRENT_BINARY_DIR}/generated/parser.hpp)
BISON_TARGET(FacioParser adapters/flex_bison/parser.y
    ${CMAKE_CURRENT_BINARY_DIR}/generated/parser.cpp
    DEFINES_FILE ${FACIO_GENERATED_PARSER_HEADER})
FLEX_TARGET(FacioLexer adapters/flex_bison/lexer.l
    ${CMAKE_CURRENT_BINARY_DIR}/generated/lexer.cpp)
ADD_FLEX_BISON_DEPENDENCY(FacioLexer FacioParser)

add_library(facio_scope_graph STATIC implementations/semantic_ast/scope_graph.cpp)
target_include_directories(facio_scope_graph PUBLIC include PRIVATE .)
target_link_libraries(facio_scope_graph PUBLIC jh::jh-toolkit)

add_library(facio_semantic_ast STATIC
    implementations/semantic_ast/builder.cpp
    implementations/semantic_ast/loop_rules.cpp)
target_include_directories(facio_semantic_ast PUBLIC include PRIVATE .)
target_link_libraries(facio_semantic_ast PUBLIC jh::jh-toolkit facio_scope_graph)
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
target_link_libraries(facio_high_ir PUBLIC jh::jh-toolkit facio_scope_graph)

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
    implementations/lowering/mid_control_flow.cpp
    implementations/lowering/mid_scope_access.cpp
    implementations/lowering/into_expander.cpp
    implementations/lowering/mid_lowering.cpp
    implementations/lowering/mid_verifier.cpp
    implementations/lowering/mid_consteval_pass.cpp
    implementations/lowering/mid_scalar_arithmetic.cpp
    implementations/lowering/mid_scalar_facts.cpp
    implementations/lowering/mid_runtime_pruner.cpp
    implementations/lowering/mid_call_binding_planner.cpp
    implementations/lowering/mid_runtime_facts.cpp
    implementations/lowering/mid_projection_simplifier.cpp
    implementations/lowering/mid_dead_store_eliminator.cpp
    implementations/lowering/mid_zero_write_eliminator.cpp
    implementations/lowering/mid_reachability.cpp
    implementations/lowering/mid_runtime_code_pruner.cpp
    implementations/lowering/mid_transparent_scope_simplifier.cpp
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

add_library(facio_language STATIC application/language.cpp)
add_library(facio::language ALIAS facio_language)
target_include_directories(facio_language PUBLIC include PRIVATE .)
target_link_libraries(facio_language PUBLIC
    facio_flex_scanner facio_bison_parser
    facio_semantic_ast facio_dependent_graph
    facio_template_definition_validator)

if(FACIO_ENABLE_SUBLEQ_BACKEND)
    add_subdirectory(backends/subleq)
endif()
if(FACIO_ENABLE_GNU89_BACKEND)
    add_subdirectory(backends/gnu89)
endif()

if(FACIO_BUILD_CLI)
add_executable(facioc adapters/cli/main.cpp)
if(NOT FACIO_ENABLE_SUBLEQ_BACKEND)
    target_link_libraries(facioc PRIVATE facio::language)
endif()
set(_facio_backend_count 0)
if(FACIO_ENABLE_SUBLEQ_BACKEND)
    target_link_libraries(facioc PRIVATE
        facio::subleq_backend facio_subleq_json_adapter)
    target_compile_definitions(facioc PRIVATE FACIO_ENABLE_SUBLEQ_BACKEND=1)
    math(EXPR _facio_backend_count "${_facio_backend_count} + 1")
endif()
if(FACIO_ENABLE_GNU89_BACKEND)
    target_link_libraries(facioc PRIVATE facio_gnu89_backend)
    target_compile_definitions(facioc PRIVATE FACIO_ENABLE_GNU89_BACKEND=1)
    math(EXPR _facio_backend_count "${_facio_backend_count} + 1")
endif()
target_compile_definitions(facioc PRIVATE
    FACIO_ENABLED_BACKEND_COUNT=${_facio_backend_count})
install(TARGETS facioc RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR} COMPONENT facioc)
endif()

if(BUILD_TESTING)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    if(FACIO_ENABLE_SUBLEQ_BACKEND AND NOT EMSCRIPTEN)
        add_test(NAME compiler-backend-selection COMMAND ${CMAKE_COMMAND}
            "-DFACIO_SOURCE_ROOT=${CMAKE_SOURCE_DIR}"
            "-DFACIO_TEST_ROOT=${CMAKE_CURRENT_BINARY_DIR}/backend-selection"
            "-DFACIO_JH_SOURCE=${jh_toolkit_SOURCE_DIR}"
            "-DFACIO_JSON_SOURCE=${nlohmann_json_SOURCE_DIR}"
            "-DFACIO_GENERATOR=${CMAKE_GENERATOR}"
            -P "${CMAKE_SOURCE_DIR}/.github/workflows/test-scripts/verify-compiler-backends.cmake")
    endif()
    add_executable(facio-language-composed ../tests/tdd/composed/language_core.cpp)
    target_include_directories(facio-language-composed PRIVATE .)
    target_link_libraries(facio-language-composed PRIVATE facio_language jh::test::jh-tiny-test)
    add_test(NAME language-core-composed COMMAND facio-language-composed)

    add_executable(facio-mid-constant-facts-composed ../tests/tdd/composed/mid_constant_facts.cpp)
    target_include_directories(facio-mid-constant-facts-composed PRIVATE . include)
    target_compile_definitions(facio-mid-constant-facts-composed PRIVATE
        FACIO_MID_CONSTANT_FIXTURES="${CMAKE_SOURCE_DIR}/tests/fixtures/mid_constants")
    target_link_libraries(facio-mid-constant-facts-composed PRIVATE
        facio::language jh::test::jh-tiny-test)
    add_test(NAME mid-constant-facts-composed COMMAND facio-mid-constant-facts-composed)

    add_executable(facio-mid-dead-effects-composed ../tests/tdd/composed/mid_dead_effects.cpp)
    target_include_directories(facio-mid-dead-effects-composed PRIVATE . include)
    target_compile_definitions(facio-mid-dead-effects-composed PRIVATE
        FACIO_DEAD_EFFECT_FIXTURES="${CMAKE_SOURCE_DIR}/tests/fixtures/mid_dead_effects")
    target_link_libraries(facio-mid-dead-effects-composed PRIVATE
        facio::language jh::test::jh-tiny-test)
    add_test(NAME mid-dead-effects-composed COMMAND facio-mid-dead-effects-composed)

    add_executable(facio-mid-call-bindings-composed ../tests/tdd/composed/mid_call_bindings.cpp)
    target_include_directories(facio-mid-call-bindings-composed PRIVATE . include)
    target_compile_definitions(facio-mid-call-bindings-composed PRIVATE
        FACIO_CALL_BINDING_FIXTURES="${CMAKE_SOURCE_DIR}/tests/fixtures/call_bindings"
        FACIO_SOURCE_VERSION_FIXTURES="${CMAKE_SOURCE_DIR}/tests/fixtures/source_versions")
    target_link_libraries(facio-mid-call-bindings-composed PRIVATE
        facio::language jh::test::jh-tiny-test)
    add_test(NAME mid-call-bindings-composed COMMAND facio-mid-call-bindings-composed)


    add_executable(facio-mid-source-version-bindings-composed ../tests/tdd/composed/mid_source_version_bindings.cpp)
    target_include_directories(facio-mid-source-version-bindings-composed PRIVATE . include)
    target_compile_definitions(facio-mid-source-version-bindings-composed PRIVATE
        FACIO_SOURCE_VERSION_FIXTURES="${CMAKE_SOURCE_DIR}/tests/fixtures/source_versions")
    target_link_libraries(facio-mid-source-version-bindings-composed PRIVATE
        facio::language jh::test::jh-tiny-test)
    add_test(NAME mid-source-version-bindings-composed COMMAND facio-mid-source-version-bindings-composed)

    add_executable(facio-source-version-inspect ../tests/fixtures/source_versions/inspect_bindings.cpp)
    target_include_directories(facio-source-version-inspect PRIVATE . include)
    target_link_libraries(facio-source-version-inspect PRIVATE facio::language)

    if(FACIO_ENABLE_SUBLEQ_BACKEND AND FACIO_ENABLE_GNU89_BACKEND)
        add_executable(facio-subleq-divisor-proofs-composed
            ../tests/tdd/composed/subleq_divisor_proofs.cpp)
        target_include_directories(facio-subleq-divisor-proofs-composed PRIVATE . include)
        target_compile_definitions(facio-subleq-divisor-proofs-composed PRIVATE
            FACIO_MID_CONSTANT_FIXTURES="${CMAKE_SOURCE_DIR}/tests/fixtures/mid_constants"
            FACIO_DEAD_EFFECT_FIXTURES="${CMAKE_SOURCE_DIR}/tests/fixtures/mid_dead_effects")
        target_link_libraries(facio-subleq-divisor-proofs-composed PRIVATE
            facio::language facio::subleq_backend facio_gnu89_backend
            jh::test::jh-tiny-test)
        if(SUBLEQ_BUILD_RUNTIME)
            target_link_libraries(facio-subleq-divisor-proofs-composed PRIVATE
                subleq::runtime)
            target_compile_definitions(facio-subleq-divisor-proofs-composed PRIVATE
                FACIO_NATIVE_RUNTIME_TEST)
        endif()
        add_test(NAME subleq-divisor-proofs-composed COMMAND facio-subleq-divisor-proofs-composed)

        add_executable(facio-target-source-acceptance-composed
            ../tests/tdd/composed/target_source_acceptance.cpp)
        target_include_directories(facio-target-source-acceptance-composed PRIVATE . include)
        target_compile_definitions(facio-target-source-acceptance-composed PRIVATE
            FACIO_MID_CONSTANT_FIXTURES="${CMAKE_SOURCE_DIR}/tests/fixtures/mid_constants"
            FACIO_CALL_BINDING_FIXTURES="${CMAKE_SOURCE_DIR}/tests/fixtures/call_bindings")
        target_link_libraries(facio-target-source-acceptance-composed PRIVATE
            facio::language facio::subleq_backend facio_gnu89_backend
            jh::test::jh-tiny-test)
        add_test(NAME target-source-acceptance-composed COMMAND facio-target-source-acceptance-composed)
    endif()

    add_executable(facio-check-places-unit ../tests/tdd/unit/check_places.cpp)
    target_include_directories(facio-check-places-unit PRIVATE . include)
    target_link_libraries(facio-check-places-unit PRIVATE facio::language jh::test::jh-tiny-test)
    add_test(NAME check-places-unit COMMAND facio-check-places-unit)

    add_executable(facio-into-syntax-unit ../tests/tdd/unit/into_syntax.cpp)
    target_include_directories(facio-into-syntax-unit PRIVATE . include)
    target_link_libraries(facio-into-syntax-unit PRIVATE facio::language jh::test::jh-tiny-test)
    add_test(NAME into-syntax-unit COMMAND facio-into-syntax-unit)

    add_executable(facio-scope-syntax-unit ../tests/tdd/unit/scope_syntax.cpp)
    target_include_directories(facio-scope-syntax-unit PRIVATE . include)
    target_link_libraries(facio-scope-syntax-unit PRIVATE facio::language jh::test::jh-tiny-test)
    add_test(NAME scope-syntax-unit COMMAND facio-scope-syntax-unit)

    add_executable(facio-scope-frontend-composed ../tests/tdd/composed/scope_frontend.cpp)
    target_include_directories(facio-scope-frontend-composed PRIVATE . include)
    target_link_libraries(facio-scope-frontend-composed PRIVATE facio::language jh::test::jh-tiny-test)
    add_test(NAME scope-frontend-composed COMMAND facio-scope-frontend-composed)

    add_executable(facio-control-exit-composed ../tests/tdd/composed/control_exit.cpp)
    target_include_directories(facio-control-exit-composed PRIVATE . include)
    target_compile_definitions(facio-control-exit-composed PRIVATE
        FACIO_TEST_SOURCE_CALL_TRACE="${CMAKE_SOURCE_DIR}/tests/fixtures/source_call_trace.facio")
    target_link_libraries(facio-control-exit-composed PRIVATE facio::language jh::test::jh-tiny-test)
    add_test(NAME control-exit-composed COMMAND facio-control-exit-composed)

    add_executable(facio-loop-body-composed ../tests/tdd/composed/loop_body.cpp)
    target_include_directories(facio-loop-body-composed PRIVATE . include)
    target_link_libraries(facio-loop-body-composed PRIVATE facio::language jh::test::jh-tiny-test)
    add_test(NAME loop-body-composed COMMAND facio-loop-body-composed)

    add_executable(facio-loop-body-matrix ../tests/tdd/composed/loop_body_matrix.cpp)
    target_include_directories(facio-loop-body-matrix PRIVATE . include)
    target_link_libraries(facio-loop-body-matrix PRIVATE facio::language jh::test::jh-tiny-test)
    add_test(NAME loop-body-matrix COMMAND facio-loop-body-matrix)

    if(FACIO_ENABLE_GNU89_BACKEND)
    add_test(NAME gnu89-source-version-replay COMMAND ${Python3_EXECUTABLE}
        ${CMAKE_SOURCE_DIR}/tests/fixtures/source_versions/replay.py
        --compiler $<TARGET_FILE:facioc>)
    add_executable(facio-gnu89-divisor-guard-composed
        ../tests/tdd/composed/gnu89_divisor_guard.cpp)
    target_include_directories(facio-gnu89-divisor-guard-composed PRIVATE . include)
    target_link_libraries(facio-gnu89-divisor-guard-composed PRIVATE
        facio::language facio_gnu89_backend jh::test::jh-tiny-test)
    add_test(NAME gnu89-divisor-guard-composed COMMAND facio-gnu89-divisor-guard-composed)

    add_executable(facio-gnu89-frame-layout-unit ../tests/tdd/unit/gnu89_frame_layout.cpp)
    target_include_directories(facio-gnu89-frame-layout-unit PRIVATE . include)
    target_link_libraries(facio-gnu89-frame-layout-unit PRIVATE
        facio::language facio_gnu89_frame_layout jh::test::jh-tiny-test)
    add_test(NAME gnu89-frame-layout-unit COMMAND facio-gnu89-frame-layout-unit)
    endif()

    add_executable(facio-mid-runtime-facts-unit
        ../tests/tdd/unit/mid_runtime_facts.cpp)
    target_include_directories(facio-mid-runtime-facts-unit PRIVATE . include)
    target_link_libraries(facio-mid-runtime-facts-unit PRIVATE
        facio::language jh::test::jh-tiny-test)
    add_test(NAME mid-runtime-facts-unit COMMAND
        facio-mid-runtime-facts-unit)

    add_executable(facio-mid-reachability-unit
        ../tests/tdd/unit/mid_reachability.cpp)
    target_include_directories(facio-mid-reachability-unit PRIVATE . include)
    target_compile_definitions(facio-mid-reachability-unit PRIVATE
        FACIO_BREAKOUT_SOURCE_PATH="${CMAKE_SOURCE_DIR}/examples/breakout/breakout.facio")
    target_link_libraries(facio-mid-reachability-unit PRIVATE
        facio::language jh::test::jh-tiny-test)
    add_test(NAME mid-reachability-unit COMMAND
        facio-mid-reachability-unit)

    add_executable(facio-mid-transparent-scopes-composed
        ../tests/tdd/composed/mid_transparent_scopes.cpp)
    target_include_directories(facio-mid-transparent-scopes-composed PRIVATE . include)
    target_link_libraries(facio-mid-transparent-scopes-composed PRIVATE
        facio::language jh::test::jh-tiny-test)
    add_test(NAME mid-transparent-scopes-composed COMMAND
        facio-mid-transparent-scopes-composed)

    add_executable(facio-mid-contract-replay
        ../tests/tdd/composed/mid_contract_replay.cpp)
    target_include_directories(facio-mid-contract-replay PRIVATE . include)
    target_compile_definitions(facio-mid-contract-replay PRIVATE
        FACIO_CONTRACT_FIXTURES_PATH="${CMAKE_SOURCE_DIR}/tests/fixtures/mid_contract")
    target_link_libraries(facio-mid-contract-replay PRIVATE
        facio::language jh::test::jh-tiny-test)
    add_test(NAME mid-contract-replay COMMAND facio-mid-contract-replay)

    add_executable(facio-mid-borrow-contract-composed
        ../tests/tdd/composed/mid_borrow_contract.cpp)
    target_include_directories(facio-mid-borrow-contract-composed PRIVATE . include)
    target_compile_definitions(facio-mid-borrow-contract-composed PRIVATE
        FACIO_CONTRACT_FIXTURES_PATH="${CMAKE_SOURCE_DIR}/tests/fixtures/mid_contract")
    target_link_libraries(facio-mid-borrow-contract-composed PRIVATE
        facio::language jh::test::jh-tiny-test)
    add_test(NAME mid-borrow-contract-composed COMMAND
        facio-mid-borrow-contract-composed)

    add_executable(facio-mid-optimization-differential
        ../tests/tdd/composed/mid_optimization_differential.cpp)
    target_include_directories(facio-mid-optimization-differential PRIVATE . include)
    target_link_libraries(facio-mid-optimization-differential PRIVATE
        facio::language jh::test::jh-tiny-test)
    add_test(NAME mid-optimization-differential COMMAND
        facio-mid-optimization-differential)

    add_executable(facio-mid-assignment-plan-unit
        ../tests/tdd/unit/mid_assignment_plan.cpp)
    target_include_directories(facio-mid-assignment-plan-unit PRIVATE . include)
    target_link_libraries(facio-mid-assignment-plan-unit PRIVATE
        facio::language jh::test::jh-tiny-test)
    add_test(NAME mid-assignment-plan-unit COMMAND
        facio-mid-assignment-plan-unit)

    if(FACIO_ENABLE_GNU89_BACKEND)
    add_executable(facio-mid-constant-paths-composed
        ../tests/tdd/composed/mid_constant_paths.cpp)
    target_include_directories(facio-mid-constant-paths-composed PRIVATE . include)
    target_link_libraries(facio-mid-constant-paths-composed PRIVATE
        facio::language facio_gnu89_backend jh::test::jh-tiny-test)
    add_test(NAME mid-constant-paths-composed COMMAND
        facio-mid-constant-paths-composed)
    endif()

    add_executable(facio-mid-dead-stores-composed
        ../tests/tdd/composed/mid_dead_stores.cpp)
    target_include_directories(facio-mid-dead-stores-composed PRIVATE . include)
    target_link_libraries(facio-mid-dead-stores-composed PRIVATE
        facio::language jh::test::jh-tiny-test)
    add_test(NAME mid-dead-stores-composed COMMAND
        facio-mid-dead-stores-composed)

    add_executable(facio-mid-projection-composed
        ../tests/tdd/composed/mid_projection.cpp)
    target_include_directories(facio-mid-projection-composed PRIVATE . include)
    target_link_libraries(facio-mid-projection-composed PRIVATE
        facio::language jh::test::jh-tiny-test)
    add_test(NAME mid-projection-composed COMMAND facio-mid-projection-composed)

    if(FACIO_ENABLE_GNU89_BACKEND)
    add_executable(facio-gnu89-breakout-emit
        ../tests/fixtures/gnu89_breakout_emit.cpp)
    target_include_directories(facio-gnu89-breakout-emit PRIVATE . include)
    target_link_libraries(facio-gnu89-breakout-emit PRIVATE
        facio::language facio_gnu89_backend)

    set(FACIO_BREAKOUT_PROJECTION_DIR
        ${CMAKE_CURRENT_BINARY_DIR}/projection/current)
    set(FACIO_BREAKOUT_PROJECTION_C
        ${FACIO_BREAKOUT_PROJECTION_DIR}/breakout-generated.c)
    set(FACIO_BREAKOUT_PROJECTION_IR
        ${FACIO_BREAKOUT_PROJECTION_DIR}/breakout.mid.txt)
    add_custom_command(OUTPUT
            ${FACIO_BREAKOUT_PROJECTION_C} ${FACIO_BREAKOUT_PROJECTION_IR}
        COMMAND ${CMAKE_COMMAND} -E make_directory
            ${FACIO_BREAKOUT_PROJECTION_DIR}
        COMMAND $<TARGET_FILE:facio-gnu89-breakout-emit>
            ${CMAKE_SOURCE_DIR}/examples/breakout/breakout.facio
            ${FACIO_BREAKOUT_PROJECTION_C} ${FACIO_BREAKOUT_PROJECTION_IR}
        DEPENDS facio-gnu89-breakout-emit
            ${CMAKE_SOURCE_DIR}/examples/breakout/breakout.facio)
    set_source_files_properties(
        ${FACIO_BREAKOUT_PROJECTION_C}
        PROPERTIES GENERATED TRUE)

    add_library(facio-breakout-o0-object OBJECT
        ${FACIO_BREAKOUT_PROJECTION_C})
    target_compile_options(facio-breakout-o0-object PRIVATE
        -std=gnu89 -pedantic-errors -Wall -Wextra -Werror -O0)
    add_executable(facio-breakout-o0-host
        ../tests/fixtures/gnu89_breakout_replay_host.c
        $<TARGET_OBJECTS:facio-breakout-o0-object>)
    add_dependencies(facio-breakout-o0-host facio-breakout-o0-object)
    target_include_directories(facio-breakout-o0-host PRIVATE
        ${FACIO_BREAKOUT_PROJECTION_DIR})
    target_compile_options(facio-breakout-o0-host PRIVATE
        -std=gnu89 -pedantic-errors -Wall -Wextra -Werror -O0)

    add_library(facio-breakout-o3-object OBJECT
        ${FACIO_BREAKOUT_PROJECTION_C})
    target_compile_options(facio-breakout-o3-object PRIVATE
        -std=gnu89 -pedantic-errors -Wall -Wextra -Werror -O3)
    add_executable(facio-breakout-o3-host
        ../tests/fixtures/gnu89_breakout_replay_host.c
        $<TARGET_OBJECTS:facio-breakout-o3-object>)
    add_dependencies(facio-breakout-o3-host facio-breakout-o3-object)
    target_include_directories(facio-breakout-o3-host PRIVATE
        ${FACIO_BREAKOUT_PROJECTION_DIR})
    target_compile_options(facio-breakout-o3-host PRIVATE
        -std=gnu89 -pedantic-errors -Wall -Wextra -Werror -O3)

    add_test(NAME gnu89-breakout-projection-replay COMMAND
        ${Python3_EXECUTABLE}
        ${CMAKE_SOURCE_DIR}/tests/fixtures/verify_gnu89_breakout_replay.py
        $<TARGET_FILE:facio-breakout-o0-host>
        $<TARGET_FILE:facio-breakout-o3-host>)

    if(NOT EMSCRIPTEN)
        enable_language(C)
        foreach(_contract_case IN ITEMS relay twice resume private pairs inferred wait)
            set(_contract_dir ${CMAKE_CURRENT_BINARY_DIR}/mid-contract/${_contract_case})
            set(_contract_c ${_contract_dir}/contract.c)
            add_custom_command(OUTPUT ${_contract_c}
                COMMAND ${CMAKE_COMMAND} -E make_directory ${_contract_dir}
                COMMAND $<TARGET_FILE:facioc> --target gnu89
                    ${CMAKE_SOURCE_DIR}/tests/fixtures/mid_contract/${_contract_case}.facio
                    -o ${_contract_c}
                DEPENDS facioc
                    ${CMAKE_SOURCE_DIR}/tests/fixtures/mid_contract/${_contract_case}.facio)
            set_source_files_properties(${_contract_c} PROPERTIES GENERATED TRUE)
            set(_contract_object facio-mid-contract-${_contract_case}-object)
            set(_contract_host facio-mid-contract-${_contract_case}-host)
            add_library(${_contract_object} OBJECT ${_contract_c})
            target_compile_options(${_contract_object} PRIVATE
                -std=gnu89 -pedantic-errors -Wall -Wextra -Werror -O0)
            add_executable(${_contract_host}
                ../tests/fixtures/gnu89_mid_contract_host.c
                $<TARGET_OBJECTS:${_contract_object}>)
            add_dependencies(${_contract_host} ${_contract_object})
            target_include_directories(${_contract_host} PRIVATE ${_contract_dir})
            target_compile_options(${_contract_host} PRIVATE
                -std=gnu89 -pedantic-errors -Wall -Wextra -Werror -O0)
            add_test(NAME gnu89-mid-contract-${_contract_case}
                COMMAND ${_contract_host} ${_contract_case})
        endforeach()
        add_executable(facio-gnu89-emit-smoke ../tests/fixtures/gnu89_emit_smoke.cpp)
        target_include_directories(facio-gnu89-emit-smoke PRIVATE . include)
        target_compile_definitions(facio-gnu89-emit-smoke PRIVATE
            FACIO_TEST_SOURCE_CALL_TRACE="${CMAKE_SOURCE_DIR}/tests/fixtures/source_call_trace.facio")
        target_link_libraries(facio-gnu89-emit-smoke PRIVATE
            facio::language facio_gnu89_backend)

        function(facio_add_constant_path_host mode)
            set(path_dir ${CMAKE_CURRENT_BINARY_DIR}/constant-path-${mode})
            set(path_c ${path_dir}/generated.c)
            add_custom_command(OUTPUT ${path_c}
                COMMAND ${CMAKE_COMMAND} -E make_directory ${path_dir}
                COMMAND $<TARGET_FILE:facio-gnu89-emit-smoke> ${path_c} ${mode}
                DEPENDS facio-gnu89-emit-smoke)
            set_source_files_properties(${path_c} PROPERTIES GENERATED TRUE)
            foreach(level IN ITEMS 0 3)
                set(object facio-gnu89-${mode}-o${level}-object)
                set(host facio-gnu89-${mode}-o${level}-host)
                add_library(${object} OBJECT ${path_c})
                target_compile_options(${object} PRIVATE
                    -std=gnu89 -pedantic-errors -Wall -Wextra -Werror -O${level})
                add_executable(${host}
                    ../tests/fixtures/gnu89_constant_path_host.c
                    $<TARGET_OBJECTS:${object}>)
                add_dependencies(${host} ${object})
                target_include_directories(${host} PRIVATE ${path_dir})
                target_compile_definitions(${host} PRIVATE
                    FACIO_TEST_ARTIFACT="generated.c")
                if(mode STREQUAL "local-const-scalar")
                    target_compile_definitions(${host} PRIVATE
                        FACIO_TEST_SCALAR=1)
                endif()
                target_compile_options(${host} PRIVATE
                    -std=gnu89 -pedantic-errors -Wall -Wextra -Werror -O${level})
                add_test(NAME gnu89-${mode}-o${level}-host COMMAND ${host})
            endforeach()
        endfunction()
        foreach(mode IN ITEMS anon-const-index local-const-index local-const-scalar)
            facio_add_constant_path_host(${mode})
        endforeach()

        set(FACIO_GNU89_SMOKE_C ${CMAKE_CURRENT_BINARY_DIR}/gnu89-smoke.c)
        add_custom_command(OUTPUT ${FACIO_GNU89_SMOKE_C}
            COMMAND $<TARGET_FILE:facio-gnu89-emit-smoke> ${FACIO_GNU89_SMOKE_C}
            DEPENDS facio-gnu89-emit-smoke)
        set_source_files_properties(${FACIO_GNU89_SMOKE_C} PROPERTIES GENERATED TRUE)
        add_library(facio-gnu89-smoke-object OBJECT ${FACIO_GNU89_SMOKE_C})
        target_compile_options(facio-gnu89-smoke-object PRIVATE
            -std=gnu89 -pedantic-errors -Wall -Wextra -Werror -O0)
        add_executable(facio-gnu89-smoke-host
            ../tests/fixtures/gnu89_smoke_host.c
            $<TARGET_OBJECTS:facio-gnu89-smoke-object>)
        add_dependencies(facio-gnu89-smoke-host facio-gnu89-smoke-object)
        target_include_directories(facio-gnu89-smoke-host PRIVATE
            ${CMAKE_CURRENT_BINARY_DIR})
        target_compile_options(facio-gnu89-smoke-host PRIVATE
            -std=gnu89 -pedantic-errors -Wall -Wextra -Werror -O0)
        add_test(NAME gnu89-smoke-host COMMAND facio-gnu89-smoke-host)

        set(FACIO_GNU89_LOOPS_C ${CMAKE_CURRENT_BINARY_DIR}/gnu89-loops.c)
        add_custom_command(OUTPUT ${FACIO_GNU89_LOOPS_C}
            COMMAND $<TARGET_FILE:facio-gnu89-emit-smoke> ${FACIO_GNU89_LOOPS_C} loops
            DEPENDS facio-gnu89-emit-smoke)
        set_source_files_properties(${FACIO_GNU89_LOOPS_C} PROPERTIES GENERATED TRUE)
        add_library(facio-gnu89-loops-object OBJECT ${FACIO_GNU89_LOOPS_C})
        target_compile_options(facio-gnu89-loops-object PRIVATE
            -std=gnu89 -pedantic-errors -Wall -Wextra -Werror -O0)
        add_executable(facio-gnu89-loop-host
            ../tests/fixtures/gnu89_loop_host.c
            $<TARGET_OBJECTS:facio-gnu89-loops-object>)
        add_dependencies(facio-gnu89-loop-host facio-gnu89-loops-object)
        target_include_directories(facio-gnu89-loop-host PRIVATE
            ${CMAKE_CURRENT_BINARY_DIR})
        target_compile_options(facio-gnu89-loop-host PRIVATE
            -std=gnu89 -pedantic-errors -Wall -Wextra -Werror -O0)
        add_test(NAME gnu89-loop-host COMMAND facio-gnu89-loop-host)

        add_library(facio-gnu89-loops-o3-object OBJECT ${FACIO_GNU89_LOOPS_C})
        target_compile_options(facio-gnu89-loops-o3-object PRIVATE
            -std=gnu89 -pedantic-errors -Wall -Wextra -Werror -O3)
        add_executable(facio-gnu89-loop-o3-host
            ../tests/fixtures/gnu89_loop_host.c
            $<TARGET_OBJECTS:facio-gnu89-loops-o3-object>)
        add_dependencies(facio-gnu89-loop-o3-host facio-gnu89-loops-o3-object)
        target_include_directories(facio-gnu89-loop-o3-host PRIVATE
            ${CMAKE_CURRENT_BINARY_DIR})
        target_compile_options(facio-gnu89-loop-o3-host PRIVATE
            -std=gnu89 -pedantic-errors -Wall -Wextra -Werror -O3)
        add_test(NAME gnu89-loop-o3-host COMMAND facio-gnu89-loop-o3-host)

        set(FACIO_GNU89_AGGREGATE_C ${CMAKE_CURRENT_BINARY_DIR}/gnu89-aggregate.c)
        add_custom_command(OUTPUT ${FACIO_GNU89_AGGREGATE_C}
            COMMAND $<TARGET_FILE:facio-gnu89-emit-smoke>
                ${FACIO_GNU89_AGGREGATE_C} aggregate
            DEPENDS facio-gnu89-emit-smoke)
        set_source_files_properties(${FACIO_GNU89_AGGREGATE_C}
            PROPERTIES GENERATED TRUE)
        add_library(facio-gnu89-aggregate-object OBJECT ${FACIO_GNU89_AGGREGATE_C})
        target_compile_options(facio-gnu89-aggregate-object PRIVATE
            -std=gnu89 -pedantic-errors -Wall -Wextra -Werror -O0)
        add_executable(facio-gnu89-aggregate-host
            ../tests/fixtures/gnu89_aggregate_host.c
            $<TARGET_OBJECTS:facio-gnu89-aggregate-object>)
        add_dependencies(facio-gnu89-aggregate-host facio-gnu89-aggregate-object)
        target_include_directories(facio-gnu89-aggregate-host PRIVATE
            ${CMAKE_CURRENT_BINARY_DIR})
        target_compile_options(facio-gnu89-aggregate-host PRIVATE
            -std=gnu89 -pedantic-errors -Wall -Wextra -Werror -O0)
        add_test(NAME gnu89-aggregate-host COMMAND facio-gnu89-aggregate-host)

        set(FACIO_GNU89_INTO_C ${CMAKE_CURRENT_BINARY_DIR}/gnu89-into.c)
        add_custom_command(OUTPUT ${FACIO_GNU89_INTO_C}
            COMMAND $<TARGET_FILE:facio-gnu89-emit-smoke> ${FACIO_GNU89_INTO_C} into
            DEPENDS facio-gnu89-emit-smoke)
        set_source_files_properties(${FACIO_GNU89_INTO_C} PROPERTIES GENERATED TRUE)
        add_library(facio-gnu89-into-object OBJECT ${FACIO_GNU89_INTO_C})
        target_compile_options(facio-gnu89-into-object PRIVATE
            -std=gnu89 -pedantic-errors -Wall -Wextra -Werror -O0)
        add_executable(facio-gnu89-into-host
            ../tests/fixtures/gnu89_into_host.c
            $<TARGET_OBJECTS:facio-gnu89-into-object>)
        add_dependencies(facio-gnu89-into-host facio-gnu89-into-object)
        target_include_directories(facio-gnu89-into-host PRIVATE
            ${CMAKE_CURRENT_BINARY_DIR})
        target_compile_options(facio-gnu89-into-host PRIVATE
            -std=gnu89 -pedantic-errors -Wall -Wextra -Werror -O0)
        add_test(NAME gnu89-into-host COMMAND facio-gnu89-into-host)

        set(FACIO_GNU89_DYNAMIC_C ${CMAKE_CURRENT_BINARY_DIR}/gnu89-dynamic.c)
        add_custom_command(OUTPUT ${FACIO_GNU89_DYNAMIC_C}
            COMMAND $<TARGET_FILE:facio-gnu89-emit-smoke>
                ${FACIO_GNU89_DYNAMIC_C} dynamic
            DEPENDS facio-gnu89-emit-smoke)
        set_source_files_properties(${FACIO_GNU89_DYNAMIC_C}
            PROPERTIES GENERATED TRUE)
        add_library(facio-gnu89-dynamic-object OBJECT ${FACIO_GNU89_DYNAMIC_C})
        target_compile_options(facio-gnu89-dynamic-object PRIVATE
            -std=gnu89 -pedantic-errors -Wall -Wextra -Werror -O0)
        add_executable(facio-gnu89-dynamic-host
            ../tests/fixtures/gnu89_dynamic_host.c
            $<TARGET_OBJECTS:facio-gnu89-dynamic-object>)
        add_dependencies(facio-gnu89-dynamic-host facio-gnu89-dynamic-object)
        target_include_directories(facio-gnu89-dynamic-host PRIVATE
            ${CMAKE_CURRENT_BINARY_DIR})
        target_compile_options(facio-gnu89-dynamic-host PRIVATE
            -std=gnu89 -pedantic-errors -Wall -Wextra -Werror -O0)
        add_test(NAME gnu89-dynamic-host COMMAND facio-gnu89-dynamic-host)

        set(FACIO_GNU89_PARALLEL_C ${CMAKE_CURRENT_BINARY_DIR}/gnu89-parallel.c)
        add_custom_command(OUTPUT ${FACIO_GNU89_PARALLEL_C}
            COMMAND $<TARGET_FILE:facio-gnu89-emit-smoke>
                ${FACIO_GNU89_PARALLEL_C} parallel
            DEPENDS facio-gnu89-emit-smoke)
        set_source_files_properties(${FACIO_GNU89_PARALLEL_C}
            PROPERTIES GENERATED TRUE)
        add_library(facio-gnu89-parallel-object OBJECT ${FACIO_GNU89_PARALLEL_C})
        target_compile_options(facio-gnu89-parallel-object PRIVATE
            -std=gnu89 -pedantic-errors -Wall -Wextra -Werror -O0)
        add_executable(facio-gnu89-parallel-host
            ../tests/fixtures/gnu89_parallel_host.c
            $<TARGET_OBJECTS:facio-gnu89-parallel-object>)
        add_dependencies(facio-gnu89-parallel-host facio-gnu89-parallel-object)
        target_include_directories(facio-gnu89-parallel-host PRIVATE
            ${CMAKE_CURRENT_BINARY_DIR})
        target_compile_options(facio-gnu89-parallel-host PRIVATE
            -std=gnu89 -pedantic-errors -Wall -Wextra -Werror -O0)
        add_test(NAME gnu89-parallel-host COMMAND facio-gnu89-parallel-host)

        set(FACIO_GNU89_RECORD_C ${CMAKE_CURRENT_BINARY_DIR}/gnu89-record.c)
        add_custom_command(OUTPUT ${FACIO_GNU89_RECORD_C}
            COMMAND $<TARGET_FILE:facio-gnu89-emit-smoke> ${FACIO_GNU89_RECORD_C} record
            DEPENDS facio-gnu89-emit-smoke)
        set_source_files_properties(${FACIO_GNU89_RECORD_C} PROPERTIES GENERATED TRUE)
        add_library(facio-gnu89-record-object OBJECT ${FACIO_GNU89_RECORD_C})
        target_compile_options(facio-gnu89-record-object PRIVATE
            -std=gnu89 -pedantic-errors -Wall -Wextra -Werror -O0)
        add_executable(facio-gnu89-record-host
            ../tests/fixtures/gnu89_record_host.c
            $<TARGET_OBJECTS:facio-gnu89-record-object>)
        add_dependencies(facio-gnu89-record-host facio-gnu89-record-object)
        target_include_directories(facio-gnu89-record-host PRIVATE
            ${CMAKE_CURRENT_BINARY_DIR})
        target_compile_options(facio-gnu89-record-host PRIVATE
            -std=gnu89 -pedantic-errors -Wall -Wextra -Werror -O0)
        add_test(NAME gnu89-record-host COMMAND facio-gnu89-record-host)

        set(FACIO_GNU89_BOOL_INPUT_C ${CMAKE_CURRENT_BINARY_DIR}/gnu89-bool-input.c)
        add_custom_command(OUTPUT ${FACIO_GNU89_BOOL_INPUT_C}
            COMMAND $<TARGET_FILE:facio-gnu89-emit-smoke>
                ${FACIO_GNU89_BOOL_INPUT_C} bool-input
            DEPENDS facio-gnu89-emit-smoke)
        set_source_files_properties(${FACIO_GNU89_BOOL_INPUT_C}
            PROPERTIES GENERATED TRUE)
        add_library(facio-gnu89-bool-input-object OBJECT ${FACIO_GNU89_BOOL_INPUT_C})
        target_compile_options(facio-gnu89-bool-input-object PRIVATE
            -std=gnu89 -pedantic-errors -Wall -Wextra -Werror -O0)
        add_executable(facio-gnu89-bool-input-host
            ../tests/fixtures/gnu89_bool_input_host.c
            $<TARGET_OBJECTS:facio-gnu89-bool-input-object>)
        add_dependencies(facio-gnu89-bool-input-host facio-gnu89-bool-input-object)
        target_include_directories(facio-gnu89-bool-input-host PRIVATE
            ${CMAKE_CURRENT_BINARY_DIR})
        target_compile_options(facio-gnu89-bool-input-host PRIVATE
            -std=gnu89 -pedantic-errors -Wall -Wextra -Werror -O0)
        add_test(NAME gnu89-bool-input-host COMMAND facio-gnu89-bool-input-host)

        set(FACIO_GNU89_INPUT_EVENTS_C
            ${CMAKE_CURRENT_BINARY_DIR}/gnu89-input-events.c)
        add_custom_command(OUTPUT ${FACIO_GNU89_INPUT_EVENTS_C}
            COMMAND $<TARGET_FILE:facio-gnu89-emit-smoke>
                ${FACIO_GNU89_INPUT_EVENTS_C} input-events
            DEPENDS facio-gnu89-emit-smoke)
        set_source_files_properties(${FACIO_GNU89_INPUT_EVENTS_C}
            PROPERTIES GENERATED TRUE)
        add_library(facio-gnu89-input-events-object OBJECT
            ${FACIO_GNU89_INPUT_EVENTS_C})
        target_compile_options(facio-gnu89-input-events-object PRIVATE
            -std=gnu89 -pedantic-errors -Wall -Wextra -Werror -O0)
        add_executable(facio-gnu89-input-events-host
            ../tests/fixtures/gnu89_input_events_host.c
            $<TARGET_OBJECTS:facio-gnu89-input-events-object>)
        add_dependencies(facio-gnu89-input-events-host
            facio-gnu89-input-events-object)
        target_include_directories(facio-gnu89-input-events-host PRIVATE
            ${CMAKE_CURRENT_BINARY_DIR})
        target_compile_options(facio-gnu89-input-events-host PRIVATE
            -std=gnu89 -pedantic-errors -Wall -Wextra -Werror -O0)
        add_test(NAME gnu89-input-events-host COMMAND
            facio-gnu89-input-events-host)

        set(FACIO_GNU89_FAULT_PATH_C
            ${CMAKE_CURRENT_BINARY_DIR}/gnu89-fault-path.c)
        add_custom_command(OUTPUT ${FACIO_GNU89_FAULT_PATH_C}
            COMMAND $<TARGET_FILE:facio-gnu89-emit-smoke>
                ${FACIO_GNU89_FAULT_PATH_C} fault-path
            DEPENDS facio-gnu89-emit-smoke
                ${CMAKE_SOURCE_DIR}/tests/fixtures/source_call_trace.facio)
        set_source_files_properties(${FACIO_GNU89_FAULT_PATH_C}
            PROPERTIES GENERATED TRUE)
        add_library(facio-gnu89-fault-path-object OBJECT
            ${FACIO_GNU89_FAULT_PATH_C})
        target_compile_options(facio-gnu89-fault-path-object PRIVATE
            -std=gnu89 -pedantic-errors -Wall -Wextra -Werror -O0)
        add_executable(facio-gnu89-fault-path-host
            ../tests/fixtures/gnu89_fault_path_host.c
            $<TARGET_OBJECTS:facio-gnu89-fault-path-object>)
        add_dependencies(facio-gnu89-fault-path-host
            facio-gnu89-fault-path-object)
        target_include_directories(facio-gnu89-fault-path-host PRIVATE
            ${CMAKE_CURRENT_BINARY_DIR})
        target_compile_options(facio-gnu89-fault-path-host PRIVATE
            -std=gnu89 -pedantic-errors -Wall -Wextra -Werror -O0)
        add_test(NAME gnu89-fault-path-host COMMAND
            facio-gnu89-fault-path-host)

        set(FACIO_GNU89_GLOBAL_INIT_C
            ${CMAKE_CURRENT_BINARY_DIR}/gnu89-global-init.c)
        add_custom_command(OUTPUT ${FACIO_GNU89_GLOBAL_INIT_C}
            COMMAND $<TARGET_FILE:facio-gnu89-emit-smoke>
                ${FACIO_GNU89_GLOBAL_INIT_C} global-init
            DEPENDS facio-gnu89-emit-smoke)
        set_source_files_properties(${FACIO_GNU89_GLOBAL_INIT_C}
            PROPERTIES GENERATED TRUE)
        add_library(facio-gnu89-global-init-object OBJECT
            ${FACIO_GNU89_GLOBAL_INIT_C})
        target_compile_options(facio-gnu89-global-init-object PRIVATE
            -std=gnu89 -pedantic-errors -Wall -Wextra -Werror -O0)
        add_executable(facio-gnu89-global-init-host
            ../tests/fixtures/gnu89_global_init_host.c
            $<TARGET_OBJECTS:facio-gnu89-global-init-object>)
        add_dependencies(facio-gnu89-global-init-host
            facio-gnu89-global-init-object)
        target_include_directories(facio-gnu89-global-init-host PRIVATE
            ${CMAKE_CURRENT_BINARY_DIR})
        target_compile_options(facio-gnu89-global-init-host PRIVATE
            -std=gnu89 -pedantic-errors -Wall -Wextra -Werror -O0)
        add_test(NAME gnu89-global-init-host COMMAND
            facio-gnu89-global-init-host)

        set(FACIO_GNU89_SCOPE_TRACE_C
            ${CMAKE_CURRENT_BINARY_DIR}/gnu89-scope-trace.c)
        add_custom_command(OUTPUT ${FACIO_GNU89_SCOPE_TRACE_C}
            COMMAND $<TARGET_FILE:facioc> --target gnu89
                ${CMAKE_SOURCE_DIR}/tests/fixtures/scope_trace.facio
                -o ${FACIO_GNU89_SCOPE_TRACE_C}
            DEPENDS facioc ${CMAKE_SOURCE_DIR}/tests/fixtures/scope_trace.facio)
        set_source_files_properties(${FACIO_GNU89_SCOPE_TRACE_C}
            PROPERTIES GENERATED TRUE)
        add_library(facio-gnu89-scope-trace-object OBJECT
            ${FACIO_GNU89_SCOPE_TRACE_C})
        target_compile_options(facio-gnu89-scope-trace-object PRIVATE
            -std=gnu89 -pedantic-errors -Wall -Wextra -Werror -O0)
        add_executable(facio-gnu89-scope-trace-host
            ../tests/fixtures/gnu89_scope_trace_host.c
            $<TARGET_OBJECTS:facio-gnu89-scope-trace-object>)
        add_dependencies(facio-gnu89-scope-trace-host
            facio-gnu89-scope-trace-object)
        target_include_directories(facio-gnu89-scope-trace-host PRIVATE
            ${CMAKE_CURRENT_BINARY_DIR})
        target_compile_options(facio-gnu89-scope-trace-host PRIVATE
            -std=gnu89 -pedantic-errors -Wall -Wextra -Werror -O0)
        add_test(NAME gnu89-scope-trace-host COMMAND
            facio-gnu89-scope-trace-host)

        set(FACIO_GNU89_INPUT_ATOMICITY_C
            ${CMAKE_CURRENT_BINARY_DIR}/gnu89-input-atomicity.c)
        add_custom_command(OUTPUT ${FACIO_GNU89_INPUT_ATOMICITY_C}
            COMMAND $<TARGET_FILE:facioc> --target gnu89
                ${CMAKE_SOURCE_DIR}/tests/fixtures/gnu89_input_atomicity.facio
                -o ${FACIO_GNU89_INPUT_ATOMICITY_C}
            DEPENDS facioc ${CMAKE_SOURCE_DIR}/tests/fixtures/gnu89_input_atomicity.facio)
        set_source_files_properties(${FACIO_GNU89_INPUT_ATOMICITY_C}
            PROPERTIES GENERATED TRUE)
        foreach(level IN ITEMS 0 3)
            set(object facio-gnu89-input-atomicity-o${level}-object)
            set(host facio-gnu89-input-atomicity-o${level}-host)
            add_library(${object} OBJECT ${FACIO_GNU89_INPUT_ATOMICITY_C})
            target_compile_options(${object} PRIVATE
                -std=gnu89 -pedantic-errors -Wall -Wextra -Werror -O${level})
            add_executable(${host}
                ../tests/fixtures/gnu89_input_atomicity_host.c
                $<TARGET_OBJECTS:${object}>)
            add_dependencies(${host} ${object})
            target_include_directories(${host} PRIVATE ${CMAKE_CURRENT_BINARY_DIR})
            target_compile_options(${host} PRIVATE
                -std=gnu89 -pedantic-errors -Wall -Wextra -Werror -O${level})
            add_test(NAME gnu89-input-atomicity-o${level}-host COMMAND ${host})
        endforeach()

        set(FACIO_GNU89_INPUT_ATOMICITY_EVENTS_C
            ${CMAKE_CURRENT_BINARY_DIR}/gnu89-input-atomicity-events.c)
        add_custom_command(OUTPUT ${FACIO_GNU89_INPUT_ATOMICITY_EVENTS_C}
            COMMAND $<TARGET_FILE:facioc> --target gnu89
                ${CMAKE_SOURCE_DIR}/tests/fixtures/gnu89_input_atomicity_events.facio
                -o ${FACIO_GNU89_INPUT_ATOMICITY_EVENTS_C}
            DEPENDS facioc ${CMAKE_SOURCE_DIR}/tests/fixtures/gnu89_input_atomicity_events.facio)
        set_source_files_properties(${FACIO_GNU89_INPUT_ATOMICITY_EVENTS_C}
            PROPERTIES GENERATED TRUE)
        foreach(level IN ITEMS 0 3)
            set(object facio-gnu89-input-events-o${level}-object)
            set(host facio-gnu89-input-events-o${level}-host)
            add_library(${object} OBJECT ${FACIO_GNU89_INPUT_ATOMICITY_EVENTS_C})
            target_compile_options(${object} PRIVATE
                -std=gnu89 -pedantic-errors -Wall -Wextra -Werror -O${level})
            add_executable(${host}
                ../tests/fixtures/gnu89_input_atomicity_events_host.c
                $<TARGET_OBJECTS:${object}>)
            add_dependencies(${host} ${object})
            target_include_directories(${host} PRIVATE ${CMAKE_CURRENT_BINARY_DIR})
            target_compile_options(${host} PRIVATE
                -std=gnu89 -pedantic-errors -Wall -Wextra -Werror -O${level})
            add_test(NAME gnu89-input-events-o${level}-host COMMAND ${host})
        endforeach()

        set(FACIO_GNU89_INPUT_ATOMICITY_WAIT_C
            ${CMAKE_CURRENT_BINARY_DIR}/gnu89-input-atomicity-wait.c)
        add_custom_command(OUTPUT ${FACIO_GNU89_INPUT_ATOMICITY_WAIT_C}
            COMMAND $<TARGET_FILE:facioc> --target gnu89
                ${CMAKE_SOURCE_DIR}/tests/fixtures/gnu89_input_atomicity_wait.facio
                -o ${FACIO_GNU89_INPUT_ATOMICITY_WAIT_C}
            DEPENDS facioc ${CMAKE_SOURCE_DIR}/tests/fixtures/gnu89_input_atomicity_wait.facio)
        set_source_files_properties(${FACIO_GNU89_INPUT_ATOMICITY_WAIT_C}
            PROPERTIES GENERATED TRUE)
        foreach(level IN ITEMS 0 3)
            set(object facio-gnu89-input-wait-o${level}-object)
            set(host facio-gnu89-input-wait-o${level}-host)
            add_library(${object} OBJECT ${FACIO_GNU89_INPUT_ATOMICITY_WAIT_C})
            target_compile_options(${object} PRIVATE
                -std=gnu89 -pedantic-errors -Wall -Wextra -Werror -O${level})
            add_executable(${host}
                ../tests/fixtures/gnu89_input_atomicity_wait_host.c
                $<TARGET_OBJECTS:${object}>)
            add_dependencies(${host} ${object})
            target_include_directories(${host} PRIVATE ${CMAKE_CURRENT_BINARY_DIR})
            target_compile_options(${host} PRIVATE
                -std=gnu89 -pedantic-errors -Wall -Wextra -Werror -O${level})
            add_test(NAME gnu89-input-wait-o${level}-host COMMAND ${host})
        endforeach()

        set(FACIO_GNU89_ARITHMETIC_C
            ${CMAKE_CURRENT_BINARY_DIR}/gnu89-arithmetic.c)
        add_custom_command(OUTPUT ${FACIO_GNU89_ARITHMETIC_C}
            COMMAND $<TARGET_FILE:facio-gnu89-emit-smoke>
                ${FACIO_GNU89_ARITHMETIC_C} arithmetic
            DEPENDS facio-gnu89-emit-smoke)
        set_source_files_properties(${FACIO_GNU89_ARITHMETIC_C}
            PROPERTIES GENERATED TRUE)
        add_library(facio-gnu89-arithmetic-object OBJECT
            ${FACIO_GNU89_ARITHMETIC_C})
        target_compile_options(facio-gnu89-arithmetic-object PRIVATE
            -std=gnu89 -pedantic-errors -Wall -Wextra -Werror -O0)
        add_executable(facio-gnu89-arithmetic-host
            ../tests/fixtures/gnu89_arithmetic_host.c
            $<TARGET_OBJECTS:facio-gnu89-arithmetic-object>)
        add_dependencies(facio-gnu89-arithmetic-host
            facio-gnu89-arithmetic-object)
        target_include_directories(facio-gnu89-arithmetic-host PRIVATE
            ${CMAKE_CURRENT_BINARY_DIR})
        target_compile_options(facio-gnu89-arithmetic-host PRIVATE
            -std=gnu89 -pedantic-errors -Wall -Wextra -Werror -O0)
        add_test(NAME gnu89-arithmetic-host COMMAND
            facio-gnu89-arithmetic-host)
        add_library(facio-gnu89-arithmetic-o3-object OBJECT
            ${FACIO_GNU89_ARITHMETIC_C})
        target_compile_options(facio-gnu89-arithmetic-o3-object PRIVATE
            -std=gnu89 -pedantic-errors -Wall -Wextra -Werror -O3)
        add_executable(facio-gnu89-arithmetic-o3-host
            ../tests/fixtures/gnu89_arithmetic_host.c
            $<TARGET_OBJECTS:facio-gnu89-arithmetic-o3-object>)
        add_dependencies(facio-gnu89-arithmetic-o3-host
            facio-gnu89-arithmetic-o3-object)
        target_include_directories(facio-gnu89-arithmetic-o3-host PRIVATE
            ${CMAKE_CURRENT_BINARY_DIR})
        target_compile_options(facio-gnu89-arithmetic-o3-host PRIVATE
            -std=gnu89 -pedantic-errors -Wall -Wextra -Werror -O3)
        add_test(NAME gnu89-arithmetic-o3-host COMMAND
            facio-gnu89-arithmetic-o3-host)

        set(FACIO_GNU89_DIVIDE_ZERO_C
            ${CMAKE_CURRENT_BINARY_DIR}/gnu89-divide-zero.c)
        add_custom_command(OUTPUT ${FACIO_GNU89_DIVIDE_ZERO_C}
            COMMAND $<TARGET_FILE:facio-gnu89-emit-smoke>
                ${FACIO_GNU89_DIVIDE_ZERO_C} divide-zero
            DEPENDS facio-gnu89-emit-smoke)
        set_source_files_properties(${FACIO_GNU89_DIVIDE_ZERO_C}
            PROPERTIES GENERATED TRUE)
        add_library(facio-gnu89-divide-zero-object OBJECT
            ${FACIO_GNU89_DIVIDE_ZERO_C})
        target_compile_options(facio-gnu89-divide-zero-object PRIVATE
            -std=gnu89 -pedantic-errors -Wall -Wextra -Werror -O0)
        add_executable(facio-gnu89-divide-zero-host
            ../tests/fixtures/gnu89_divide_zero_host.c
            $<TARGET_OBJECTS:facio-gnu89-divide-zero-object>)
        add_dependencies(facio-gnu89-divide-zero-host
            facio-gnu89-divide-zero-object)
        target_include_directories(facio-gnu89-divide-zero-host PRIVATE
            ${CMAKE_CURRENT_BINARY_DIR})
        target_compile_options(facio-gnu89-divide-zero-host PRIVATE
            -std=gnu89 -pedantic-errors -Wall -Wextra -Werror -O0)
        add_test(NAME gnu89-divide-zero-host COMMAND
            facio-gnu89-divide-zero-host)

        set(FACIO_GNU89_LARGE_COPY_C
            ${CMAKE_CURRENT_BINARY_DIR}/gnu89-large-copy.c)
        add_custom_command(OUTPUT ${FACIO_GNU89_LARGE_COPY_C}
            COMMAND $<TARGET_FILE:facio-gnu89-emit-smoke>
                ${FACIO_GNU89_LARGE_COPY_C} large-copy
            DEPENDS facio-gnu89-emit-smoke)
        set_source_files_properties(${FACIO_GNU89_LARGE_COPY_C}
            PROPERTIES GENERATED TRUE)
        add_library(facio-gnu89-large-copy-object OBJECT
            ${FACIO_GNU89_LARGE_COPY_C})
        target_compile_options(facio-gnu89-large-copy-object PRIVATE
            -std=gnu89 -pedantic-errors -Wall -Wextra -Werror -O0)
        add_executable(facio-gnu89-large-copy-host
            ../tests/fixtures/gnu89_large_copy_host.c
            $<TARGET_OBJECTS:facio-gnu89-large-copy-object>)
        add_dependencies(facio-gnu89-large-copy-host
            facio-gnu89-large-copy-object)
        target_include_directories(facio-gnu89-large-copy-host PRIVATE
            ${CMAKE_CURRENT_BINARY_DIR})
        target_compile_options(facio-gnu89-large-copy-host PRIVATE
            -std=gnu89 -pedantic-errors -Wall -Wextra -Werror -O0)
        add_test(NAME gnu89-large-copy-host COMMAND
            facio-gnu89-large-copy-host)
        add_library(facio-gnu89-large-copy-o3-object OBJECT
            ${FACIO_GNU89_LARGE_COPY_C})
        target_compile_options(facio-gnu89-large-copy-o3-object PRIVATE
            -std=gnu89 -pedantic-errors -Wall -Wextra -Werror -O3)
        add_executable(facio-gnu89-large-copy-o3-host
            ../tests/fixtures/gnu89_large_copy_host.c
            $<TARGET_OBJECTS:facio-gnu89-large-copy-o3-object>)
        add_dependencies(facio-gnu89-large-copy-o3-host
            facio-gnu89-large-copy-o3-object)
        target_include_directories(facio-gnu89-large-copy-o3-host PRIVATE
            ${CMAKE_CURRENT_BINARY_DIR})
        target_compile_options(facio-gnu89-large-copy-o3-host PRIVATE
            -std=gnu89 -pedantic-errors -Wall -Wextra -Werror -O3)
        add_test(NAME gnu89-large-copy-o3-host COMMAND
            facio-gnu89-large-copy-o3-host)

        set(FACIO_GNU89_EMPTY_ROOTS_C
            ${CMAKE_CURRENT_BINARY_DIR}/gnu89-empty-roots.c)
        add_custom_command(OUTPUT ${FACIO_GNU89_EMPTY_ROOTS_C}
            COMMAND $<TARGET_FILE:facio-gnu89-emit-smoke>
                ${FACIO_GNU89_EMPTY_ROOTS_C} empty-roots
            DEPENDS facio-gnu89-emit-smoke)
        set_source_files_properties(${FACIO_GNU89_EMPTY_ROOTS_C}
            PROPERTIES GENERATED TRUE)
        add_library(facio-gnu89-empty-roots-object OBJECT
            ${FACIO_GNU89_EMPTY_ROOTS_C})
        target_compile_options(facio-gnu89-empty-roots-object PRIVATE
            -std=gnu89 -pedantic-errors -Wall -Wextra -Werror -O0)
        add_executable(facio-gnu89-empty-roots-host
            ../tests/fixtures/gnu89_empty_roots_host.c
            $<TARGET_OBJECTS:facio-gnu89-empty-roots-object>)
        add_dependencies(facio-gnu89-empty-roots-host
            facio-gnu89-empty-roots-object)
        target_include_directories(facio-gnu89-empty-roots-host PRIVATE
            ${CMAKE_CURRENT_BINARY_DIR})
        target_compile_options(facio-gnu89-empty-roots-host PRIVATE
            -std=gnu89 -pedantic-errors -Wall -Wextra -Werror -O0)
        add_test(NAME gnu89-empty-roots-host COMMAND
            facio-gnu89-empty-roots-host)

        set(FACIO_GNU89_HOST_CONTRACT_C
            ${CMAKE_CURRENT_BINARY_DIR}/gnu89-host-contract.c)
        add_custom_command(OUTPUT ${FACIO_GNU89_HOST_CONTRACT_C}
            COMMAND $<TARGET_FILE:facioc> --target gnu89
                ${CMAKE_SOURCE_DIR}/tests/fixtures/gnu89_host_contract.facio
                -o ${FACIO_GNU89_HOST_CONTRACT_C}
            DEPENDS facioc ${CMAKE_SOURCE_DIR}/tests/fixtures/gnu89_host_contract.facio)
        set_source_files_properties(${FACIO_GNU89_HOST_CONTRACT_C}
            PROPERTIES GENERATED TRUE)
        add_library(facio-gnu89-host-contract-object OBJECT
            ${FACIO_GNU89_HOST_CONTRACT_C})
        target_compile_options(facio-gnu89-host-contract-object PRIVATE
            -std=gnu89 -pedantic-errors -Wall -Wextra -Werror -O0)
        add_executable(facio-gnu89-host-contract-host
            ../tests/fixtures/gnu89_host_contract_host.c
            $<TARGET_OBJECTS:facio-gnu89-host-contract-object>)
        add_dependencies(facio-gnu89-host-contract-host
            facio-gnu89-host-contract-object)
        target_include_directories(facio-gnu89-host-contract-host PRIVATE
            ${CMAKE_CURRENT_BINARY_DIR})
        target_compile_options(facio-gnu89-host-contract-host PRIVATE
            -std=gnu89 -pedantic-errors -Wall -Wextra -Werror -O0)
        add_test(NAME gnu89-host-contract-host COMMAND
            facio-gnu89-host-contract-host)
        add_library(facio-gnu89-host-contract-o3-object OBJECT
            ${FACIO_GNU89_HOST_CONTRACT_C})
        target_compile_options(facio-gnu89-host-contract-o3-object PRIVATE
            -std=gnu89 -pedantic-errors -Wall -Wextra -Werror -O3)
        add_executable(facio-gnu89-host-contract-o3-host
            ../tests/fixtures/gnu89_host_contract_host.c
            $<TARGET_OBJECTS:facio-gnu89-host-contract-o3-object>)
        add_dependencies(facio-gnu89-host-contract-o3-host
            facio-gnu89-host-contract-o3-object)
        target_include_directories(facio-gnu89-host-contract-o3-host PRIVATE
            ${CMAKE_CURRENT_BINARY_DIR})
        target_compile_options(facio-gnu89-host-contract-o3-host PRIVATE
            -std=gnu89 -pedantic-errors -Wall -Wextra -Werror -O3)
        add_test(NAME gnu89-host-contract-o3-host COMMAND
            facio-gnu89-host-contract-o3-host)
        add_test(NAME gnu89-flat-structure-self-test COMMAND
            ${Python3_EXECUTABLE}
            ${CMAKE_SOURCE_DIR}/tests/fixtures/verify_gnu89_structure.py
            --self-test)
        add_test(NAME gnu89-flat-structure COMMAND
            ${Python3_EXECUTABLE}
            ${CMAKE_SOURCE_DIR}/tests/fixtures/verify_gnu89_structure.py
            ${FACIO_GNU89_SMOKE_C}
            ${FACIO_GNU89_LOOPS_C}
            ${FACIO_GNU89_AGGREGATE_C}
            ${FACIO_GNU89_INTO_C}
            ${FACIO_GNU89_DYNAMIC_C}
            ${FACIO_GNU89_PARALLEL_C}
            ${FACIO_GNU89_RECORD_C}
            ${FACIO_GNU89_BOOL_INPUT_C}
            ${FACIO_GNU89_INPUT_EVENTS_C}
            ${FACIO_GNU89_FAULT_PATH_C}
            ${FACIO_GNU89_GLOBAL_INIT_C}
            ${FACIO_GNU89_LARGE_COPY_C}
            ${FACIO_GNU89_EMPTY_ROOTS_C}
            ${FACIO_GNU89_HOST_CONTRACT_C}
            ${FACIO_BREAKOUT_PROJECTION_C}
            ${FACIO_GNU89_SCOPE_TRACE_C}
            ${FACIO_GNU89_ARITHMETIC_C}
            ${FACIO_GNU89_DIVIDE_ZERO_C})
    endif()
    endif()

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

    add_executable(facio-template-source-composed ../tests/tdd/composed/template_source.cpp)
    target_include_directories(facio-template-source-composed PRIVATE . include)
    target_link_libraries(facio-template-source-composed PRIVATE facio::language jh::test::jh-tiny-test)
    add_test(NAME template-source-composed COMMAND facio-template-source-composed)

    add_executable(facio-dependent-graph-unit ../tests/tdd/unit/dependent_graph.cpp)
    target_include_directories(facio-dependent-graph-unit PRIVATE . include)
    target_link_libraries(facio-dependent-graph-unit PRIVATE
        facio::language jh::test::jh-tiny-test)
    add_test(NAME dependent-graph-unit COMMAND facio-dependent-graph-unit)

    add_executable(facio-prerequisite-evaluator-composed
        ../tests/tdd/composed/prerequisite_evaluator.cpp)
    target_include_directories(facio-prerequisite-evaluator-composed PRIVATE . include)
    target_link_libraries(facio-prerequisite-evaluator-composed PRIVATE
        facio::language jh::test::jh-tiny-test)
    add_test(NAME prerequisite-evaluator-composed COMMAND facio-prerequisite-evaluator-composed)

    add_executable(facio-high-pruner-unit ../tests/tdd/unit/high_pruner.cpp)
    target_include_directories(facio-high-pruner-unit PRIVATE . include)
    target_link_libraries(facio-high-pruner-unit PRIVATE facio_high_ir jh::test::jh-tiny-test)
    add_test(NAME high-pruner-unit COMMAND facio-high-pruner-unit)

    add_executable(facio-semantic-compactor-unit ../tests/tdd/unit/semantic_compactor.cpp)
    target_include_directories(facio-semantic-compactor-unit PRIVATE . include)
    target_link_libraries(facio-semantic-compactor-unit PRIVATE
        facio::language jh::test::jh-tiny-test)
    add_test(NAME semantic-compactor-unit COMMAND facio-semantic-compactor-unit)

    add_executable(facio-binding-ids-composed ../tests/tdd/composed/binding_ids.cpp)
    target_include_directories(facio-binding-ids-composed PRIVATE . include)
    target_link_libraries(facio-binding-ids-composed PRIVATE
        facio::language jh::test::jh-tiny-test)
    add_test(NAME binding-ids-composed COMMAND facio-binding-ids-composed)

    add_executable(facio-ast-specializer-unit ../tests/tdd/unit/ast_specializer.cpp)
    target_include_directories(facio-ast-specializer-unit PRIVATE . include)
    target_link_libraries(facio-ast-specializer-unit PRIVATE
        facio::language jh::test::jh-tiny-test)
    add_test(NAME ast-specializer-unit COMMAND facio-ast-specializer-unit)

    add_executable(facio-template-procedure-composed
        ../tests/tdd/composed/template_procedure.cpp)
    target_include_directories(facio-template-procedure-composed PRIVATE . include)
    target_link_libraries(facio-template-procedure-composed PRIVATE
        facio::language jh::test::jh-tiny-test)
    add_test(NAME template-procedure-composed COMMAND facio-template-procedure-composed)

    add_executable(facio-into-semantic-composed ../tests/tdd/composed/into_semantic.cpp)
    target_include_directories(facio-into-semantic-composed PRIVATE . include)
    target_link_libraries(facio-into-semantic-composed PRIVATE facio::language jh::test::jh-tiny-test)
    add_test(NAME into-semantic-composed COMMAND facio-into-semantic-composed)

    add_executable(facio-into-expansion-composed ../tests/tdd/composed/into_expansion.cpp)
    target_include_directories(facio-into-expansion-composed PRIVATE . include)
    target_link_libraries(facio-into-expansion-composed PRIVATE facio::language jh::test::jh-tiny-test)
    add_test(NAME into-expansion-composed COMMAND facio-into-expansion-composed)

    add_executable(facio-target-port-composed ../tests/tdd/composed/target_port.cpp)
    target_include_directories(facio-target-port-composed PRIVATE . include)
    target_link_libraries(facio-target-port-composed PRIVATE facio::language jh::test::jh-tiny-test)
    add_test(NAME target-port-composed COMMAND facio-target-port-composed)

    if(FACIO_ENABLE_SUBLEQ_BACKEND)
    add_executable(facio-subleq-borrow-layout-composed
        ../tests/tdd/composed/subleq_borrow_layout.cpp)
    target_include_directories(facio-subleq-borrow-layout-composed PRIVATE . include)
    target_link_libraries(facio-subleq-borrow-layout-composed PRIVATE
        facio::language facio_subleq_machine_layout jh::test::jh-tiny-test)
    add_test(NAME subleq-borrow-layout-composed COMMAND
        facio-subleq-borrow-layout-composed)

    add_executable(facio-op-borrow-composed
        ../tests/tdd/composed/op_borrow.cpp)
    target_include_directories(facio-op-borrow-composed PRIVATE . include)
    target_link_libraries(facio-op-borrow-composed PRIVATE
        facio::language facio_subleq_op_lowering jh::test::jh-tiny-test)
    add_test(NAME op-borrow-composed COMMAND facio-op-borrow-composed)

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
        FACIO_AGGREGATE_MOTION_FIXTURE="${PROJECT_SOURCE_DIR}/tests/fixtures/aggregates/aggregate_motion.facio"
        SUBLEQ_BREAKOUT_FIXTURE="${PROJECT_SOURCE_DIR}/tests/fixtures/host_io/breakout_sketch.facio")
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
        FACIO_AGGREGATE_MOTION_FIXTURE="${PROJECT_SOURCE_DIR}/tests/fixtures/aggregates/aggregate_motion.facio"
        SUBLEQ_BREAKOUT_FIXTURE="${PROJECT_SOURCE_DIR}/tests/fixtures/host_io/breakout_sketch.facio")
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
        FACIO_AGGREGATE_MOTION_FIXTURE="${PROJECT_SOURCE_DIR}/tests/fixtures/aggregates/aggregate_motion.facio"
        SUBLEQ_BREAKOUT_FIXTURE="${PROJECT_SOURCE_DIR}/tests/fixtures/host_io/breakout_sketch.facio")
    target_link_libraries(subleq-ast-irgen-composed PRIVATE
        facio_flex_scanner facio_bison_parser
        facio_semantic_ast jh::test::jh-tiny-test)
    add_test(NAME ast-irgen-composed COMMAND subleq-ast-irgen-composed)

    add_executable(subleq-mid-consteval-composed ../tests/tdd/composed/mid_consteval.cpp)
    target_include_directories(subleq-mid-consteval-composed PRIVATE .)
    target_link_libraries(subleq-mid-consteval-composed PRIVATE
        facio_flex_scanner facio_bison_parser
        facio_semantic_ast facio_subleq_op_lowering jh::test::jh-tiny-test)
    add_test(NAME mid-consteval-composed COMMAND subleq-mid-consteval-composed)

    add_executable(subleq-ast-irgen-boundaries ../tests/tdd/composed/ast_irgen_boundaries.cpp)
    target_include_directories(subleq-ast-irgen-boundaries PRIVATE .)
    target_link_libraries(subleq-ast-irgen-boundaries PRIVATE
        facio_flex_scanner facio_bison_parser
        facio_semantic_ast jh::test::jh-tiny-test)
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
        facio_subleq_op_lowering jh::test::jh-tiny-test)
    add_test(NAME high-op-composed COMMAND subleq-high-op-composed)

    add_executable(subleq-mid-execution-composed ../tests/tdd/composed/mid_execution.cpp)
    target_include_directories(subleq-mid-execution-composed PRIVATE .)
    target_link_libraries(subleq-mid-execution-composed PRIVATE
        facio_flex_scanner facio_bison_parser
        facio_semantic_ast jh::test::jh-tiny-test)
    add_test(NAME mid-execution-composed COMMAND subleq-mid-execution-composed)

    add_executable(subleq-source-reference-composed ../tests/tdd/composed/source_reference.cpp)
    target_include_directories(subleq-source-reference-composed PRIVATE . ../tests)
    target_link_libraries(subleq-source-reference-composed PRIVATE
        subleq_source_reference facio_flex_scanner facio_bison_parser
        facio_semantic_ast jh::test::jh-tiny-test)
    add_test(NAME source-reference-composed COMMAND subleq-source-reference-composed)

    add_executable(subleq-op-ir-composed ../tests/tdd/composed/op_ir.cpp)
    target_include_directories(subleq-op-ir-composed PRIVATE .)
    target_link_libraries(subleq-op-ir-composed PRIVATE
        facio::language facio_subleq_op_lowering
        jh::test::jh-tiny-test)
    add_test(NAME op-ir-composed COMMAND subleq-op-ir-composed)

    add_executable(subleq-op-reference ../tests/tdd/composed/op_reference.cpp)
    target_include_directories(subleq-op-reference PRIVATE . ../tests)
    target_link_libraries(subleq-op-reference PRIVATE
        subleq_source_reference facio_flex_scanner facio_bison_parser
        facio_semantic_ast facio_subleq_op_lowering jh::test::jh-tiny-test)
    add_test(NAME op-reference COMMAND subleq-op-reference)

    add_executable(subleq-machine-layout-composed ../tests/tdd/composed/machine_layout.cpp)
    target_include_directories(subleq-machine-layout-composed PRIVATE .)
    target_link_libraries(subleq-machine-layout-composed PRIVATE
        facio_flex_scanner facio_bison_parser
        facio_semantic_ast facio_subleq_machine_layout jh::test::jh-tiny-test)
    add_test(NAME machine-layout-composed COMMAND subleq-machine-layout-composed)

    add_executable(subleq-op-machine-composed ../tests/tdd/composed/op_machine.cpp)
    target_include_directories(subleq-op-machine-composed PRIVATE .)
    target_link_libraries(subleq-op-machine-composed PRIVATE
        facio::language
        facio_subleq_op_machine_codegen facio_subleq_symbolic_assembler
        jh::test::jh-tiny-test)
    add_test(NAME op-machine-composed COMMAND subleq-op-machine-composed)
    endif()
endif()
