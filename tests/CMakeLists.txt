add_executable(jz_host_test host.c)
target_link_libraries(jz_host_test PRIVATE jz)
add_test(NAME host
  COMMAND jz_host_test ${PROJECT_SOURCE_DIR}/examples/expressions.jz)
set_tests_properties(host PROPERTIES FAIL_REGULAR_EXPRESSION "[Ll]eak")

function(jz_add_script_test name script)
  add_test(NAME ${name}
    COMMAND ${CMAKE_COMMAND} -DJAZZ=$<TARGET_FILE:jazz> -DOPTION=${ARGN}
      -DSCRIPT=${script} -P ${CMAKE_CURRENT_SOURCE_DIR}/check.cmake)
endfunction()

file(GLOB scripts CONFIGURE_DEPENDS run/*.jz fail/*.jz)
foreach(script IN LISTS scripts)
  file(RELATIVE_PATH name ${CMAKE_CURRENT_SOURCE_DIR} ${script})
  jz_add_script_test(${name} ${script})
endforeach()

# expressions.jz needs a host, and imports.jz needs modules
file(GLOB examples CONFIGURE_DEPENDS ${PROJECT_SOURCE_DIR}/examples/*.jz)
foreach(script IN LISTS examples)
  get_filename_component(name ${script} NAME)
  jz_add_script_test(ast/${name} ${script} --ast)
  if(NOT name STREQUAL "imports.jz")
    jz_add_script_test(bytecode/${name} ${script} --bytecode)
    if(NOT name STREQUAL "expressions.jz")
      jz_add_script_test(examples/${name} ${script})
    endif()
  endif()
endforeach()
