# Installs jazz over an older version, and runs it
set(directory ${OUTPUT}/jazz)
set(jazz ${OUTPUT}/bin/jazz) # A link
if(WIN32)
  set(directory ${OUTPUT})
  set(jazz ${directory}/jazz.exe)
endif()
file(REMOVE_RECURSE ${OUTPUT})
file(WRITE ${directory}/lib/old.jz "")
file(WRITE ${directory}/packages/mine/jazz.json "")
file(WRITE ${directory}/include/other.h "")
execute_process(COMMAND ${CMAKE_COMMAND} --install ${BUILD} --config ${CONFIG}
  --prefix ${OUTPUT} COMMAND_ERROR_IS_FATAL ANY)

if(EXISTS ${directory}/lib/old.jz)
  message(FATAL_ERROR "The old files are still there")
endif()
foreach(file packages/mine/jazz.json include/other.h)
  if(NOT EXISTS ${directory}/${file})
    message(FATAL_ERROR "${file} is gone, which isn't part of jazz")
  endif()
endforeach()

file(WRITE ${OUTPUT}/test.jz "import json;\nprint(json.encode([1, 2]));\n")
execute_process(COMMAND ${jazz} ${OUTPUT}/test.jz
  OUTPUT_VARIABLE printed COMMAND_ERROR_IS_FATAL ANY)
if(NOT printed MATCHES "^\\[1,2\\]\r?\n$")
  message(FATAL_ERROR "It printed: ${printed}")
endif()
