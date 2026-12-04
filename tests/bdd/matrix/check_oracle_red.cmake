execute_process(
    COMMAND "${BDD_EXECUTABLE}"
    RESULT_VARIABLE result
    OUTPUT_VARIABLE output
    ERROR_VARIABLE error)
if(result EQUAL 0)
    message(FATAL_ERROR "BDD unexpectedly accepted Python Oracle exit code 1")
endif()
if(NOT output MATCHES "Python BigInt Oracle exit code 1" OR
   NOT output MATCHES "FAIL: Independent BigInt checks the same compiled U128 image")
    message(FATAL_ERROR
        "BDD did not retain the red Gherkin step and exit code 1:\n${output}\n${error}")
endif()
