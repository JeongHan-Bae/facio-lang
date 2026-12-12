set(fib_image "${CMAKE_CURRENT_BINARY_DIR}/fib128.subleq.json")
set(fib_hash "${CMAKE_CURRENT_BINARY_DIR}/fib128.sha256")
set(add_image "${CMAKE_CURRENT_BINARY_DIR}/add128.subleq.json")
set(add_hash "${CMAKE_CURRENT_BINARY_DIR}/add128.sha256")

add_custom_command(
    OUTPUT "${fib_image}" "${fib_hash}"
    COMMAND $<TARGET_FILE:facioc> --target subleq "${CMAKE_CURRENT_SOURCE_DIR}/fib128.facio" -o "${fib_image}"
    COMMAND ${CMAKE_COMMAND} -DARTIFACT=${fib_image} -DDIGEST_FILE=${fib_hash}
            -P "${CMAKE_CURRENT_SOURCE_DIR}/hash_artifact.cmake"
    DEPENDS facioc "${CMAKE_CURRENT_SOURCE_DIR}/fib128.facio"
            "${CMAKE_CURRENT_SOURCE_DIR}/hash_artifact.cmake"
    VERBATIM)
add_custom_command(
    OUTPUT "${add_image}" "${add_hash}"
    COMMAND $<TARGET_FILE:facioc> --target subleq "${CMAKE_CURRENT_SOURCE_DIR}/add128.facio" -o "${add_image}"
    COMMAND ${CMAKE_COMMAND} -DARTIFACT=${add_image} -DDIGEST_FILE=${add_hash}
            -P "${CMAKE_CURRENT_SOURCE_DIR}/hash_artifact.cmake"
    DEPENDS facioc "${CMAKE_CURRENT_SOURCE_DIR}/add128.facio"
            "${CMAKE_CURRENT_SOURCE_DIR}/hash_artifact.cmake"
    VERBATIM)
add_custom_target(fib128_bdd_artifacts DEPENDS "${fib_image}" "${fib_hash}" "${add_image}" "${add_hash}")

add_executable(fib128-native-bdd native_main.cpp)
add_dependencies(fib128-native-bdd fib128_bdd_artifacts)
target_compile_definitions(fib128-native-bdd PRIVATE
    FIB_BDD_FEATURE="${CMAKE_CURRENT_SOURCE_DIR}/fibonacci128.feature"
    FIB_BDD_ADD_FEATURE="${CMAKE_CURRENT_SOURCE_DIR}/addition128.feature"
    FIB_BDD_FIB_IMAGE="${fib_image}"
    FIB_BDD_FIB_HASH="${fib_hash}"
    FIB_BDD_FIB_SOURCE="${CMAKE_CURRENT_SOURCE_DIR}/fib128.facio"
    FIB_BDD_ADD_IMAGE="${add_image}"
    FIB_BDD_ADD_HASH="${add_hash}"
    FIB_BDD_ADD_SOURCE="${CMAKE_CURRENT_SOURCE_DIR}/add128.facio")
target_link_libraries(fib128-native-bdd PRIVATE
    subleq::runtime subleq_runtime_json_adapter jh::test::jh-simple-cucumber)
add_test(NAME fib128-native-bdd COMMAND fib128-native-bdd)

add_executable(fib128-native-snapshot native_snapshot.cpp)
add_dependencies(fib128-native-snapshot fib128_bdd_artifacts)
target_compile_definitions(fib128-native-snapshot PRIVATE FIB_BDD_FIB_IMAGE="${fib_image}")
target_link_libraries(fib128-native-snapshot PRIVATE
    subleq::runtime subleq_runtime_json_adapter nlohmann_json::nlohmann_json)
add_test(NAME fib128-native-snapshot COMMAND fib128-native-snapshot)
