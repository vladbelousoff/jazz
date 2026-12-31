# Runs an example that reads its own code as the input, so that it never waits
# for someone to type
execute_process(COMMAND "${JAZZ}" "${EXAMPLE}"
  INPUT_FILE "${EXAMPLE}"
  RESULT_VARIABLE result)
if(NOT result EQUAL 0)
  message(FATAL_ERROR "${EXAMPLE} failed: ${result}")
endif()
