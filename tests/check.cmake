# Runs JAZZ on SCRIPT. A .out file next to the script has the exact output, and
# every line of a .err file must be part of the reported errors.
execute_process(
  COMMAND ${JAZZ} ${OPTION} ${SCRIPT}
  OUTPUT_VARIABLE output
  ERROR_VARIABLE errors
  RESULT_VARIABLE result
  ENCODING UTF8)

string(REGEX REPLACE "\\.jz$" "" base "${SCRIPT}")

if(EXISTS "${base}.err")
  if(NOT result EQUAL 1)
    message(FATAL_ERROR "Expected exit code 1, not ${result}\n${errors}")
  endif()
  file(STRINGS "${base}.err" expected ENCODING UTF-8)
  foreach(line IN LISTS expected)
    string(FIND "${errors}" "${line}" position)
    if(position EQUAL -1)
      message(FATAL_ERROR "Missing error: ${line}\nReported:\n${errors}")
    endif()
  endforeach()
elseif(NOT result EQUAL 0 OR NOT errors STREQUAL "")
  message(FATAL_ERROR "Failed with ${result}\n${errors}")
endif()

if(EXISTS "${base}.out")
  file(READ "${base}.out" expected)
  if(NOT output STREQUAL expected)
    message(FATAL_ERROR "Expected:\n${expected}\nActual:\n${output}")
  endif()
endif()

if("${output}${errors}" MATCHES "[Ll]eak")
  message(FATAL_ERROR "Memory leak:\n${output}${errors}")
endif()
