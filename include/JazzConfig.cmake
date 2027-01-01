# For packages with a library:
#
#   find_package(Jazz REQUIRED)
#   jz_add_package(hello hello.c)

set(JAZZ_INCLUDE ${CMAKE_CURRENT_LIST_DIR})
if(TARGET jz)
  set(JAZZ_LIBRARY jz)
else()
  find_library(JAZZ_LIBRARY jz PATHS ${JAZZ_INCLUDE}/.. NO_DEFAULT_PATH NO_CACHE REQUIRED)
endif()

# Adds the library of a package from its C and C++ files. It is a normal target,
# so target_link_libraries and the like work too
function(jz_add_package name)
  add_library(${name} MODULE ${ARGN})
  target_include_directories(${name} PRIVATE ${JAZZ_INCLUDE})
  target_link_libraries(${name} PRIVATE ${JAZZ_LIBRARY})

  # The name and place where Jazz looks for it
  set_target_properties(${name} PROPERTIES
    OUTPUT_NAME ${name}
    PREFIX ""
    LIBRARY_OUTPUT_DIRECTORY $<1:${PROJECT_BINARY_DIR}>)
  if(APPLE)
    set_target_properties(${name} PROPERTIES SUFFIX .dylib)
  endif()

  if(NOT DEFINED CMAKE_C_STANDARD)
    set_target_properties(${name} PROPERTIES C_STANDARD 17)
  endif()
  if(NOT DEFINED CMAKE_CXX_STANDARD)
    set_target_properties(${name} PROPERTIES CXX_STANDARD 20)
  endif()

  # Packages can't get in each other's way, and need nothing that is missing on
  # other computers
  set_target_properties(${name} PROPERTIES
    SKIP_BUILD_RPATH ON # The program has loaded Jazz already
    C_VISIBILITY_PRESET hidden
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON
    MSVC_RUNTIME_LIBRARY MultiThreaded$<$<CONFIG:Debug>:Debug>)
  if(MSVC)
    target_compile_options(${name} PRIVATE /utf-8)
  elseif(MINGW)
    target_link_options(${name} PRIVATE -static)
  endif()
endfunction()
