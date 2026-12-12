execute_process(
    COMMAND "${COMPILER}" --target subleq "${SOURCE}" -o "${IMAGE}"
    RESULT_VARIABLE compiler_result
    ERROR_VARIABLE compiler_error)
if(NOT compiler_result EQUAL 0)
    message(FATAL_ERROR "CLI trace fixture compilation failed: ${compiler_error}")
endif()

execute_process(
    COMMAND "${VM}" "${IMAGE}"
    RESULT_VARIABLE ordinary_result
    OUTPUT_VARIABLE ordinary_output
    ERROR_VARIABLE ordinary_error)
if(NOT ordinary_result EQUAL 0 OR
   NOT ordinary_output STREQUAL "FRAME_READY\nHALTED\n")
    message(FATAL_ERROR "ordinary CLI output changed: ${ordinary_output} ${ordinary_error}")
endif()

execute_process(
    COMMAND "${VM}" --trace "${IMAGE}"
    RESULT_VARIABLE trace_result
    OUTPUT_VARIABLE trace_output
    ERROR_VARIABLE trace_error)
if(NOT trace_result EQUAL 0 OR
   NOT trace_output MATCHES "FRAME_READY pc=3 cycles=1" OR
   NOT trace_output MATCHES "HALTED pc=3 cycles=2")
    message(FATAL_ERROR "trace CLI output changed: ${trace_output} ${trace_error}")
endif()
