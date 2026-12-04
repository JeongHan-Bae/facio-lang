# Shared machine limits have defaults for non-CMake consumers. CMake passes the
# same values to every compiler, VM, and test target through this INTERFACE target.
set(SUBLEQ_MAX_MEMORY_CELLS 393216 CACHE STRING "Maximum guest memory cells")
set(SUBLEQ_MAX_EXPORT_BINDINGS 4096 CACHE STRING "Maximum Program Image exports")
set(SUBLEQ_MAX_SOURCE_SITES 131072 CACHE STRING "Maximum source site entries")
set(SUBLEQ_MAX_INSTRUCTION_BUDGET 1000000 CACHE STRING "Maximum instructions per run call")
set(SUBLEQ_MAX_IMPORT_BUFFER_BYTES 16777216 CACHE STRING "Maximum WASM import buffer bytes")
foreach(limit IN ITEMS SUBLEQ_MAX_MEMORY_CELLS SUBLEQ_MAX_EXPORT_BINDINGS
        SUBLEQ_MAX_SOURCE_SITES SUBLEQ_MAX_INSTRUCTION_BUDGET
        SUBLEQ_MAX_IMPORT_BUFFER_BYTES)
    if(NOT "${${limit}}" MATCHES "^[1-9][0-9]*$")
        message(FATAL_ERROR "${limit} must be a positive decimal integer")
    endif()
endforeach()
if(SUBLEQ_MAX_MEMORY_CELLS LESS 3 OR SUBLEQ_MAX_MEMORY_CELLS GREATER 2147483647)
    message(FATAL_ERROR "SUBLEQ_MAX_MEMORY_CELLS must fit a positive signed Address")
endif()
if(SUBLEQ_MAX_IMPORT_BUFFER_BYTES LESS 4)
    message(FATAL_ERROR "SUBLEQ_MAX_IMPORT_BUFFER_BYTES must be at least one Cell")
endif()
foreach(limit IN ITEMS SUBLEQ_MAX_EXPORT_BINDINGS SUBLEQ_MAX_SOURCE_SITES
        SUBLEQ_MAX_INSTRUCTION_BUDGET SUBLEQ_MAX_IMPORT_BUFFER_BYTES)
    if(${limit} GREATER 4294967294)
        message(FATAL_ERROR "${limit} must fit uint32 and leave room for boundary tests")
    endif()
endforeach()
add_library(subleq_machine_spec INTERFACE)
add_library(subleq::machine_spec ALIAS subleq_machine_spec)
target_include_directories(subleq_machine_spec INTERFACE
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>)
target_compile_features(subleq_machine_spec INTERFACE cxx_std_20)
target_compile_definitions(subleq_machine_spec INTERFACE
    SUBLEQ_MAX_MEMORY_CELLS=${SUBLEQ_MAX_MEMORY_CELLS}
    SUBLEQ_MAX_EXPORT_BINDINGS=${SUBLEQ_MAX_EXPORT_BINDINGS}
    SUBLEQ_MAX_SOURCE_SITES=${SUBLEQ_MAX_SOURCE_SITES}
    SUBLEQ_MAX_INSTRUCTION_BUDGET=${SUBLEQ_MAX_INSTRUCTION_BUDGET}
    SUBLEQ_MAX_IMPORT_BUFFER_BYTES=${SUBLEQ_MAX_IMPORT_BUFFER_BYTES})
target_link_libraries(subleq_machine_spec INTERFACE jh::jh-toolkit)
