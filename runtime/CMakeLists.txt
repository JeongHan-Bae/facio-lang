add_library(subleq_runtime INTERFACE)
add_library(subleq::runtime ALIAS subleq_runtime)
target_include_directories(subleq_runtime INTERFACE include)
target_link_libraries(subleq_runtime INTERFACE subleq::machine_spec)

if(EMSCRIPTEN)
    option(SUBLEQ_WASM_NODE_TEST "Build a Node-only WASM Runner for machine tests" OFF)
    add_executable(subleq-wasm adapters/wasm/main.cpp)
    target_link_libraries(subleq-wasm PRIVATE subleq::runtime)
    if(SUBLEQ_WASM_RUNNER_RELEASE)
        if(NOT CMAKE_BUILD_TYPE STREQUAL "Release")
            message(FATAL_ERROR "SUBLEQ_WASM_RUNNER_RELEASE requires CMAKE_BUILD_TYPE=Release")
        endif()
        target_compile_options(subleq-wasm PRIVATE -O3 -ftree-vectorize -funroll-loops)
        target_link_options(subleq-wasm PRIVATE -O3 -ftree-vectorize -funroll-loops)
    endif()
    target_link_options(subleq-wasm PRIVATE
        "-sMODULARIZE=1"
        "-sEXPORT_ES6=1"
        "-sENVIRONMENT=web"
        "-sSTACK_SIZE=65536"
        "-sALLOW_MEMORY_GROWTH=1"
        "-sEXPORTED_RUNTIME_METHODS=HEAP32")
    if(NOT SUBLEQ_WASM_RUNNER_RELEASE)
        target_compile_options(subleq-wasm PRIVATE -fstack-usage)
        target_link_options(subleq-wasm PRIVATE "-sSTACK_OVERFLOW_CHECK=2")
    endif()
    set_target_properties(subleq-wasm PROPERTIES OUTPUT_NAME subleq-vm SUFFIX ".js")
    install(FILES "$<TARGET_FILE:subleq-wasm>"
        "$<TARGET_FILE_DIR:subleq-wasm>/subleq-vm.wasm"
        DESTINATION ${CMAKE_INSTALL_DATADIR}/facio/wasm COMPONENT subleq-vm)
    if(SUBLEQ_WASM_NODE_TEST)
        add_executable(subleq-wasm-node adapters/wasm/main.cpp)
        target_link_libraries(subleq-wasm-node PRIVATE subleq::runtime)
        target_link_options(subleq-wasm-node PRIVATE
            "-sMODULARIZE=1"
            "-sEXPORT_ES6=1"
            "-sENVIRONMENT=node"
            "-sSTACK_SIZE=65536"
            "-sALLOW_MEMORY_GROWTH=1"
            "-sEXPORTED_RUNTIME_METHODS=HEAP32")
        if(SUBLEQ_WASM_RUNNER_RELEASE)
            target_compile_options(subleq-wasm-node PRIVATE -O3 -ftree-vectorize -funroll-loops)
            target_link_options(subleq-wasm-node PRIVATE -O3 -ftree-vectorize -funroll-loops)
        else()
            target_compile_options(subleq-wasm-node PRIVATE -fstack-usage)
            target_link_options(subleq-wasm-node PRIVATE "-sSTACK_OVERFLOW_CHECK=2")
        endif()
        set_target_properties(subleq-wasm-node PROPERTIES
            OUTPUT_NAME subleq-vm-node SUFFIX ".mjs")
    endif()
else()
    add_library(subleq_runtime_json_adapter INTERFACE)
    target_include_directories(subleq_runtime_json_adapter INTERFACE adapters/native)
    target_link_libraries(subleq_runtime_json_adapter INTERFACE subleq::machine_spec
        nlohmann_json::nlohmann_json)

    add_executable(subleq-vm adapters/native/main.cpp)
    target_link_libraries(subleq-vm PRIVATE subleq::runtime subleq_runtime_json_adapter)
    install(TARGETS subleq-vm RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR} COMPONENT subleq-vm)

    if(BUILD_TESTING)
        add_executable(subleq-runtime-tests ../tests/tdd/runtime_machine.cpp)
        target_link_libraries(subleq-runtime-tests PRIVATE subleq::runtime jh::test::jh-tiny-test)
        add_test(NAME runtime-machine COMMAND subleq-runtime-tests)
        add_executable(subleq-runtime-json-tests ../tests/tdd/runtime_json_program.cpp)
        target_link_libraries(subleq-runtime-json-tests PRIVATE
            subleq::runtime subleq_runtime_json_adapter jh::test::jh-tiny-test)
        target_compile_definitions(subleq-runtime-json-tests PRIVATE
            RUNTIME_INDEPENDENT_IMAGE="${PROJECT_SOURCE_DIR}/tests/fixtures/runtime/independent-image.json")
        add_test(NAME runtime-json-boundary COMMAND subleq-runtime-json-tests)
    endif()
endif()
