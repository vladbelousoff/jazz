# Installs jazz over an older version, and runs it. Outside of Windows, that goes
# through the link
if(WIN32)
  set(jazz ${OUTPUT}/jazz.exe)
  set(directory ${OUTPUT}/jazz)
else()
  set(jazz ${OUTPUT}/bin/jazz)
  set(directory ${OUTPUT}/lib/jazz)
endif()
file(REMOVE_RECURSE ${OUTPUT})
file(WRITE ${directory}/lib/old.jz "")
file(WRITE ${directory}/packages/mine/jazz.json "")
execute_process(COMMAND ${CMAKE_COMMAND} --install ${BUILD} --config ${CONFIG}
  --prefix ${OUTPUT} COMMAND_ERROR_IS_FATAL ANY)

if(EXISTS ${directory}/lib/old.jz)
  message(FATAL_ERROR "The old files are still there")
endif()
if(NOT EXISTS ${directory}/packages/mine/jazz.json)
  message(FATAL_ERROR "The installed packages are gone")
endif()

file(WRITE ${OUTPUT}/test.jz "import json;\nprint(json.encode([1, 2]));\n")
execute_process(COMMAND ${jazz} ${OUTPUT}/test.jz
  OUTPUT_VARIABLE printed COMMAND_ERROR_IS_FATAL ANY)
if(NOT printed MATCHES "^\\[1,2\\]\r?\n$")
  message(FATAL_ERROR "It printed: ${printed}")
endif()
