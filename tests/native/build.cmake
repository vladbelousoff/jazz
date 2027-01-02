# What can go wrong while jazz builds a package, with a copy of it
set(directory ${OUTPUT}/moved)
file(REMOVE_RECURSE ${OUTPUT}/first ${directory})
file(COPY ${SOURCE}/packages/hello ${SOURCE}/packages/fast ${SOURCE}/packages/bad_code
  DESTINATION ${OUTPUT}/first/packages)
file(WRITE ${OUTPUT}/first/main.jz "import hello;\nprint(hello.add(1, 2));\n")
file(WRITE ${OUTPUT}/first/bad.jz "import bad_code;\n")

function(expect directory script wanted)
  execute_process(COMMAND ${JAZZ} ${directory}/${script}
    OUTPUT_VARIABLE output ERROR_VARIABLE output)
  if(NOT output MATCHES "${wanted}")
    message(FATAL_ERROR "${script} in ${directory} printed:\n${output}")
  endif()
endfunction()

expect(${OUTPUT}/first bad.jz
  "^Error: Can't build the package `bad_code`: [^\n]*error[^\n]*\nAll of it is in [^\n]*build.log\r?\n$")

# Without CMake, only what is there already works
set(path "$ENV{PATH}")
set(ENV{PATH} "")
expect(${OUTPUT}/first main.jz
  "^Error: Can't build the package `[a-z]+`: It needs CMake, which isn't installed\r?\n$")
set(ENV{PATH} "${path}")
expect(${OUTPUT}/first main.jz "^3\r?\n$")
set(ENV{PATH} "")
expect(${OUTPUT}/first main.jz "^3\r?\n$")
set(ENV{PATH} "${path}")

# A package can be moved, and is built again when a file changes
file(RENAME ${OUTPUT}/first ${directory})
file(READ ${directory}/packages/hello/hello.c text)
string(REPLACE "a + b" "a + b * 100" text "${text}")
file(WRITE ${directory}/packages/hello/hello.c "${text}")
expect(${directory} main.jz "^201\r?\n$")
file(GLOB libraries ${directory}/packages/hello/build/*/hello-*)
list(LENGTH libraries count)
if(NOT count EQUAL 1)
  message(FATAL_ERROR "Old libraries are still there: ${libraries}")
endif()

# It doesn't matter how the path of the script is written
set(ENV{PATH} "")
execute_process(COMMAND ${JAZZ} main.jz WORKING_DIRECTORY ${directory}
  OUTPUT_VARIABLE output ERROR_VARIABLE output)
set(ENV{PATH} "${path}")
if(NOT output MATCHES "^201\r?\n$")
  message(FATAL_ERROR "main.jz in its own directory printed:\n${output}")
endif()

# Libraries that aren't there
file(COPY ${SOURCE}/packages/other_system ${SOURCE}/packages/no_file
  DESTINATION ${directory}/packages)
file(WRITE ${directory}/other.jz "import other_system;\n")
file(WRITE ${directory}/no_file_here.jz "import no_file;\n")
expect(${directory} other.jz
  "^Error: The package `other_system` has no library for [a-z]+-[a-z0-9]+, only for amiga, commodore\r?\n$")
expect(${directory} no_file_here.jz
  "^Error: Can't load [^\n]*/missing.so for the package `no_file`: [^\n]+\n$")

# A library that was built for another version is built again, if it can be
set(directory ${OUTPUT}/old)
set(hello ${directory}/packages/hello)
file(REMOVE_RECURSE ${directory})
file(COPY ${SOURCE}/packages/hello ${SOURCE}/packages/fast DESTINATION ${directory}/packages)
file(WRITE ${directory}/main.jz "import hello;\nprint(hello.add(1, 2));\n")
file(READ ${hello}/hello.c text)
string(REPLACE "#include \"jz.h\"\n"
  "#include \"jz.h\"\n#undef JZ_VERSION\n#define JZ_VERSION \"0.0.0\"\n" old "${text}")
file(WRITE ${hello}/hello.c "${old}")
set(reason "It was built for Jazz 0.0.0, but this is [0-9.]+")
expect(${directory} main.jz "^Error: Can't load [^\n]* for the package `hello`: ${reason}\r?\n$")

file(GLOB library ${hello}/build/*/hello-*)
file(RENAME ${library} ${hello}/finished)
get_filename_component(system ${library} DIRECTORY)
get_filename_component(system ${system} NAME)
file(REMOVE_RECURSE ${hello}/build)
file(WRITE ${hello}/hello.c "${text}")
file(WRITE ${hello}/jazz.json "{\"name\": \"hello\", \"version\": \"1.0.0\",
  \"dependencies\": {\"fast\": \"1.0.0\"}, \"libraries\": {\"${system}\": \"finished\"}}")
set(ENV{PATH} "")
expect(${directory} main.jz "^Error: Can't build the package `hello`: It needs CMake, which isn't installed\r?
Its finished library doesn't work: ${reason}\r?\n$")
set(ENV{PATH} "${path}")
expect(${directory} main.jz "^3\r?\n$")
file(REMOVE ${hello}/CMakeLists.txt)
expect(${directory} main.jz "^Error: Can't load [^\n]*finished for the package `hello`: ${reason}\r?\n$")

# Packages that can't be written to are built somewhere else. Here, a file is in
# the way
set(directory ${OUTPUT}/read_only)
file(REMOVE_RECURSE ${directory})
file(COPY ${SOURCE}/packages/hello ${SOURCE}/packages/fast DESTINATION ${directory}/packages)
file(WRITE ${directory}/packages/hello/build "")
file(WRITE ${directory}/main.jz "import hello;\nprint(hello.add(1, 2));\n")
foreach(variable XDG_CACHE_HOME HOME LOCALAPPDATA)
  set(ENV{${variable}} ${directory}/home)
endforeach()
expect(${directory} main.jz "^3\r?\n$")
set(ENV{PATH} "")
expect(${directory} main.jz "^3\r?\n$")
