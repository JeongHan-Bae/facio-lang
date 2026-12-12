set(_facio_compiler_root ${CMAKE_CURRENT_SOURCE_DIR}/../..)

add_library(facio_gnu89_frame_layout STATIC lowering/frame_layout.cpp)
target_include_directories(facio_gnu89_frame_layout PUBLIC
    ${_facio_compiler_root}/include PRIVATE ${_facio_compiler_root})
target_link_libraries(facio_gnu89_frame_layout PUBLIC facio_mid_lowering)

add_library(facio_gnu89_backend STATIC
    codegen/c_codegen.cpp
    writer/ostream_writer.cpp)
target_include_directories(facio_gnu89_backend PUBLIC
    ${_facio_compiler_root}/include PRIVATE ${_facio_compiler_root})
target_link_libraries(facio_gnu89_backend PUBLIC facio_gnu89_frame_layout)
