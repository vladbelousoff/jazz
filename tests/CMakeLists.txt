add_executable(jz_host_test host.c)
target_link_libraries(jz_host_test PRIVATE jz)
# These read the library from the working directory, like a game
add_test(NAME host WORKING_DIRECTORY ${PROJECT_SOURCE_DIR}/lib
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
  add_test(NAME host_cpp COMMAND jz_host_cpp_test
    WORKING_DIRECTORY ${PROJECT_SOURCE_DIR}/lib)
  set_tests_properties(host_cpp PROPERTIES FAIL_REGULAR_EXPRESSION "[Ll]eak")

  if("cxx_std_20" IN_LIST CMAKE_CXX_COMPILE_FEATURES)
    add_executable(jz_wrapper_test wrapper.cpp)
    set_target_properties(jz_wrapper_test PROPERTIES
      CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
    if(MSVC)
      target_compile_options(jz_wrapper_test PRIVATE /EHs-c- /GR- /utf-8)
      target_compile_definitions(jz_wrapper_test PRIVATE _HAS_EXCEPTIONS=0)
    else()
      target_compile_options(jz_wrapper_test PRIVATE
        -fno-exceptions -fno-rtti -Wall -Wextra)
    endif()
    target_link_libraries(jz_wrapper_test PRIVATE jz)
    add_test(NAME wrapper COMMAND jz_wrapper_test
      WORKING_DIRECTORY ${PROJECT_SOURCE_DIR}/lib)
    set_tests_properties(wrapper PROPERTIES FAIL_REGULAR_EXPRESSION "[Ll]eak")
  endif()
endif()

# The scripts run without files of the library, these are in the program
foreach(name files json process syntax)
  set(file ${PROJECT_SOURCE_DIR}/lib/${name}.jz)
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${file})
  file(READ ${file} hex HEX)
  string(REGEX REPLACE "(..)" "0x\\1," ${name}_bytes "${hex}")
endforeach()
configure_file(library.c.in library.c @ONLY)
add_executable(jazz_testing
  ${PROJECT_SOURCE_DIR}/jazz.c ${CMAKE_CURRENT_BINARY_DIR}/library.c)
target_compile_definitions(jazz_testing PRIVATE JAZZ_EMBED_LIBRARY)
target_link_libraries(jazz_testing PRIVATE jz)

# Imports are relative to the working directory
function(jz_add_script_test name program script)
  get_filename_component(directory ${script} DIRECTORY)
  add_test(NAME ${name} WORKING_DIRECTORY ${directory}
    COMMAND ${CMAKE_COMMAND} -DJAZZ=$<TARGET_FILE:${program}>
      -DOPTION=${ARGN} -DSCRIPT=${script} -P ${CMAKE_CURRENT_SOURCE_DIR}/check.cmake)
endfunction()

file(GLOB scripts CONFIGURE_DEPENDS run/*.jz fail/*.jz)
foreach(script IN LISTS scripts)
  file(RELATIVE_PATH name ${CMAKE_CURRENT_SOURCE_DIR} ${script})
  jz_add_script_test(${name} jazz_testing ${script})
endforeach()

# expressions.jz needs a host
file(GLOB examples CONFIGURE_DEPENDS ${PROJECT_SOURCE_DIR}/examples/*.jz)
foreach(script IN LISTS examples)
  get_filename_component(name ${script} NAME)
  jz_add_script_test(ast/${name} jazz_testing ${script} --ast)
  jz_add_script_test(bytecode/${name} jazz_testing ${script} --bytecode)
  if(NOT name STREQUAL "expressions.jz")
    jz_add_script_test(examples/${name} jazz_testing ${script})
  endif()
endforeach()

# The real program reads the library from disk
foreach(name json syntax)
  jz_add_script_test(disk/${name} jazz ${CMAKE_CURRENT_SOURCE_DIR}/run/${name}.jz)
endforeach()
