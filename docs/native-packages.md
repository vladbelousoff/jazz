# Native packages

This is a design for packages that people can share. A package contains Jazz code, and can
bring a dynamic library written in C, C++ or another native language. None of this is in
Jazz yet, but a prototype [was tested](#what-was-tested) on Windows and Linux.

Today a script can only do what the program around it offers, so `jazz` itself is limited to
its small library. With native packages, anybody can add what is missing, like sound,
windows or a database. Embedding Jazz keeps working as before.

## In short

- A package is a directory with a manifest called `jazz.json`, the `.jz` files that scripts
  import, and a dynamic library for each system.
- The `.jz` file declares the functions of the library with `external`, like the files in
  [lib](../lib) do today. There is no new syntax.
- To use a package, put its directory into `packages` next to your script and import it.
- The library doesn't link to Jazz. The program that loads it hands over a table with the
  functions of [jz.h](../include/jz.h). So the same library works in `jazz` and in every
  program that embeds Jazz, even if they were built with different compilers.
- Mistakes show up before the script starts, like wrong types, a missing library or
  function, or a dependency that is too old.

### To decide

These choices change how Jazz works today, or are hard to take back:

1. **Imports start next to the script.** Today `jazz` looks for them in the working
   directory, so a script with imports only runs from one place. Scripts that rely on this
   would have to change.
2. **Libraries can call functions of a script**, with a new function `jz_call`. Until now, a
   program can only keep such functions and return them.
3. **Every package needs a `jazz.json`**, even without a library. This way every package has
   a version, and Jazz can check dependencies.
4. **There is no `jazz add` at first.** People share packages as archives. The command can
   come later without changing any package.

## Making a package

This package has one function in C and one in Jazz:

```
hello/
  jazz.json
  hello.jz
  windows-x64/hello.dll
  linux-x64/hello.so
  macos-arm64/hello.dylib
```

### The manifest

```json
{
  "name": "hello",
  "version": "1.0.0",
  "description": "Adds numbers",
  "license": "MIT",
  "libraries": {
    "windows-x64": "windows-x64/hello.dll",
    "linux-x64": "linux-x64/hello.so",
    "macos-arm64": "macos-arm64/hello.dylib"
  }
}
```

| Key | Meaning |
| --- | --- |
| `name` | The name of the package and of its directory |
| `version` | Three numbers, like `"1.2.0"` |
| `libraries` | The library for each system, relative to `jazz.json`. Leave it out if the package only has Jazz code |
| `dependencies` | The packages that this one imports, with the oldest version that works, like `{"url": "1.2.0"}` |
| `jazz` | The oldest version of Jazz that works |

Only `name` and `version` are required. Jazz ignores keys that it doesn't know, so
`description` and `license` are for people and for tools.

The name of a system is `windows`, `linux` or `macos`, followed by `-x64` or `-arm64`. Two
systems can use the same file, which is handy for universal libraries on macOS.

An installed version fits if its first number is the same as in `dependencies`, and the rest
isn't lower. So authors raise the first number when others have to change their code.

A package has to list everything it imports from other packages. Otherwise it would work for
its author, who has all of them, and fail for others.

### The .jz file

```
package hello;

export external add(a: int, b: int) -> int;

export double(n: int) -> int {
  return add(n, n);
}
```

In a package with `libraries`, the library implements everything that is `external`. In all
other files, that is still up to the program that runs the script.

A package can have more files. `import hello.words;` loads `words.jz` from its directory.

Like all names in Jazz, those of packages and imported files can only have ASCII letters,
digits and `_`. A letter like `é` could change when somebody unpacks the package on another
system, and then the import wouldn't find it. The directories around `packages` can still
have any name.

### The library

```c
#include "jz_package.h"

static bool
add(jz_vm* vm, const jz_value* args, size_t arg_count,
    jz_value* result, void* user)
{
  int32_t a;
  int32_t b;
  if (arg_count != 2 || !jz_get_int(args[0], &a) || !jz_get_int(args[1], &b)) {
    return false;
  }

  *result = jz_int(a + b);
  return true;
}

bool
jz_package_open(jz_vm* vm)
{
  return jz_vm_register(vm, "hello.add", add, NULL);
}
```

`jz_package_open` is the only function that a package has to define. It registers the others
under their full names, like a program that embeds Jazz. The rest of the [embedding
guide](embedding.md) applies too, including structs, enums, handles and generic functions.
Only the functions that a program needs are missing, like the ones that create machines and
run scripts.

In C++, it is shorter:

```cpp
#include "jz.hpp"
#include "jz_package.h"

bool
jz_package_open(jz_vm* vm)
{
  return jz::bind(vm, "hello.add", [](int32_t a, int32_t b) { return a + b; });
}
```

`jz_package_open` runs for every script that imports the package. So state belongs there,
and not into global variables. This package counts from one in every script:

```c
#include "jz_package.h"

#include <stdlib.h>

static bool
next(jz_vm* vm, const jz_value* args, size_t arg_count,
     jz_value* result, void* user)
{
  int32_t* number = user;
  *result = jz_int(++*number);
  return true;
}

bool
jz_package_open(jz_vm* vm)
{
  int32_t* number = calloc(1, sizeof(*number));
  if (!number || !jz_vm_on_end(vm, free, number)) {
    free(number);
    return false;
  }

  return jz_vm_register(vm, "ticket.next", next, number);
}
```

### Building it

With CMake, one function does everything:

```cmake
cmake_minimum_required(VERSION 3.21)
project(hello C)

include(${JAZZ}/cmake/JazzPackage.cmake)
jz_add_package(hello hello.c hello.jz jazz.json)
```

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DJAZZ=path/to/jazz
cmake --build build --config Release
jazz --packages build/packages test.jz
```

This puts the package for your system into `build/packages/hello`. The name and the path of
the library come from `jazz.json`, and a name that no script could import is an error. The
function also makes sure that the package works on other computers. On Windows, for example,
it links the C runtime statically.

`--packages` is a new option for trying out packages that aren't installed. They come before
the files next to the script, because `hello.jz` is often one of them.

There is nothing to link to, so a single command works as well:

| System | Command |
| --- | --- |
| Windows | `cl /LD /std:c17 /I jazz\include hello.c` |
| Linux | `gcc -shared -fPIC -fvisibility=hidden -I jazz/include hello.c -o hello.so` |
| macOS | `clang -dynamiclib -fvisibility=hidden -I jazz/include hello.c -o hello.dylib` |

If the package needs other libraries, it is best to link them statically. You can also put
them next to its own, but then their file names should be unique. If two packages bring a
library with the same name, both get the one that was loaded first.

## Using a package

Unpack it into `packages` next to your script:

```
main.jz
packages/
  hello/
```

```
import hello;

print(hello.double(21)); // 42
```

If several projects need it, put it into `packages` next to `jazz` instead.

A library can do everything on your computer that you can, so only use packages from people
you trust.

### Where Jazz looks for imports

For `import hello;`, `jazz` tries these places in order:

1. `lib/hello.jz` next to `jazz`
2. `hello` in the directory given with `--packages`
3. `hello.jz` next to the script
4. `packages/hello` next to the script
5. `packages/hello` next to `jazz`

Your own files come before installed packages. Otherwise, installing one could change what
an import in your script means. For the files of a package it is the other way around, so
that your files don't get in their way.

Only the files in its directory can use the name of a package. Otherwise, a script could
declare the functions of the library again, with the wrong types.

Paths that a script passes to `files` or `syntax` stay relative to the working directory.

### When something is wrong

All of these stop the script before its first line runs:

| Problem | Message |
| --- | --- |
| There is no library for this system | ``The package `hello` has no library for linux-arm64, only for windows-x64, linux-x64`` |
| The library doesn't have a function | ``Error at packages/hello/hello.jz:3:17: `hello.add` is missing in packages/hello/linux-x64/hello.so`` |
| A dependency is missing | ``Error at packages/http/http.jz:3:8: The package `http` needs `url` 1.2.0, which isn't installed`` |
| A dependency is too old | ``Error at packages/http/http.jz:3:8: The package `http` needs `url` 1.2.0, but packages/url has 1.0.3`` |
| The library was built for a newer Jazz | ``Can't load packages/hello/linux-x64/hello.so for the package `hello`: It needs a newer version of Jazz`` |
| The library can't start | ``The package `sound` can't start: No audio device`` |
| Your own file has the name of the package | ``Unknown name `hello`, hello.jz doesn't have `package hello;` `` |

## How it works

### Libraries use the Jazz of the program

A struct or a handle isn't stored inside of a `jz_value`. The value is an index into a table
that belongs to the thread. A library with its own copy of Jazz would look into its own,
empty table. So it has to use the Jazz of the program that loads it.

`jz_api.h` describes how. It has a struct with a version, and a pointer for each function
that a library may call. `jz_package.h` defines functions with the usual names, which only
forward to those pointers. So the code of a library looks the same as in a program, and
[jz.hpp](../include/jz.hpp) works in both.

The library exports a single variable, `jz_package_info`, which `jz_package.h` defines:

```c
typedef struct
{
  uint32_t version;   /* Of the table that the library was made for */
  const jz_api** api; /* Where the program that loads it puts the table */
  bool (*open)(jz_vm* vm);
} jz_package_export;
```

Other languages can export the same struct, without using C.

### From the import to the end of the script

1. On the first import from a package, Jazz reads its `jazz.json`. Then it parses and checks
   all files as it does today. For `--ast`, `--bytecode`, or a script with mistakes, no
   library is loaded.
2. Before the first statement runs, Jazz loads the libraries, dependencies first. It
   compares the version, hands over the table and calls `jz_package_open`. A library can
   only register names that start with the name of its package. In the end, every `external`
   function of the package must be there.
3. The script runs. Its functions are already looked up at that point, so a call into a
   library costs about the same as a call into the program.
4. When the script is over, also after an error, its variables are cleared. Then the
   functions given to `jz_vm_on_end` run, the last one first.
5. Libraries stay loaded until the process ends. The next script only calls
   `jz_package_open` again.

### Versions of the table

The version of the table is one number, `JZ_API_VERSION`. New functions go to the end of the
table and raise it, and the ones that are there never change. So a library works with the
Jazz that it was built for and with every later one. To support older versions as well,
build it with their headers.

From the first release on, this can't change anymore:

- A `jz_value` has 8 bytes and is passed by value.
- Ids are FNV-1a hashes of names. They can't be unique for all names, but Jazz doesn't run a
  script in which two names have the same id, and finds functions by their text.
- The functions in the table keep their parameters and what they do.

What is inside of a value, how arrays are stored, and the bytecode can still change, because
libraries never look there.

### Loading a library

On Windows, the other libraries that a package needs only come from its own directory and
from the system, never from `PATH` or the working directory. On Linux and macOS, a library
can't see the functions of other packages by accident.

## New functions

| Function | What it does |
| --- | --- |
| `jz_vm_add_packages(vm, directory)`<br>`vm.add_packages(directory)` in C++ | Lets scripts import the packages in a directory |
| `jz_vm_on_end(vm, fn, user)` | Runs a function when the script is over |
| `jz_call(vm, function, args, count, &out)` | Calls a function of the script from a running `external` function |
| `jz_source_is_import(source)` | Tells a loader if the file is for an `import`. Otherwise the script asked for it, with `syntax.parseFile` |
| `jz::bind(vm, name, function)` | Does the same as `vm.bind`, for libraries in C++ |

## Programs that embed Jazz

Nothing changes until a program calls `jz_vm_add_packages`. Without it, no script can load a
library.

- A loader comes before the packages, so they can't replace the files of your program.
- If your program registers a function of a package itself, yours is used. If it registers
  all of them, the library isn't loaded. This also makes a package work where libraries
  can't be loaded, like in a browser.
- A library can do everything that your program can. Don't add a directory if you don't
  trust the people who can put files there.

## Sharing

A package is shared as an archive of its directory. The author builds the library on each
system, for example with a GitHub workflow, and puts the results together. On Linux, it is
best to build on an old system, because the library may not load on systems that are older.

If a dependency is missing, the message says which package and version to get. Later, `jazz
add` could download them. It would only need `jazz.json`, so existing packages work with it.

### Releases of Jazz

People won't build Jazz just to try a package, so there has to be a download for each
system. With `jazz`, `lib`, `include` and `cmake` in it, it is enough to run scripts and to
make packages.

- Jazz needs a version number, which it doesn't have yet. `jazz --version` should also print
  the name of the system, as it is used in `jazz.json`.
- On Windows, the C runtime should be linked statically. Otherwise, `jazz` only starts where
  `VCRUNTIME140.dll` is installed.
- On Linux, `jazz` can't be linked completely statically, because then it can't load
  libraries.
- Scripts could start with `#!/usr/bin/env jazz`. Today this is an error.

## Limits

- The playground can't load libraries.
- Only one version of a package can be installed at a time. Two packages with the same name
  can't be used together.
- A library can have its own threads, but they can't use the machine. They can fill a queue
  that the script asks for.
- On Windows, text that a library prints itself can end up in the wrong order when the
  output goes to a file. It is better to return the text and let the script print it.
- `int` and `float` have 32 bits, and there is no type for binary data. Packages for
  databases or the network will soon need more than that.

## Rejected ideas

- **A copy of Jazz in every library.** It wouldn't find the structs and handles of the
  program, as [explained above](#libraries-use-the-jazz-of-the-program).
- **Jazz as a shared library.** Every program that embeds Jazz would have to switch to it
  and ship a build that fits all packages.
- **Linking to functions of the program.** On Windows, this ties a library to one `.exe`. It
  would work in `jazz.exe`, but not in a game.
- **One exported C function for each `external` function.** This needs rules to turn names
  like `Counter.value` into C names, and the functions couldn't have state. `jz_vm_register`
  already solves both.
- **Calling any C library directly.** The `.jz` file would have to describe C types,
  pointers and who frees the memory. A mistake there would crash instead of showing a
  message.

## What was tested

The prototype has everything above except `vm.add_packages` and the part about releases. All
127 tests of Jazz pass with it on Windows (Visual Studio 2022) and Linux (GCC 15). For one
of them, the expected message had to change.

These were tested as well:

- Packages in C and C++ with structs, handles, generic functions and callbacks, and a small
  one in Rust
- Libraries from other compilers than the program: Clang with Visual Studio, and GCC 11 with
  GCC 15
- Every message in the table above, and mistakes in `jazz.json`
- Eight threads that use the same package, with ThreadSanitizer
- Memory errors and leaks, with AddressSanitizer and Valgrind
- Speed: on Windows, calling a package is as fast as calling the program. On Linux, it takes
  2 to 3 ns longer

macOS, ARM and the browser weren't available for testing.

## Steps

Each step is useful by itself. The prototype has about 1,700 new lines for the first five:

1. Fix what is in the way. On Windows, `jazz` doesn't find `lib` when its path has letters
   like `é` or `ж`. Scripts can also claim `package console;`, because `console` is missing
   in `jz_module_library_name`.
2. Look for imports next to the script. This also fixes `syntax.parseFile("json.jz")`, which
   reads the file of the library today instead of yours.
3. Add packages without libraries, with `jazz.json`, dependencies and `--packages`.
4. Add `jz_vm_on_end` and `jz_call`.
5. Add libraries, with the table, `jz_package.h` and the CMake function. The tests build
   small packages, including broken ones.
6. Write a guide for authors, and add an example package.
7. Make releases.
