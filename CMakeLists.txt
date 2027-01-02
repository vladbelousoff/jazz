cmake_minimum_required(VERSION 3.21...3.24)
file(STRINGS include/jz.h version REGEX "define JZ_VERSION")
string(REGEX MATCH "[0-9.]+" version "${version}")
project(jazz VERSION ${version} LANGUAGES C)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS include/jz.h)

if(PROJECT_IS_TOP_LEVEL AND NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Debug CACHE STRING "Debug, Release or RelWithDebInfo" FORCE)
endif()

set(CMAKE_C_STANDARD 17)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(JZ_SANITIZE "Stop on memory errors, leaks and undefined behavior" OFF)
if(JZ_SANITIZE AND MSVC)
  add_compile_options(/fsanitize=address)
elseif(JZ_SANITIZE)
  add_compile_options(-fsanitize=address,undefined -fno-sanitize-recover=undefined)
  add_link_options(-fsanitize=address,undefined)
endif()

# Programs that embed Jazz have it inside, unless they want this too
option(JZ_SHARED "Make Jazz a shared library, for packages with libraries"
  ${PROJECT_IS_TOP_LEVEL})
set(type STATIC)
if(JZ_SHARED AND NOT EMSCRIPTEN)
  set(type SHARED)
  set(CMAKE_POSITION_INDEPENDENT_CODE ON)
endif()

include(FetchContent)
FetchContent_Declare(yyjson
  URL https://github.com/ibireme/yyjson/archive/refs/tags/0.13.0.tar.gz
  URL_HASH SHA256=34e0f62a2bc11ab20d601e8ca1cc2b2079503aa45119a19133d89d19b94a0fae)
set(YYJSON_INSTALL OFF)
FetchContent_MakeAvailable(yyjson)

# The sources are UTF-8, which only MSVC has to be told
if(MSVC)
  add_compile_options(/utf-8)
endif()

add_library(jz ${type}
  src/jz.c
  src/jz_arena.c
  src/jz_bytecode.c
  src/jz_check.c
  src/jz_compile.c
  src/jz_debug.c
  src/jz_decode.c
  src/jz_fs.c
  src/jz_host.c
  src/jz_lexer.c
  src/jz_library.c
  src/jz_liveness.c
  src/jz_log.c
  src/jz_manifest.c
  src/jz_math.c
  src/jz_memory.c
  src/jz_module.c
  src/jz_names.c
  src/jz_native.c
  src/jz_report.c
  $<IF:$<BOOL:${EMSCRIPTEN}>,web/socket.c,src/jz_socket.c>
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
if(WIN32)
  target_compile_definitions(jz PRIVATE WIN32_LEAN_AND_MEAN)
  target_link_libraries(jz PRIVATE ws2_32)
else()
  target_link_libraries(jz PRIVATE m)
endif()
if(CMAKE_C_COMPILER_ID STREQUAL "GNU")
  # Otherwise GCC joins the jumps that jz_vm_loop keeps apart
  set_source_files_properties(src/jz_vm.c PROPERTIES
    COMPILE_OPTIONS "-fno-gcse;-fno-crossjumping")
endif()
target_compile_definitions(jz
  PUBLIC JZ_DEBUG=$<CONFIG:Debug>
  PRIVATE JZ_SHARED=$<STREQUAL:${type},SHARED>)
set_target_properties(jz PROPERTIES WINDOWS_EXPORT_ALL_SYMBOLS ON)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  # Packages can have another yyjson
  target_link_options(jz PRIVATE LINKER:--exclude-libs,ALL)
endif()

add_executable(jazz jazz.c jazz_print.c)
target_link_libraries(jazz PRIVATE jz yyjson)

# The program looks for everything next to itself, also when it's installed
set_target_properties(jazz PROPERTIES
  BUILD_WITH_INSTALL_RPATH ON
  INSTALL_RPATH $<IF:$<PLATFORM_ID:Darwin>,@executable_path,$ORIGIN>)
foreach(directory lib include)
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

    function(install_jazz directory)
      install(TARGETS jazz jz DESTINATION ${directory} ${ARGN})
      install(DIRECTORY lib include DESTINATION ${directory} ${ARGN})
    endfunction()

    # For cmake --install
    if(WIN32)
      set(directory .)
      if(CMAKE_INSTALL_PREFIX_INITIALIZED_TO_DEFAULT)
        # It's in PATH already, and doesn't need an administrator
        file(TO_CMAKE_PATH "$ENV{LOCALAPPDATA}/Microsoft/WindowsApps" prefix)
        set(CMAKE_INSTALL_PREFIX ${prefix} CACHE PATH "Where to install jazz" FORCE)
      endif()
    else()
      # Only a link goes to the other programs in PATH
      set(directory jazz)
      set(link ${CMAKE_CURRENT_BINARY_DIR}/link)
      file(CREATE_LINK ../jazz/jazz ${link} SYMBOLIC)
      install(FILES ${link} DESTINATION bin RENAME jazz)
    endif()

    # Removes the files of an older version. Other programs can have some there too
    set(old "\$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX}/${directory}")
    install(CODE "
      file(GLOB old \"${old}/lib/*.jz\" \"${old}/include/jz*\")
      file(REMOVE \${old} \"${old}/include/JazzConfig.cmake\")")
    install_jazz(${directory})

    # What cpack puts into the archive of a release
    install_jazz(. COMPONENT archive EXCLUDE_FROM_ALL)
    install(FILES LICENSE DESTINATION . COMPONENT archive EXCLUDE_FROM_ALL)
    install(FILES ${yyjson_SOURCE_DIR}/LICENSE DESTINATION .
      RENAME LICENSE-yyjson COMPONENT archive EXCLUDE_FROM_ALL)
    install(DIRECTORY examples DESTINATION . COMPONENT archive EXCLUDE_FROM_ALL
      PATTERN build EXCLUDE)
    set(CPACK_INSTALL_CMAKE_PROJECTS "${CMAKE_BINARY_DIR};jazz;archive;/")
    include(CPack)
  endif()
endif()
