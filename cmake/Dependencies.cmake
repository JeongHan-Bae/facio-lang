include(FetchContent)

# Pin moving upstream branches/releases to immutable commits.
set(JH_TOOLKIT_COMPONENTS "base;jh-test-enabled" CACHE STRING "JH-Toolkit components" FORCE)
set(JH_ENABLE_TESTING OFF CACHE BOOL "Disable upstream tests" FORCE)
# The root owns the common native Release policy for toolkit and consumers.
set(USE_JH_COMPILE_OPT OFF CACHE BOOL "Avoid duplicate toolkit compile flags" FORCE)
FetchContent_Declare(jh_toolkit
    GIT_REPOSITORY https://github.com/JeongHan-Bae/JH-Toolkit.git
    GIT_TAG 1ee812906bfc4fc2202daf858aaae5acc0cc79e2)

set(JSON_BuildTests OFF CACHE INTERNAL "Disable upstream tests")
FetchContent_Declare(nlohmann_json
    URL https://github.com/nlohmann/json/archive/65ee68451d8eb2b5f3a30b410476ab83deb3289b.tar.gz
    DOWNLOAD_EXTRACT_TIMESTAMP FALSE)
if(FACIO_ENABLE_SUBLEQ_BACKEND OR
   (SUBLEQ_BUILD_RUNTIME AND NOT EMSCRIPTEN))
    FetchContent_MakeAvailable(jh_toolkit nlohmann_json)
else()
    FetchContent_MakeAvailable(jh_toolkit)
endif()

if(BUILD_TESTING)
    set(JH_TINY_TEST_BUILD_TDD OFF CACHE BOOL "Disable upstream tiny-test self-tests" FORCE)
    set(JH_TINY_TEST_BUILD_STATIC_TESTS OFF CACHE BOOL "Disable upstream tiny-test static tests" FORCE)
    set(JH_TINY_TEST_INSTALL OFF CACHE BOOL "Disable upstream tiny-test installation" FORCE)
    add_subdirectory(${jh_toolkit_SOURCE_DIR}/tiny-test ${CMAKE_BINARY_DIR}/jh-tiny-test)
endif()
