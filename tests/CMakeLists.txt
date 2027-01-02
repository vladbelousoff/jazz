# Jazz itself only needs a C compiler
include(CheckLanguage)
check_language(CXX)
if(NOT CMAKE_CXX_COMPILER)
  message(STATUS "The tests need a C++ compiler, so they are left out")
  return()
endif()
enable_language(CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

FetchContent_Declare(doctest
  URL https://github.com/doctest/doctest/archive/refs/tags/v2.4.12.tar.gz
  URL_HASH SHA256=73381c7aa4dee704bd935609668cf41880ea7f19fa0504a200e13b74999c2d70)
set(DOCTEST_NO_INSTALL ON)
FetchContent_MakeAvailable(doctest)

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${PROJECT_BINARY_DIR}) # Windows needs jz.dll there

# The APIs for C and C++, which find the library in the working directory
foreach(name c_api cpp_api)
  add_executable(${name}_test ${name}_test.cpp)
  target_link_libraries(${name}_test PRIVATE jz doctest)
  add_test(NAME ${name} COMMAND ${name}_test
    WORKING_DIRECTORY ${PROJECT_SOURCE_DIR}/lib)
endforeach()

add_executable(debug_test debug_test.cpp)
target_link_libraries(debug_test PRIVATE jz doctest yyjson Threads::Threads
  $<$<BOOL:${WIN32}>:ws2_32>)
add_test(NAME debug COMMAND debug_test)

# jz.h also works with C++11, and jz.hpp without exceptions and RTTI
set_target_properties(c_api_test PROPERTIES CXX_STANDARD 11)
if(MSVC)
  target_compile_options(cpp_api_test PRIVATE /EHs-c- /GR-)
  target_compile_definitions(cpp_api_test PRIVATE _HAS_EXCEPTIONS=0)
else()
  target_compile_options(cpp_api_test PRIVATE
    -Wall -Wextra -fno-exceptions -fno-rtti)
endif()

