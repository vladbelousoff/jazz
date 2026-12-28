add_executable(jz_host_test host.c)
target_link_libraries(jz_host_test PRIVATE jz)
add_test(NAME host
  COMMAND jz_host_test ${PROJECT_SOURCE_DIR}/examples/expressions.jz)
set_tests_properties(host PROPERTIES FAIL_REGULAR_EXPRESSION "[Ll]eak")

# The library itself doesn't need a C++ compiler
include(CheckLanguage)
check_language(CXX)
if(CMAKE_CXX_COMPILER)
  enable_language(CXX)
  add_executable(jz_host_cpp_test host.cpp)
  set_target_properties(jz_host_cpp_test PROPERTIES
    CXX_STANDARD 11 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
  target_link_libraries(jz_host_cpp_test PRIVATE jz)
  add_test(NAME host_cpp COMMAND jz_host_cpp_test)
  set_tests_properties(host_cpp PROPERTIES FAIL_REGULAR_EXPRESSION "[Ll]eak")
endif()

# Imports are relative to the working directory
function(jz_add_script_test name script)
  get_filename_component(directory ${script} DIRECTORY)
  add_test(NAME ${name} WORKING_DIRECTORY ${directory}
    COMMAND ${CMAKE_COMMAND} -DJAZZ=$<TARGET_FILE:jazz> -DOPTION=${ARGN}
      -DSCRIPT=${script} -P ${CMAKE_CURRENT_SOURCE_DIR}/check.cmake)
endfunction()

file(GLOB scripts CONFIGURE_DEPENDS run/*.jz fail/*.jz)
foreach(script IN LISTS scripts)
  file(RELATIVE_PATH name ${CMAKE_CURRENT_SOURCE_DIR} ${script})
  jz_add_script_test(${name} ${script})
endforeach()

# expressions.jz needs a host
file(GLOB examples CONFIGURE_DEPENDS ${PROJECT_SOURCE_DIR}/examples/*.jz)
foreach(script IN LISTS examples)
  get_filename_component(name ${script} NAME)
  jz_add_script_test(ast/${name} ${script} --ast)
  jz_add_script_test(bytecode/${name} ${script} --bytecode)
  if(NOT name STREQUAL "expressions.jz")
    jz_add_script_test(examples/${name} ${script})
  endif()
endforeach()
