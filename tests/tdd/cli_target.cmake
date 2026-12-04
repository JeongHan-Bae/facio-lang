execute_process(
    COMMAND "${COMPILER}" "${SOURCE}" -o "${IMAGE}"
    RESULT_VARIABLE missing_result
    ERROR_VARIABLE missing_error)
if(NOT missing_result EQUAL 2 OR NOT missing_error MATCHES "usage: facioc --target")
    message(FATAL_ERROR "missing target was not rejected: ${missing_error}")
endif()

execute_process(
    COMMAND "${COMPILER}" --target unknown "${SOURCE}" -o "${IMAGE}"
    RESULT_VARIABLE unknown_result
    ERROR_VARIABLE unknown_error)
if(NOT unknown_result EQUAL 2 OR NOT unknown_error MATCHES "unsupported target: unknown")
    message(FATAL_ERROR "unknown target was not rejected: ${unknown_error}")
endif()

execute_process(
    COMMAND "${COMPILER}" --target subleq "${SOURCE}" -o "${IMAGE}"
    RESULT_VARIABLE subleq_result
    ERROR_VARIABLE subleq_error)
if(NOT subleq_result EQUAL 0)
    message(FATAL_ERROR "explicit SUBLEQ target failed: ${subleq_error}")
endif()
