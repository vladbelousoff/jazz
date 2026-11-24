cmake_minimum_required(VERSION 3.21)
project(jazz C)

set(CMAKE_C_STANDARD 17)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

add_library(jz STATIC src/jz.c)
target_include_directories(jz PUBLIC include)

add_executable(jazz jazz.c)
target_link_libraries(jazz PRIVATE jz)

