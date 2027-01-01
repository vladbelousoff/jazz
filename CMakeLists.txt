cmake_minimum_required(VERSION 3.21)
project(jazz VERSION 0.0.1 LANGUAGES C)

# Like Visual Studio, which also starts with Debug
get_property(is_multi_config GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)
if(PROJECT_IS_TOP_LEVEL AND NOT is_multi_config AND NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Debug CACHE STRING "Debug, Release or RelWithDebInfo" FORCE)
endif()

# Windows has this directory in PATH, and it doesn't need an administrator
if(PROJECT_IS_TOP_LEVEL AND WIN32 AND CMAKE_INSTALL_PREFIX_INITIALIZED_TO_DEFAULT)
  file(TO_CMAKE_PATH "$ENV{LOCALAPPDATA}/Microsoft/WindowsApps" prefix)
  set(CMAKE_INSTALL_PREFIX ${prefix} CACHE PATH "Where to install jazz" FORCE)
endif()

set(CMAKE_C_STANDARD 17)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# Give extracted files the time of extraction, so a changed URL rebuilds them
if(POLICY CMP0135)
  cmake_policy(SET CMP0135 NEW)
endif()

option(JZ_SANITIZE "Stop on memory errors, leaks and undefined behavior" OFF)
if(JZ_SANITIZE AND MSVC)
  add_compile_options(/fsanitize=address)
elseif(JZ_SANITIZE)
  add_compile_options(-fsanitize=address,undefined -fno-sanitize-recover=undefined)
  add_link_options(-fsanitize=address,undefined)
endif()

include(FetchContent)
FetchContent_Declare(yyjson
  URL https://github.com/ibireme/yyjson/archive/refs/tags/0.13.0.tar.gz
  URL_HASH SHA256=34e0f62a2bc11ab20d601e8ca1cc2b2079503aa45119a19133d89d19b94a0fae)
set(YYJSON_INSTALL OFF)
FetchContent_MakeAvailable(yyjson)

# The sources are UTF-8, which only MSVC has to be told
if(MSVC)
  add_compile_options($<$<COMPILE_LANGUAGE:C>:/utf-8>)
endif()

add_library(jz STATIC
  src/jz.c
  src/jz_arena.c
  src/jz_ast_json.c
  src/jz_bytecode.c
  src/jz_check.c
  src/jz_compile.c
  src/jz_fs.c
  src/jz_host.c
  src/jz_lexer.c
  src/jz_library.c
  src/jz_liveness.c
  src/jz_log.c
  src/jz_manifest.c
  src/jz_memory.c
  src/jz_module.c
  src/jz_names.c
  src/jz_native.c
  src/jz_report.c
  src/jz_syntax.c
  src/jz_system.c
  src/jz_token.c
  src/jz_parser.c
  src/jz_grammar.c
  src/jz_types.c
  src/jz_utf8.c
  src/jz_value.c
  src/jz_value_json.c
  src/jz_vm.c)
target_include_directories(jz PUBLIC include)
find_package(Threads REQUIRED)
target_link_libraries(jz PRIVATE yyjson Threads::Threads ${CMAKE_DL_LIBS})
if(UNIX)
  target_link_libraries(jz PRIVATE m)
endif()
if(CMAKE_C_COMPILER_ID STREQUAL "GNU")
  # Otherwise GCC joins the jumps that jz_vm_loop keeps apart
  set_source_files_properties(src/jz_vm.c PROPERTIES
    COMPILE_OPTIONS "-fno-gcse;-fno-crossjumping")
endif()
target_compile_definitions(jz PUBLIC JZ_DEBUG=$<CONFIG:Debug>)
target_compile_definitions(jz PRIVATE $<$<BOOL:${WIN32}>:WIN32_LEAN_AND_MEAN>)

add_executable(jazz jazz.c)
target_link_libraries(jazz PRIVATE jz)
target_compile_definitions(jazz PRIVATE JAZZ_VERSION="${PROJECT_VERSION}")

# The program looks for these next to itself. The last two are for packages that
# it has to build
foreach(directory lib include cmake)
  add_custom_target(jazz_${directory} COMMAND ${CMAKE_COMMAND} -E copy_directory
    ${CMAKE_CURRENT_SOURCE_DIR}/${directory} $<TARGET_FILE_DIR:jazz>/${directory})
  add_dependencies(jazz jazz_${directory})
endforeach()

if(PROJECT_IS_TOP_LEVEL)
  if(EMSCRIPTEN)
    add_subdirectory(web)
  else()
    enable_testing()
    add_subdirectory(tests)

    function(install_jazz program_directory directory)
      install(TARGETS jazz DESTINATION ${program_directory} ${ARGN})
      install(DIRECTORY lib include cmake DESTINATION ${directory} ${ARGN})
      install(FILES LICENSE DESTINATION ${directory} ${ARGN})
      install(FILES ${yyjson_SOURCE_DIR}/LICENSE DESTINATION ${directory}
        RENAME LICENSE-yyjson ${ARGN})
    endfunction()

    # For cmake --install. Files of an older version go, but not `packages`
    set(directory lib/jazz)
    if(WIN32)
      set(directory jazz)
    endif()
    set(installed "\$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX}/${directory}")
    install(CODE "file(REMOVE_RECURSE
      \"${installed}/lib\" \"${installed}/include\" \"${installed}/cmake\")")
    if(WIN32)
      install_jazz(. ${directory})
    else()
      install_jazz(${directory} ${directory})
      set(link ${CMAKE_CURRENT_BINARY_DIR}/link/jazz)
      file(MAKE_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/link)
      file(CREATE_LINK ../lib/jazz/jazz ${link} SYMBOLIC)
      install(FILES ${link} DESTINATION bin)
    endif()

    # What cpack puts into the archive of a release
    install_jazz(. . COMPONENT archive EXCLUDE_FROM_ALL)
    install(DIRECTORY examples DESTINATION . COMPONENT archive EXCLUDE_FROM_ALL
      PATTERN build EXCLUDE)
    set(CPACK_INSTALL_CMAKE_PROJECTS "${CMAKE_BINARY_DIR};jazz;archive;/")
    include(CPack)
  endif()
endif()
