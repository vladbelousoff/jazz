# Runs a copy of jazz from a directory whose name no single code page can have
set(directory ${OUTPUT}/é_ж_猫)
file(REMOVE_RECURSE ${directory})
file(COPY ${JAZZ} ${LIB} DESTINATION ${directory})
file(WRITE ${directory}/main.jz "import json;\nprint(json.encode([1]));\n")

get_filename_component(name ${JAZZ} NAME)
execute_process(COMMAND ${directory}/${name} ${directory}/main.jz
  OUTPUT_VARIABLE output ERROR_VARIABLE error RESULT_VARIABLE result)
if(NOT result EQUAL 0 OR NOT output MATCHES "^\\[1\\]\r?\n$")
  message(FATAL_ERROR "jazz failed with ${result}: ${output}${error}")
endif()
