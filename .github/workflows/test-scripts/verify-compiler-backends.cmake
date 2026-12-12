# CMake configuration fixture: verify isolated compiler backend dependencies.
if(NOT FACIO_SOURCE_ROOT OR NOT FACIO_TEST_ROOT OR
   NOT FACIO_JH_SOURCE OR NOT FACIO_JSON_SOURCE OR NOT FACIO_GENERATOR)
    message(FATAL_ERROR "backend-selection fixture requires source, build, dependency, and generator paths")
endif()

function(check_target help_text target expected)
    string(FIND "${help_text}" "${target}:" found)
    if(expected AND found EQUAL -1)
        message(FATAL_ERROR "expected target '${target}' is missing")
    endif()
    if(NOT expected AND NOT found EQUAL -1)
        message(FATAL_ERROR "unselected target '${target}' was configured")
    endif()
endfunction()

function(check_variant name selection cli expected_subleq expected_gnu89 expected_json)
    set(binary "${FACIO_TEST_ROOT}/${name}")
    set(args "${CMAKE_COMMAND}" -S "${FACIO_SOURCE_ROOT}" -B "${binary}"
        -G "${FACIO_GENERATOR}"
        -DCMAKE_BUILD_TYPE=Debug
        -DBUILD_TESTING=OFF
        -DSUBLEQ_BUILD_RUNTIME=OFF
        "-DFACIO_BUILD_CLI=${cli}"
        "-DFETCHCONTENT_BASE_DIR=${binary}/deps"
        "-DFETCHCONTENT_SOURCE_DIR_JH_TOOLKIT=${FACIO_JH_SOURCE}"
        "-DFETCHCONTENT_SOURCE_DIR_NLOHMANN_JSON=${FACIO_JSON_SOURCE}")
    if(NOT selection STREQUAL "default")
        if(selection STREQUAL "empty")
            list(APPEND args "-DFACIO_COMPILER_BACKENDS=")
        else()
            list(APPEND args "-DFACIO_COMPILER_BACKENDS=${selection}")
        endif()
    endif()
    execute_process(COMMAND ${args} RESULT_VARIABLE configured
        OUTPUT_VARIABLE output ERROR_VARIABLE errors)
    if(selection STREQUAL "empty" OR selection STREQUAL "unknown")
        if(configured EQUAL 0)
            message(FATAL_ERROR "${name}: invalid selection configured successfully")
        endif()
        if(selection STREQUAL "empty")
            string(FIND "${errors}" "must select at least one backend" diagnostic)
        else()
            string(FIND "${errors}" "Unknown FacIO compiler backend" diagnostic)
        endif()
        if(diagnostic EQUAL -1)
            message(FATAL_ERROR "${name}: unexpected rejection: ${errors}")
        endif()
        return()
    endif()
    if(NOT configured EQUAL 0)
        message(FATAL_ERROR "${name}: configure failed: ${output}\n${errors}")
    endif()
    execute_process(COMMAND "${CMAKE_COMMAND}" --build "${binary}" --target help
        RESULT_VARIABLE listed OUTPUT_VARIABLE targets ERROR_VARIABLE list_errors)
    if(NOT listed EQUAL 0)
        message(FATAL_ERROR "${name}: target listing failed: ${list_errors}")
    endif()
    check_target("${targets}" facioc ${cli})
    check_target("${targets}" facio_subleq_op_lowering ${expected_subleq})
    check_target("${targets}" facio_subleq_json_adapter ${expected_subleq})
    check_target("${targets}" facio_gnu89_backend ${expected_gnu89})
    if(expected_json)
        if(NOT EXISTS "${binary}/deps/nlohmann_json-build")
            message(FATAL_ERROR "${name}: selected JSON adapter did not configure its dependency")
        endif()
    elseif(EXISTS "${binary}/deps/nlohmann_json-build")
        message(FATAL_ERROR "${name}: unselected JSON dependency was configured")
    endif()
endfunction()

check_variant(default default ON ON ON ON)
check_variant(subleq subleq ON ON OFF ON)
check_variant(gnu89 gnu89 ON OFF ON OFF)
check_variant(language default OFF OFF OFF OFF)
check_variant(empty empty ON OFF OFF OFF)
check_variant(unknown unknown ON OFF OFF OFF)
