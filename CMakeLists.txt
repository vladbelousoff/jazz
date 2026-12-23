cmake_minimum_required(VERSION 3.21)
project(jazz C)

set(CMAKE_C_STANDARD 17)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

add_library(jz STATIC
  src/jz.c
  src/jz_lexer.c
  src/jz_log.c
  src/jz_memory.c
  src/jz_token.c
  src/jz_parser.c
  src/jz_grammar.c)
target_include_directories(jz PUBLIC include)
target_compile_definitions(jz PUBLIC JZ_DEBUG=$<CONFIG:Debug>)
target_compile_definitions(jz PRIVATE $<$<BOOL:${WIN32}>:WIN32_LEAN_AND_MEAN>)

add_executable(jazz jazz.c)
target_link_libraries(jazz PRIVATE jz)

