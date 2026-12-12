set(_facio_compiler_root ${CMAKE_CURRENT_SOURCE_DIR}/../..)

add_library(facio_subleq_symbolic_assembler STATIC
    assembler/symbolic_assembler.cpp)
target_include_directories(facio_subleq_symbolic_assembler PUBLIC
    ${_facio_compiler_root}/include PRIVATE ${_facio_compiler_root})
target_link_libraries(facio_subleq_symbolic_assembler PUBLIC subleq::machine_spec)

add_library(facio_subleq_source_debug STATIC
    debug/source_call_decoder.cpp)
target_include_directories(facio_subleq_source_debug PUBLIC
    ${_facio_compiler_root}/include PRIVATE ${_facio_compiler_root})
target_link_libraries(facio_subleq_source_debug PUBLIC subleq::machine_spec)

add_library(facio_subleq_op_lowering STATIC
    lowering/op_lowering.cpp
    lowering/op_verifier.cpp
    lowering/op_executor.cpp)
target_include_directories(facio_subleq_op_lowering PUBLIC
    ${_facio_compiler_root}/include PRIVATE ${_facio_compiler_root})
target_link_libraries(facio_subleq_op_lowering PUBLIC
    facio_mid_lowering subleq::machine_spec)

add_library(facio_subleq_machine_layout STATIC
    lowering/machine_layout.cpp)
target_include_directories(facio_subleq_machine_layout PUBLIC
    ${_facio_compiler_root}/include PRIVATE ${_facio_compiler_root})
target_link_libraries(facio_subleq_machine_layout PUBLIC
    facio_subleq_op_lowering subleq::machine_spec)

add_library(facio_subleq_op_machine_codegen STATIC
    codegen/op_machine_codegen.cpp)
target_include_directories(facio_subleq_op_machine_codegen PUBLIC
    ${_facio_compiler_root}/include PRIVATE ${_facio_compiler_root})
target_link_libraries(facio_subleq_op_machine_codegen PUBLIC
    facio_subleq_machine_layout subleq::machine_spec)

# JSON is the SUBLEQ artifact adapter dependency, not a language-core dependency.
add_library(facio_subleq_json_adapter STATIC
    ${_facio_compiler_root}/adapters/json/writer.cpp)
target_include_directories(facio_subleq_json_adapter PRIVATE
    ${_facio_compiler_root})
target_link_libraries(facio_subleq_json_adapter
    PUBLIC subleq::machine_spec
    PRIVATE nlohmann_json::nlohmann_json)

add_library(facio_subleq_backend INTERFACE)
add_library(facio::subleq_backend ALIAS facio_subleq_backend)
target_include_directories(facio_subleq_backend INTERFACE
    ${_facio_compiler_root}/include ${_facio_compiler_root})
target_link_libraries(facio_subleq_backend INTERFACE
    facio_language facio_subleq_op_machine_codegen
    facio_subleq_symbolic_assembler)