# Scripts that say in comments what they print
add_executable(check_script check_script.cpp)
foreach(directory tests/run tests/fail tests/crash tests/packages examples)
  set(source ${PROJECT_SOURCE_DIR}/${directory})
  get_filename_component(directory ${directory} NAME)
  set(output ${CMAKE_CURRENT_BINARY_DIR}/${directory})
  file(MAKE_DIRECTORY ${output})
  file(GLOB scripts CONFIGURE_DEPENDS RELATIVE ${source} ${source}/*.jz)
  list(REMOVE_ITEM scripts dice.jz) # Has a library, see below
  foreach(script IN LISTS scripts)
    add_test(NAME ${directory}/${script} WORKING_DIRECTORY ${source}
      COMMAND check_script $<TARGET_FILE:jazz> ${script} ${output}/${script})
  endforeach()
endforeach()

# Imports start next to the script, not in the working directory
set(output ${CMAKE_CURRENT_BINARY_DIR}/paths)
file(MAKE_DIRECTORY ${output})
add_test(NAME paths WORKING_DIRECTORY ${PROJECT_SOURCE_DIR}/tests/paths
  COMMAND check_script $<TARGET_FILE:jazz> scripts/main.jz ${output}/main.jz)

add_test(NAME version COMMAND jazz --version)
set_tests_properties(version PROPERTIES
  PASS_REGULAR_EXPRESSION "^jazz ${CMAKE_PROJECT_VERSION} [a-z]+-[a-z0-9]+\r?\n$")

add_test(NAME debug_option COMMAND jazz --debug jazz
  ${PROJECT_SOURCE_DIR}/examples/hello.jz)
set_tests_properties(debug_option PROPERTIES
  PASS_REGULAR_EXPRESSION "No debugger can connect to `jazz`")

# Nothing runs, and nobody needs the functions of a program
add_test(NAME check_option WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/crash
  COMMAND jazz --check index.jz)
add_test(NAME check_option_external WORKING_DIRECTORY ${PROJECT_SOURCE_DIR}/examples
  COMMAND jazz --check externals.jz)
add_test(NAME check_option_error WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/fail
  COMMAND jazz --check globals.jz)
set_tests_properties(check_option_error PROPERTIES
  PASS_REGULAR_EXPRESSION "^Error at globals.jz:[0-9]+:[0-9]+: ")

add_test(NAME packages_option WORKING_DIRECTORY ${PROJECT_SOURCE_DIR}/tests/packages
  COMMAND check_script $<TARGET_FILE:jazz> scripts/option.jz ${output}/option.jz
    "--packages option")

add_test(NAME packages_option_missing WORKING_DIRECTORY ${PROJECT_SOURCE_DIR}/examples
  COMMAND jazz --packages nowhere math.jz)
set_tests_properties(packages_option_missing PROPERTIES
  PASS_REGULAR_EXPRESSION "^There is no directory nowhere\r?\n$")

# The library and the packages next to jazz are found in every directory
add_test(NAME unicode_path COMMAND ${CMAKE_COMMAND}
  -DJAZZ=$<TARGET_FILE:jazz> -DJZ=$<TARGET_FILE:jz> -DLIB=${PROJECT_SOURCE_DIR}/lib
  -DOUTPUT=${CMAKE_CURRENT_BINARY_DIR}/unicode_path
  -P ${CMAKE_CURRENT_SOURCE_DIR}/unicode_path.cmake)

add_test(NAME install COMMAND ${CMAKE_COMMAND}
  -DBUILD=${PROJECT_BINARY_DIR} -DCONFIG=$<CONFIG>
  -DOUTPUT=${CMAKE_CURRENT_BINARY_DIR}/install
  -P ${CMAKE_CURRENT_SOURCE_DIR}/install.cmake)

# The examples also show all of the syntax
set(source ${PROJECT_SOURCE_DIR}/examples)
file(GLOB examples CONFIGURE_DEPENDS RELATIVE ${source} ${source}/*.jz)
foreach(example IN LISTS examples)
  add_test(NAME ast/${example} WORKING_DIRECTORY ${source}
    COMMAND jazz --ast ${example})
  add_test(NAME bytecode/${example} WORKING_DIRECTORY ${source}
    COMMAND jazz --bytecode ${example})
endforeach()

if(NOT JZ_SHARED)
  return()
endif()

# Packages with libraries. Some are ready, and jazz builds the others
set(source ${CMAKE_CURRENT_SOURCE_DIR}/native)
set(output ${CMAKE_CURRENT_BINARY_DIR}/native)
file(MAKE_DIRECTORY ${output}/output)
add_test(NAME native_setup COMMAND ${CMAKE_COMMAND}
  -DSOURCE=${source} -DEXAMPLES=${PROJECT_SOURCE_DIR}/examples -DOUTPUT=${output}
  -P ${source}/setup.cmake)
set_tests_properties(native_setup PROPERTIES FIXTURES_SETUP native)
file(GLOB scripts CONFIGURE_DEPENDS RELATIVE ${source} ${source}/*.jz)
foreach(script IN LISTS scripts ITEMS dice.jz)
  add_test(NAME native/${script} WORKING_DIRECTORY ${output}
    COMMAND check_script $<TARGET_FILE:jazz> ${script} ${output}/output/${script})
  set_tests_properties(native/${script} PROPERTIES FIXTURES_REQUIRED native)
endforeach()
add_test(NAME native_build COMMAND ${CMAKE_COMMAND}
  -DJAZZ=$<TARGET_FILE:jazz> -DSOURCE=${source}
  -DOUTPUT=${CMAKE_CURRENT_BINARY_DIR}/native_build -P ${source}/build.cmake)

find_package(Jazz REQUIRED NO_MODULE PATHS ${PROJECT_SOURCE_DIR}/include NO_DEFAULT_PATH)
foreach(name ticket missing_function wrong_type fails fails_silently foreign_name
    twice depends)
  jz_add_package(${name} native/library.c)
  target_compile_definitions(${name} PRIVATE NAME=${name})
  set_target_properties(${name} PROPERTIES OUTPUT_NAME library SUFFIX .so
    LIBRARY_OUTPUT_DIRECTORY $<1:${output}/packages/${name}>
    ARCHIVE_OUTPUT_DIRECTORY $<1:${output}/packages/${name}>)
endforeach()
