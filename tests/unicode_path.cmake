# Runs a copy of jazz from a directory whose name no single code page can have
set(directory ${OUTPUT}/é_ж_猫)
file(REMOVE_RECURSE ${directory})
file(COPY ${JAZZ} ${JZ} ${LIB} DESTINATION ${directory})
file(WRITE ${directory}/packages/one/jazz.json
  "{\"name\": \"one\", \"version\": \"1.0.0\"}")
file(WRITE ${directory}/packages/one/one.jz
  "package one; export one() -> int { return 1; }")
file(WRITE ${directory}/scripts/main.jz
  "import json;\nimport one;\nprint(json.encode([one()]));\n")

get_filename_component(name ${JAZZ} NAME)
execute_process(COMMAND ${directory}/${name} ${directory}/scripts/main.jz
  OUTPUT_VARIABLE output ERROR_VARIABLE error RESULT_VARIABLE result)
if(NOT result EQUAL 0 OR NOT output MATCHES "^\\[1\\]\r?\n$")
  message(FATAL_ERROR "jazz failed with ${result}: ${output}${error}")
endif()
