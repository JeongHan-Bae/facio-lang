cmake_minimum_required(VERSION 3.21)
project(FacIO VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(SUBLEQ_BUILD_COMPILER "Configure the native compiler component" ON)
option(SUBLEQ_BUILD_RUNTIME "Configure the runtime core component" ON)
option(FACIO_BUILD_CLI "Build the facioc CLI and selected target backends" ON)
if(NOT DEFINED FACIO_COMPILER_BACKENDS)
    set(FACIO_COMPILER_BACKENDS "subleq;gnu89" CACHE STRING
        "Compiler backends to build: subleq and/or gnu89")
endif()
if("${FACIO_COMPILER_BACKENDS}" STREQUAL "")
    message(FATAL_ERROR "FACIO_COMPILER_BACKENDS must select at least one backend")
endif()
set(FACIO_SELECTED_SUBLEQ OFF)
set(FACIO_SELECTED_GNU89 OFF)
foreach(_facio_backend IN LISTS FACIO_COMPILER_BACKENDS)
    if(_facio_backend STREQUAL "subleq")
        if(FACIO_SELECTED_SUBLEQ)
            message(FATAL_ERROR "Duplicate FacIO backend: subleq")
        endif()
        set(FACIO_SELECTED_SUBLEQ ON)
    elseif(_facio_backend STREQUAL "gnu89")
        if(FACIO_SELECTED_GNU89)
            message(FATAL_ERROR "Duplicate FacIO backend: gnu89")
        endif()
        set(FACIO_SELECTED_GNU89 ON)
    else()
        message(FATAL_ERROR "Unknown FacIO compiler backend: '${_facio_backend}'")
    endif()
endforeach()
if(NOT FACIO_SELECTED_SUBLEQ AND NOT FACIO_SELECTED_GNU89)
    message(FATAL_ERROR "FACIO_COMPILER_BACKENDS must select at least one backend")
endif()
set(FACIO_ENABLE_SUBLEQ_BACKEND OFF)
set(FACIO_ENABLE_GNU89_BACKEND OFF)
if(SUBLEQ_BUILD_COMPILER AND FACIO_BUILD_CLI)
    set(FACIO_ENABLE_SUBLEQ_BACKEND ${FACIO_SELECTED_SUBLEQ})
    set(FACIO_ENABLE_GNU89_BACKEND ${FACIO_SELECTED_GNU89})
endif()
option(SUBLEQ_WASM_RUNNER_RELEASE "Enable the optimized single-TU WASM Runner" OFF)
option(FACIO_NATIVE_RELEASE_OPTIMIZATION
    "Apply the shared native Release optimization policy to Compiler and Runner" ON)

include(CTest)
include(GNUInstallDirs)

if(FACIO_NATIVE_RELEASE_OPTIMIZATION AND NOT EMSCRIPTEN AND
   CMAKE_BUILD_TYPE STREQUAL "Release" AND
   CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
    include(CheckCXXCompilerFlag)
    check_cxx_compiler_flag("-march=native" FACIO_HAS_MARCH_NATIVE)
    if(FACIO_HAS_MARCH_NATIVE)
        add_compile_options(-march=native)
    endif()
    add_compile_options(-ftree-vectorize -funroll-loops -fno-omit-frame-pointer)
endif()

include(cmake/Dependencies.cmake)

add_subdirectory(machine-spec)

if(SUBLEQ_BUILD_COMPILER)
    add_subdirectory(compiler)
endif()

if(SUBLEQ_BUILD_RUNTIME)
    add_subdirectory(runtime)
endif()

if(BUILD_TESTING AND SUBLEQ_BUILD_COMPILER AND FACIO_ENABLE_SUBLEQ_BACKEND AND
   SUBLEQ_BUILD_RUNTIME AND NOT EMSCRIPTEN)
    set(JH_SIMPLE_CUCUMBER_BUILD_TDD OFF CACHE BOOL "Disable upstream BDD self-tests" FORCE)
    set(JH_SIMPLE_CUCUMBER_BUILD_STATIC_TESTS OFF CACHE BOOL "Disable upstream BDD static tests" FORCE)
    set(JH_SIMPLE_CUCUMBER_INSTALL OFF CACHE BOOL "Do not install embedded BDD dependency" FORCE)
    add_subdirectory(${jh_toolkit_SOURCE_DIR}/simple-cucumber ${CMAKE_BINARY_DIR}/jh-simple-cucumber)
    add_subdirectory(tests/bdd/fib128)

    add_executable(subleq-symbolic-native tests/tdd/composed/symbolic_native.cpp)
    target_include_directories(subleq-symbolic-native PRIVATE compiler)
    target_link_libraries(subleq-symbolic-native PRIVATE
        facio_subleq_symbolic_assembler subleq::runtime jh::test::jh-tiny-test)
    add_test(NAME symbolic-native COMMAND subleq-symbolic-native)

    add_executable(subleq-op-machine-native tests/tdd/composed/op_machine.cpp)
    target_include_directories(subleq-op-machine-native PRIVATE compiler)
    target_compile_definitions(subleq-op-machine-native PRIVATE SUBLEQ_TEST_NATIVE_RUNTIME=1)
    target_link_libraries(subleq-op-machine-native PRIVATE
        facio::language
        facio_subleq_op_machine_codegen facio_subleq_symbolic_assembler
        subleq::runtime jh::test::jh-tiny-test)
    add_test(NAME op-machine-native COMMAND subleq-op-machine-native)

    add_executable(facio-scope-mid-subleq tests/tdd/composed/scope_mid_subleq.cpp)
    target_include_directories(facio-scope-mid-subleq PRIVATE compiler .)
    target_compile_definitions(facio-scope-mid-subleq PRIVATE
        FACIO_TEST_SOURCE_CALL_TRACE="${CMAKE_SOURCE_DIR}/tests/fixtures/source_call_trace.facio")
    target_link_libraries(facio-scope-mid-subleq PRIVATE
        facio::subleq_backend facio_subleq_source_debug
        facio_subleq_json_adapter nlohmann_json::nlohmann_json
        subleq::runtime jh::test::jh-tiny-test)
    add_test(NAME scope-mid-subleq COMMAND facio-scope-mid-subleq)

    add_executable(facio-native-call-bindings
        tests/tdd/composed/native_call_bindings.cpp)
    target_include_directories(facio-native-call-bindings PRIVATE compiler .)
    target_compile_definitions(facio-native-call-bindings PRIVATE
        FACIO_CALL_BINDING_FIXTURES="${CMAKE_SOURCE_DIR}/tests/fixtures/call_bindings")
    target_link_libraries(facio-native-call-bindings PRIVATE
        facio::subleq_backend subleq::runtime jh::test::jh-tiny-test)
    add_test(NAME native-call-bindings COMMAND facio-native-call-bindings)

    add_executable(facio-native-input-version-schedules
        tests/tdd/composed/native_input_version_schedules.cpp)
    target_include_directories(facio-native-input-version-schedules PRIVATE compiler .)
    target_compile_definitions(facio-native-input-version-schedules PRIVATE
        FACIO_FIXTURE_ROOT="${CMAKE_SOURCE_DIR}/tests/fixtures")
    target_link_libraries(facio-native-input-version-schedules PRIVATE
        facio::subleq_backend subleq::runtime jh::test::jh-tiny-test)
    add_test(NAME native-input-version-schedules COMMAND facio-native-input-version-schedules)

    add_executable(facio-native-fault-call-stack
        tests/tdd/composed/native_fault_call_stack.cpp)
    target_include_directories(facio-native-fault-call-stack PRIVATE compiler .)
    target_compile_definitions(facio-native-fault-call-stack PRIVATE
        FACIO_FIXTURE_ROOT="${CMAKE_SOURCE_DIR}/tests/fixtures")
    target_link_libraries(facio-native-fault-call-stack PRIVATE
        facio::subleq_backend facio_subleq_source_debug
        subleq::runtime jh::test::jh-tiny-test)
    add_test(NAME native-fault-call-stack COMMAND facio-native-fault-call-stack)

    add_executable(facio-native-value-version-replay tests/tdd/composed/native_value_version_replay.cpp)
    target_include_directories(facio-native-value-version-replay PRIVATE compiler .)
    target_compile_definitions(facio-native-value-version-replay PRIVATE
        FACIO_SOURCE_VERSION_FIXTURES="${CMAKE_SOURCE_DIR}/tests/fixtures/source_versions")
    target_link_libraries(facio-native-value-version-replay PRIVATE
        facio::subleq_backend subleq::runtime jh::test::jh-tiny-test)
    add_test(NAME native-value-version-replay COMMAND facio-native-value-version-replay)

    if(FACIO_ENABLE_GNU89_BACKEND)
        add_test(NAME gnu89-input-version-schedules
            COMMAND bash ${CMAKE_SOURCE_DIR}/tests/fixtures/input_version/run-cli.sh
                $<TARGET_FILE:facioc>)
        add_test(NAME gnu89-fault-call-stack
            COMMAND bash ${CMAKE_SOURCE_DIR}/tests/fixtures/fault_diagnostics/run-cli.sh
                $<TARGET_FILE:facioc>)
        add_test(NAME gnu89-call-bindings
            COMMAND bash ${CMAKE_SOURCE_DIR}/tests/fixtures/call_bindings/run-gnu89-calls.sh
                $<TARGET_FILE:facioc>)
    endif()

    add_executable(facio-mid-contract-native
        tests/tdd/composed/mid_contract_native.cpp)
    target_include_directories(facio-mid-contract-native PRIVATE compiler .)
    target_compile_definitions(facio-mid-contract-native PRIVATE
        FACIO_CONTRACT_FIXTURES_PATH="${CMAKE_SOURCE_DIR}/tests/fixtures/mid_contract")
    target_link_libraries(facio-mid-contract-native PRIVATE
        facio::subleq_backend subleq::runtime jh::test::jh-tiny-test)
    add_test(NAME mid-contract-native COMMAND facio-mid-contract-native)

    add_executable(facio-mid-contract-native-snapshot
        tests/fixtures/mid_contract_native_snapshot.cpp)
    target_include_directories(facio-mid-contract-native-snapshot PRIVATE .)
    target_link_libraries(facio-mid-contract-native-snapshot PRIVATE
        subleq::runtime subleq_runtime_json_adapter
        nlohmann_json::nlohmann_json)

    if(FACIO_ENABLE_GNU89_BACKEND)
    add_executable(facio-gnu89-subleq-differential
        tests/tdd/composed/gnu89_subleq_differential.cpp
        $<TARGET_OBJECTS:facio-gnu89-host-contract-object>)
    add_dependencies(facio-gnu89-subleq-differential
        facio-gnu89-host-contract-object)
    target_include_directories(facio-gnu89-subleq-differential PRIVATE
        compiler . ${CMAKE_CURRENT_BINARY_DIR}/compiler)
    target_compile_definitions(facio-gnu89-subleq-differential PRIVATE
        FACIO_TEST_GNU89_SOURCE="${CMAKE_SOURCE_DIR}/tests/fixtures/gnu89_host_contract.facio")
    target_link_libraries(facio-gnu89-subleq-differential PRIVATE
        facio::subleq_backend facio_gnu89_backend
        subleq::runtime jh::test::jh-tiny-test)
    add_test(NAME gnu89-subleq-differential COMMAND
        facio-gnu89-subleq-differential)
    endif()

    add_executable(subleq-check-places-composed tests/tdd/composed/check_places_backend.cpp)
    target_include_directories(subleq-check-places-composed PRIVATE compiler)
    target_link_libraries(subleq-check-places-composed PRIVATE
        facio::subleq_backend subleq::runtime jh::test::jh-tiny-test)
    add_test(NAME check-places-composed COMMAND subleq-check-places-composed)

    add_executable(facio-into-native-composed tests/tdd/composed/into_backend.cpp)
    target_include_directories(facio-into-native-composed PRIVATE compiler)
    target_link_libraries(facio-into-native-composed PRIVATE
        facio::subleq_backend subleq::runtime jh::test::jh-tiny-test)
    add_test(NAME into-native-composed COMMAND facio-into-native-composed)

    add_executable(facio-declaration-order-native tests/tdd/composed/declaration_order_native.cpp)
    target_include_directories(facio-declaration-order-native PRIVATE compiler)
    target_link_libraries(facio-declaration-order-native PRIVATE
        facio::subleq_backend subleq::runtime jh::test::jh-tiny-test)
    add_test(NAME declaration-order-native COMMAND facio-declaration-order-native)

    add_executable(facio-template-record-composed tests/tdd/composed/template_record_backend.cpp)
    target_include_directories(facio-template-record-composed PRIVATE compiler)
    target_link_libraries(facio-template-record-composed PRIVATE
        facio::subleq_backend subleq::runtime jh::test::jh-tiny-test)
    add_test(NAME template-record-composed COMMAND facio-template-record-composed)

    add_executable(subleq-mid-machine-composed tests/tdd/composed/lowering_stage_matrix.cpp)
    target_include_directories(subleq-mid-machine-composed PRIVATE compiler tests)
    target_compile_definitions(subleq-mid-machine-composed PRIVATE SUBLEQ_STAGE_TO_NATIVE=1)
    target_link_libraries(subleq-mid-machine-composed PRIVATE
        facio_subleq_op_machine_codegen facio_subleq_symbolic_assembler
        subleq::runtime jh::test::jh-tiny-test)
    add_test(NAME mid-machine-composed COMMAND subleq-mid-machine-composed)

    add_executable(subleq-high-machine-composed tests/tdd/composed/lowering_stage_matrix.cpp)
    target_include_directories(subleq-high-machine-composed PRIVATE compiler tests)
    target_compile_definitions(subleq-high-machine-composed PRIVATE
        SUBLEQ_STAGE_FROM_HIGH=1 SUBLEQ_STAGE_TO_NATIVE=1)
    target_link_libraries(subleq-high-machine-composed PRIVATE
        facio_subleq_op_machine_codegen
        facio_subleq_symbolic_assembler subleq::runtime jh::test::jh-tiny-test)
    add_test(NAME high-machine-composed COMMAND subleq-high-machine-composed)

    add_executable(subleq-machine-arithmetic tests/tdd/composed/machine_arithmetic.cpp)
    target_include_directories(subleq-machine-arithmetic PRIVATE compiler)
    target_link_libraries(subleq-machine-arithmetic PRIVATE
        facio_subleq_op_machine_codegen facio_subleq_symbolic_assembler
        subleq::runtime jh::test::jh-tiny-test)
    add_test(NAME machine-arithmetic COMMAND subleq-machine-arithmetic)

    add_executable(subleq-machine-arithmetic-model tests/tdd/composed/machine_arithmetic_model.cpp)
    target_link_libraries(subleq-machine-arithmetic-model PRIVATE
        facio::subleq_backend subleq::runtime jh::test::jh-tiny-test)
    add_test(NAME machine-arithmetic-model COMMAND subleq-machine-arithmetic-model)

    add_executable(subleq-consteval-machine tests/tdd/composed/consteval_machine.cpp)
    target_link_libraries(subleq-consteval-machine PRIVATE
        facio::subleq_backend subleq::runtime jh::test::jh-tiny-test)
    add_test(NAME consteval-machine COMMAND subleq-consteval-machine)

    set(program_boundary_image "${CMAKE_BINARY_DIR}/program-boundary.subleq.json")
    add_custom_command(
        OUTPUT "${program_boundary_image}"
        COMMAND $<TARGET_FILE:facioc> --target subleq
                "${CMAKE_SOURCE_DIR}/tests/fixtures/control_flow/program_boundary.facio"
                -o "${program_boundary_image}"
        DEPENDS facioc "${CMAKE_SOURCE_DIR}/tests/fixtures/control_flow/program_boundary.facio"
        VERBATIM)
    add_custom_target(facio_program_boundary_image DEPENDS "${program_boundary_image}")
    add_executable(facio-program-boundary-native
        tests/tdd/composed/program_boundary_native.cpp)
    add_dependencies(facio-program-boundary-native facio_program_boundary_image)
    target_compile_definitions(facio-program-boundary-native PRIVATE
        PROGRAM_BOUNDARY_IMAGE="${program_boundary_image}")
    target_link_libraries(facio-program-boundary-native PRIVATE
        subleq::runtime subleq_runtime_json_adapter jh::test::jh-tiny-test)
    add_test(NAME program-boundary-native COMMAND facio-program-boundary-native)

    set(sqrt_table_image "${CMAKE_BINARY_DIR}/consteval-sqrt-table.subleq.json")
    add_custom_command(
        OUTPUT "${sqrt_table_image}"
        COMMAND $<TARGET_FILE:facioc> --target subleq "${CMAKE_SOURCE_DIR}/tests/fixtures/consteval/consteval_sqrt_table.facio"
                -o "${sqrt_table_image}"
        DEPENDS facioc "${CMAKE_SOURCE_DIR}/tests/fixtures/consteval/consteval_sqrt_table.facio"
        VERBATIM)
    add_custom_target(subleq_sqrt_table_image DEPENDS "${sqrt_table_image}")
    add_executable(subleq-sqrt-table-bdd tests/bdd/consteval/native_main.cpp)
    add_dependencies(subleq-sqrt-table-bdd subleq_sqrt_table_image)
    target_compile_definitions(subleq-sqrt-table-bdd PRIVATE
        SUBLEQ_SQRT_TABLE_IMAGE="${sqrt_table_image}"
        SUBLEQ_SQRT_TABLE_FEATURE="${CMAKE_SOURCE_DIR}/tests/bdd/consteval/sqrt_table.feature")
    target_link_libraries(subleq-sqrt-table-bdd PRIVATE
        subleq::runtime subleq_runtime_json_adapter jh::test::jh-simple-cucumber)
    add_test(NAME sqrt-table-bdd COMMAND subleq-sqrt-table-bdd)

    set(breakout_image "${CMAKE_BINARY_DIR}/breakout.subleq.json")
    add_custom_command(
        OUTPUT "${breakout_image}"
        COMMAND $<TARGET_FILE:facioc> --target subleq "${CMAKE_SOURCE_DIR}/examples/breakout/breakout.facio"
                -o "${breakout_image}"
        DEPENDS facioc "${CMAKE_SOURCE_DIR}/examples/breakout/breakout.facio"
        VERBATIM)
    add_custom_target(subleq_breakout_image DEPENDS "${breakout_image}")
    add_executable(subleq-breakout-native tests/tdd/composed/breakout_native.cpp)
    add_dependencies(subleq-breakout-native subleq_breakout_image)
    add_library(subleq_breakout_physics_reference STATIC tests/reference/breakout_physics.cpp)
    target_include_directories(subleq_breakout_physics_reference PUBLIC tests/reference)
    target_compile_definitions(subleq-breakout-native PRIVATE
        SUBLEQ_BREAKOUT_IMAGE="${breakout_image}"
        SUBLEQ_BREAKOUT_SOURCE="${CMAKE_SOURCE_DIR}/examples/breakout/breakout.facio")
    target_link_libraries(subleq-breakout-native PRIVATE
        facio::subleq_backend subleq::runtime subleq_runtime_json_adapter subleq_breakout_physics_reference
        jh::test::jh-tiny-test)
    add_test(NAME breakout-native COMMAND subleq-breakout-native)
    set(aggregate_image "${CMAKE_BINARY_DIR}/aggregate-copy.subleq.json")
    add_custom_command(
        OUTPUT "${aggregate_image}"
        COMMAND $<TARGET_FILE:facioc> --target subleq "${CMAKE_SOURCE_DIR}/tests/fixtures/aggregates/aggregate_copy.facio"
                -o "${aggregate_image}"
        DEPENDS facioc "${CMAKE_SOURCE_DIR}/tests/fixtures/aggregates/aggregate_copy.facio"
        VERBATIM)
    add_custom_target(subleq_aggregate_image DEPENDS "${aggregate_image}")
    add_executable(subleq-aggregate-bdd tests/bdd/aggregate/native_main.cpp)
    add_dependencies(subleq-aggregate-bdd subleq_aggregate_image)
    target_compile_definitions(subleq-aggregate-bdd PRIVATE
        SUBLEQ_AGGREGATE_IMAGE="${aggregate_image}"
        SUBLEQ_AGGREGATE_FEATURE="${CMAKE_SOURCE_DIR}/tests/bdd/aggregate/aggregate.feature")
    target_link_libraries(subleq-aggregate-bdd PRIVATE
        subleq::runtime subleq_runtime_json_adapter jh::test::jh-simple-cucumber)
    add_test(NAME aggregate-bdd COMMAND subleq-aggregate-bdd)
    set(template_procedure_image "${CMAKE_BINARY_DIR}/template-procedure.subleq.json")
    add_custom_command(
        OUTPUT "${template_procedure_image}"
        COMMAND $<TARGET_FILE:facioc> --target subleq
                "${CMAKE_SOURCE_DIR}/tests/bdd/template_procedure/two_instances.facio"
                -o "${template_procedure_image}"
        DEPENDS facioc "${CMAKE_SOURCE_DIR}/tests/bdd/template_procedure/two_instances.facio"
        VERBATIM)
    add_custom_target(facio_template_procedure_image DEPENDS "${template_procedure_image}")
    add_executable(facio-template-procedure-bdd
        tests/bdd/template_procedure/native_main.cpp)
    add_dependencies(facio-template-procedure-bdd facio_template_procedure_image)
    target_compile_definitions(facio-template-procedure-bdd PRIVATE
        TEMPLATE_PROCEDURE_IMAGE="${template_procedure_image}"
        TEMPLATE_PROCEDURE_FEATURE="${CMAKE_SOURCE_DIR}/tests/bdd/template_procedure/template_procedure.feature")
    target_link_libraries(facio-template-procedure-bdd PRIVATE
        facio::language subleq::runtime subleq_runtime_json_adapter
        jh::test::jh-simple-cucumber)
    add_test(NAME template-procedure-bdd COMMAND facio-template-procedure-bdd)
    set(template_function_image "${CMAKE_BINARY_DIR}/template-function.subleq.json")
    add_custom_command(
        OUTPUT "${template_function_image}"
        COMMAND $<TARGET_FILE:facioc> --target subleq
                "${CMAKE_SOURCE_DIR}/tests/fixtures/templates/constrained_consteval_function.facio"
                -o "${template_function_image}"
        DEPENDS facioc
            "${CMAKE_SOURCE_DIR}/tests/fixtures/templates/constrained_consteval_function.facio"
        VERBATIM)
    add_custom_target(facio_template_function_image DEPENDS "${template_function_image}")
    set(aggregate_template_image "${CMAKE_BINARY_DIR}/aggregate-template.subleq.json")
    add_custom_command(
        OUTPUT "${aggregate_template_image}"
        COMMAND $<TARGET_FILE:facioc> --target subleq
                "${CMAKE_SOURCE_DIR}/tests/fixtures/templates/aggregate_template.facio"
                -o "${aggregate_template_image}"
        DEPENDS facioc
            "${CMAKE_SOURCE_DIR}/tests/fixtures/templates/aggregate_template.facio"
        VERBATIM)
    add_custom_target(facio_aggregate_template_image DEPENDS "${aggregate_template_image}")
    add_executable(facio-template-function-bdd
        tests/bdd/template_function/native_main.cpp)
    add_dependencies(facio-template-function-bdd
        facio_template_function_image facio_aggregate_template_image)
    target_compile_definitions(facio-template-function-bdd PRIVATE
        TEMPLATE_FUNCTION_IMAGE="${template_function_image}"
        AGGREGATE_TEMPLATE_IMAGE="${aggregate_template_image}"
        TEMPLATE_FUNCTION_FEATURE="${CMAKE_SOURCE_DIR}/tests/bdd/template_function/template_function.feature")
    target_link_libraries(facio-template-function-bdd PRIVATE
        subleq::runtime subleq_runtime_json_adapter
        jh::test::jh-simple-cucumber)
    add_test(NAME template-function-bdd COMMAND facio-template-function-bdd)
    add_executable(subleq-procedure-boundaries tests/tdd/composed/procedure_boundaries.cpp)
    target_link_libraries(subleq-procedure-boundaries PRIVATE
        facio::subleq_backend subleq::runtime jh::test::jh-tiny-test)
    add_test(NAME procedure-boundaries COMMAND subleq-procedure-boundaries)
    add_executable(subleq-breakout-bdd tests/bdd/breakout/native_main.cpp)
    add_dependencies(subleq-breakout-bdd subleq_breakout_image)
    target_compile_definitions(subleq-breakout-bdd PRIVATE
        SUBLEQ_BREAKOUT_BDD_IMAGE="${breakout_image}"
        SUBLEQ_BREAKOUT_BDD_FEATURE="${CMAKE_SOURCE_DIR}/tests/bdd/breakout/breakout.feature")
    target_link_libraries(subleq-breakout-bdd PRIVATE
        subleq::runtime subleq_runtime_json_adapter
        subleq_breakout_physics_reference jh::test::jh-simple-cucumber)
    add_test(NAME breakout-bdd COMMAND subleq-breakout-bdd)
    add_executable(subleq-breakout-snapshot
        tests/bdd/breakout/native_snapshot.cpp tests/reference/breakout_physics.cpp)
    target_include_directories(subleq-breakout-snapshot PRIVATE tests/reference)
    target_link_libraries(subleq-breakout-snapshot PRIVATE
        subleq::runtime subleq_runtime_json_adapter nlohmann_json::nlohmann_json)
    set(breakout_perf_images)
    foreach(variant IN ITEMS binary_sqrt lut_only)
        set(source "${CMAKE_SOURCE_DIR}/tests/fixtures/breakout_perf/${variant}.facio")
        set(image "${CMAKE_BINARY_DIR}/breakout-perf-${variant}.json")
        add_custom_command(
            OUTPUT "${image}"
            COMMAND $<TARGET_FILE:facioc> --target subleq "${source}" -o "${image}"
            DEPENDS facioc "${source}"
            VERBATIM)
        list(APPEND breakout_perf_images "${image}")
    endforeach()
    add_custom_target(subleq_breakout_perf_images DEPENDS ${breakout_perf_images})
    add_dependencies(subleq-breakout-snapshot subleq_breakout_image subleq_breakout_perf_images)

    add_executable(subleq-source-op-machine tests/tdd/composed/source_op_machine.cpp)
    target_include_directories(subleq-source-op-machine PRIVATE compiler tests)
    target_link_libraries(subleq-source-op-machine PRIVATE
        subleq_source_reference facio::subleq_backend
        subleq::runtime jh::test::jh-tiny-test)
    add_test(NAME source-op-machine COMMAND subleq-source-op-machine)

    add_executable(subleq-event-budget tests/tdd/composed/event_budget.cpp)
    target_include_directories(subleq-event-budget PRIVATE compiler)
    target_link_libraries(subleq-event-budget PRIVATE
        facio::subleq_backend facio_subleq_json_adapter
        subleq::runtime subleq_runtime_json_adapter jh::test::jh-tiny-test)
    add_test(NAME event-budget COMMAND subleq-event-budget)

    set(input_versions_image "${CMAKE_BINARY_DIR}/input-versions.subleq.json")
    add_custom_command(
        OUTPUT "${input_versions_image}"
        COMMAND $<TARGET_FILE:facioc> --target subleq "${CMAKE_SOURCE_DIR}/tests/fixtures/host_io/input_versions.facio"
                -o "${input_versions_image}"
        DEPENDS facioc "${CMAKE_SOURCE_DIR}/tests/fixtures/host_io/input_versions.facio"
        VERBATIM)
    add_custom_target(subleq_input_versions_image DEPENDS "${input_versions_image}")
    add_executable(subleq-input-versions-bdd tests/bdd/host_io/input_versions_main.cpp)
    add_dependencies(subleq-input-versions-bdd subleq_input_versions_image)
    target_compile_definitions(subleq-input-versions-bdd PRIVATE
        SUBLEQ_INPUT_VERSIONS_IMAGE="${input_versions_image}"
        SUBLEQ_INPUT_VERSIONS_FEATURE="${CMAKE_SOURCE_DIR}/tests/bdd/host_io/input_versions.feature")
    target_link_libraries(subleq-input-versions-bdd PRIVATE
        subleq::runtime subleq_runtime_json_adapter jh::test::jh-simple-cucumber)
    add_test(NAME input-versions-bdd COMMAND subleq-input-versions-bdd)

    set(u128_image "${CMAKE_BINARY_DIR}/matrix-u128.subleq.json")
    add_custom_command(
        OUTPUT "${u128_image}"
        COMMAND $<TARGET_FILE:facioc> --target subleq "${CMAKE_SOURCE_DIR}/examples/matrix/u128.facio"
                -o "${u128_image}"
        DEPENDS facioc "${CMAKE_SOURCE_DIR}/examples/matrix/u128.facio"
        VERBATIM)
    add_custom_target(facio_u128_image DEPENDS "${u128_image}")
    add_executable(facio-u128-bdd tests/bdd/matrix/native_main.cpp)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    get_filename_component(facio_python_directory "${Python3_EXECUTABLE}" DIRECTORY)
    get_filename_component(facio_python_name "${Python3_EXECUTABLE}" NAME)
    if(WIN32)
        string(REGEX REPLACE "\\.[Ee][Xx][Ee]$" "" facio_python_name "${facio_python_name}")
    endif()
    add_dependencies(facio-u128-bdd facio_u128_image)
    target_compile_definitions(facio-u128-bdd PRIVATE
        U128_PROGRAM_IMAGE="${u128_image}"
        U128_FEATURE="${CMAKE_SOURCE_DIR}/tests/bdd/matrix/u128.feature"
        U128_ORACLE_SCRIPT="${CMAKE_SOURCE_DIR}/tests/bdd/matrix/u128_bigint_oracle.py"
        U128_ORACLE_ROWS="${CMAKE_BINARY_DIR}/u128 oracle rows.txt"
        ORACLE_PYTHON_NAME="${facio_python_name}")
    target_link_libraries(facio-u128-bdd PRIVATE
        subleq::runtime subleq_runtime_json_adapter jh::test::jh-simple-cucumber)
    add_test(NAME u128-bdd COMMAND facio-u128-bdd)
    set_tests_properties(u128-bdd PROPERTIES WORKING_DIRECTORY "${facio_python_directory}")

    add_executable(facio-u128-oracle-red-bdd tests/bdd/matrix/native_main.cpp)
    add_dependencies(facio-u128-oracle-red-bdd facio_u128_image)
    target_compile_definitions(facio-u128-oracle-red-bdd PRIVATE
        U128_PROGRAM_IMAGE="${u128_image}"
        U128_FEATURE="${CMAKE_SOURCE_DIR}/tests/bdd/matrix/u128.feature"
        U128_ORACLE_SCRIPT="${CMAKE_SOURCE_DIR}/tests/bdd/matrix/oracle_exit_one.py"
        U128_ORACLE_ROWS="${CMAKE_BINARY_DIR}/u128 red oracle rows.txt"
        ORACLE_PYTHON_NAME="${facio_python_name}")
    target_link_libraries(facio-u128-oracle-red-bdd PRIVATE
        subleq::runtime subleq_runtime_json_adapter jh::test::jh-simple-cucumber)
    add_test(NAME oracle-exit-red
        COMMAND ${CMAKE_COMMAND}
            -DBDD_EXECUTABLE=$<TARGET_FILE:facio-u128-oracle-red-bdd>
            -P ${CMAKE_SOURCE_DIR}/tests/bdd/matrix/check_oracle_red.cmake)
    set_tests_properties(oracle-exit-red PROPERTIES WORKING_DIRECTORY "${facio_python_directory}")

    set(matrix2_image "${CMAKE_BINARY_DIR}/matrix2.subleq.json")
    add_custom_command(
        OUTPUT "${matrix2_image}"
        COMMAND $<TARGET_FILE:facioc> --target subleq "${CMAKE_SOURCE_DIR}/examples/matrix/matrix2.facio"
                -o "${matrix2_image}"
        DEPENDS facioc "${CMAKE_SOURCE_DIR}/examples/matrix/matrix2.facio"
        VERBATIM)
    add_custom_target(facio_matrix2_image DEPENDS "${matrix2_image}")
    add_executable(facio-matrix2-bdd tests/bdd/matrix/matrix2_main.cpp)
    add_dependencies(facio-matrix2-bdd facio_matrix2_image)
    target_compile_definitions(facio-matrix2-bdd PRIVATE
        MATRIX2_PROGRAM_IMAGE="${matrix2_image}"
        MATRIX2_FEATURE="${CMAKE_SOURCE_DIR}/tests/bdd/matrix/matrix2.feature"
        MATRIX2_ORACLE_SCRIPT="${CMAKE_SOURCE_DIR}/tests/bdd/matrix/matrix2_bigint_oracle.py"
        MATRIX2_ORACLE_ROWS="${CMAKE_BINARY_DIR}/matrix2 oracle rows.txt"
        ORACLE_PYTHON_NAME="${facio_python_name}")
    target_link_libraries(facio-matrix2-bdd PRIVATE
        subleq::runtime subleq_runtime_json_adapter jh::test::jh-simple-cucumber)
    add_test(NAME matrix2-bdd COMMAND facio-matrix2-bdd)
    set_tests_properties(matrix2-bdd PROPERTIES WORKING_DIRECTORY "${facio_python_directory}")

    set(fib_power_image "${CMAKE_BINARY_DIR}/fib-power.subleq.json")
    add_custom_command(
        OUTPUT "${fib_power_image}"
        COMMAND $<TARGET_FILE:facioc> --target subleq "${CMAKE_SOURCE_DIR}/examples/matrix/fib_power.facio"
                -o "${fib_power_image}"
        DEPENDS facioc "${CMAKE_SOURCE_DIR}/examples/matrix/fib_power.facio"
        VERBATIM)
    add_custom_target(facio_fib_power_image DEPENDS "${fib_power_image}")
    add_executable(facio-fib-power-bdd tests/bdd/matrix/fib_power_main.cpp)
    add_dependencies(facio-fib-power-bdd facio_fib_power_image facio_matrix2_image)
    target_compile_definitions(facio-fib-power-bdd PRIVATE
        FIB_POWER_PROGRAM_IMAGE="${fib_power_image}"
        MATRIX2_PROGRAM_IMAGE="${matrix2_image}"
        FIB_POWER_FEATURE="${CMAKE_SOURCE_DIR}/tests/bdd/matrix/fib_power.feature"
        FIB_POWER_ORACLE_SCRIPT="${CMAKE_SOURCE_DIR}/tests/bdd/matrix/fib_power_bigint_oracle.py"
        FIB_POWER_ORACLE_ROWS="${CMAKE_BINARY_DIR}/fib power oracle rows.txt"
        ORACLE_PYTHON_NAME="${facio_python_name}")
    target_link_libraries(facio-fib-power-bdd PRIVATE
        subleq::runtime subleq_runtime_json_adapter jh::test::jh-simple-cucumber)
    add_test(NAME fib-power-bdd COMMAND facio-fib-power-bdd)
    set_tests_properties(fib-power-bdd PROPERTIES WORKING_DIRECTORY "${facio_python_directory}")

    add_executable(facio-matrix-native-snapshot tests/bdd/matrix/native_snapshot.cpp)
    add_dependencies(facio-matrix-native-snapshot
        facio_matrix2_image facio_fib_power_image)
    target_compile_definitions(facio-matrix-native-snapshot PRIVATE
        MATRIX2_PROGRAM_IMAGE="${matrix2_image}"
        FIB_POWER_PROGRAM_IMAGE="${fib_power_image}")
    target_link_libraries(facio-matrix-native-snapshot PRIVATE
        subleq::runtime subleq_runtime_json_adapter nlohmann_json::nlohmann_json)

    add_executable(facio-fib-power-perf tests/perf/fib_power_native.cpp)
    target_link_libraries(facio-fib-power-perf PRIVATE
        subleq::runtime subleq_runtime_json_adapter)


    add_executable(subleq-control-protocol-snapshot
        tests/tdd/composed/control_protocol_snapshot.cpp)
    target_link_libraries(subleq-control-protocol-snapshot PRIVATE
        subleq::runtime subleq_runtime_json_adapter nlohmann_json::nlohmann_json)

    add_executable(subleq-compiled-native-snapshot
        tests/tdd/composed/compiled_native_snapshot.cpp)
    target_link_libraries(subleq-compiled-native-snapshot PRIVATE
        subleq::runtime subleq_runtime_json_adapter nlohmann_json::nlohmann_json)

    set(basic_bdd_images)
    foreach(example IN ITEMS hello_world host_binding trap_diagnostic)
        if(example STREQUAL "hello_world")
            set(source "${CMAKE_SOURCE_DIR}/examples/hello_world/hello_world.facio")
        elseif(example STREQUAL "trap_diagnostic")
            set(source "${CMAKE_SOURCE_DIR}/tests/fixtures/fault_diagnostics/trap_diagnostic.facio")
        else()
            set(source "${CMAKE_SOURCE_DIR}/tests/fixtures/host_io/host_binding.facio")
        endif()
        set(image "${CMAKE_BINARY_DIR}/${example}.subleq.json")
        add_custom_command(
            OUTPUT "${image}"
            COMMAND $<TARGET_FILE:facioc> --target subleq "${source}" -o "${image}"
            DEPENDS facioc "${source}"
            VERBATIM)
        list(APPEND basic_bdd_images "${image}")
    endforeach()
    add_custom_target(subleq_basic_bdd_images DEPENDS ${basic_bdd_images})
    add_executable(subleq-hello-world-bdd tests/bdd/hello_world/native_main.cpp)
    add_dependencies(subleq-hello-world-bdd subleq_basic_bdd_images)
    target_compile_definitions(subleq-hello-world-bdd PRIVATE
        SUBLEQ_HELLO_WORLD_IMAGE="${CMAKE_BINARY_DIR}/hello_world.subleq.json"
        SUBLEQ_HELLO_WORLD_FEATURE="${CMAKE_SOURCE_DIR}/tests/bdd/hello_world/hello_world.feature")
    target_link_libraries(subleq-hello-world-bdd PRIVATE
        subleq::runtime subleq_runtime_json_adapter jh::test::jh-simple-cucumber)
    add_test(NAME hello-world-bdd COMMAND subleq-hello-world-bdd)

    add_executable(subleq-host-binding-bdd tests/bdd/host_io/host_binding_main.cpp)
    add_dependencies(subleq-host-binding-bdd subleq_basic_bdd_images)
    target_compile_definitions(subleq-host-binding-bdd PRIVATE
        SUBLEQ_HOST_BINDING_IMAGE="${CMAKE_BINARY_DIR}/host_binding.subleq.json"
        SUBLEQ_HOST_BINDING_FEATURE="${CMAKE_SOURCE_DIR}/tests/bdd/host_io/host_binding.feature")
    target_link_libraries(subleq-host-binding-bdd PRIVATE
        subleq::runtime subleq_runtime_json_adapter jh::test::jh-simple-cucumber)
    add_test(NAME host-binding-bdd COMMAND subleq-host-binding-bdd)

    add_executable(subleq-trap-diagnostic-bdd tests/bdd/fault_diagnostics/trap_diagnostic_main.cpp)
    add_dependencies(subleq-trap-diagnostic-bdd subleq_basic_bdd_images)
    target_compile_definitions(subleq-trap-diagnostic-bdd PRIVATE
        SUBLEQ_TRAP_DIAGNOSTIC_IMAGE="${CMAKE_BINARY_DIR}/trap_diagnostic.subleq.json"
        SUBLEQ_TRAP_DIAGNOSTIC_FEATURE="${CMAKE_SOURCE_DIR}/tests/bdd/fault_diagnostics/trap_diagnostic.feature")
    target_link_libraries(subleq-trap-diagnostic-bdd PRIVATE
        subleq::runtime subleq_runtime_json_adapter jh::test::jh-simple-cucumber)
    add_test(NAME trap-diagnostic-bdd COMMAND subleq-trap-diagnostic-bdd)
    add_test(NAME native-cli-trace
        COMMAND ${CMAKE_COMMAND}
            -DCOMPILER=$<TARGET_FILE:facioc>
            -DSOURCE=${CMAKE_SOURCE_DIR}/tests/fixtures/control_flow/minimal.facio
            -DVM=$<TARGET_FILE:subleq-vm>
            -DIMAGE=${CMAKE_BINARY_DIR}/minimal-cli-trace.subleq.json
            -P ${CMAKE_SOURCE_DIR}/tests/bdd/control_flow/cli_trace.cmake)
    add_test(NAME compiler-target-selection
        COMMAND ${CMAKE_COMMAND}
            -DCOMPILER=$<TARGET_FILE:facioc>
            -DSOURCE=${CMAKE_SOURCE_DIR}/tests/fixtures/control_flow/minimal.facio
            -DIMAGE=${CMAKE_BINARY_DIR}/target-selection.subleq.json
            -P ${CMAKE_SOURCE_DIR}/tests/tdd/cli_target.cmake)

    set(grammar_fixture_images)
    foreach(example IN ITEMS aggregate_motion breakout_sketch)
        if(example STREQUAL "aggregate_motion")
            set(source "${CMAKE_SOURCE_DIR}/tests/fixtures/aggregates/aggregate_motion.facio")
        else()
            set(source "${CMAKE_SOURCE_DIR}/tests/fixtures/host_io/breakout_sketch.facio")
        endif()
        set(image "${CMAKE_BINARY_DIR}/${example}.subleq.json")
        add_custom_command(
            OUTPUT "${image}"
            COMMAND $<TARGET_FILE:facioc> --target subleq "${source}" -o "${image}"
            DEPENDS facioc "${source}"
            VERBATIM)
        list(APPEND grammar_fixture_images "${image}")
    endforeach()
    add_custom_target(subleq_grammar_fixture_images DEPENDS ${grammar_fixture_images})
    add_executable(subleq-aggregate-motion-bdd tests/bdd/aggregate_motion/native_main.cpp)
    add_dependencies(subleq-aggregate-motion-bdd subleq_grammar_fixture_images)
    target_compile_definitions(subleq-aggregate-motion-bdd PRIVATE
        FACIO_AGGREGATE_MOTION_IMAGE="${CMAKE_BINARY_DIR}/aggregate_motion.subleq.json"
        FACIO_AGGREGATE_MOTION_FEATURE="${CMAKE_SOURCE_DIR}/tests/bdd/aggregate_motion/aggregate_motion.feature")
    target_link_libraries(subleq-aggregate-motion-bdd PRIVATE
        subleq::runtime subleq_runtime_json_adapter jh::test::jh-simple-cucumber)
    add_test(NAME aggregate-motion-bdd COMMAND subleq-aggregate-motion-bdd)

    add_executable(subleq-breakout-sketch-bdd tests/bdd/breakout_sketch/native_main.cpp)
    add_dependencies(subleq-breakout-sketch-bdd subleq_grammar_fixture_images)
    target_compile_definitions(subleq-breakout-sketch-bdd PRIVATE
        SUBLEQ_BREAKOUT_SKETCH_IMAGE="${CMAKE_BINARY_DIR}/breakout_sketch.subleq.json"
        SUBLEQ_BREAKOUT_SKETCH_FEATURE="${CMAKE_SOURCE_DIR}/tests/bdd/breakout_sketch/breakout_sketch.feature")
    target_link_libraries(subleq-breakout-sketch-bdd PRIVATE
        subleq::runtime subleq_runtime_json_adapter jh::test::jh-simple-cucumber)
    add_test(NAME breakout-sketch-bdd COMMAND subleq-breakout-sketch-bdd)
endif()
