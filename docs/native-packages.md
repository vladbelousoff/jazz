# Native packages

> **This is a design, not a feature.** None of it is in Jazz yet. A prototype
> [was tested](#what-was-tested) on Windows and Linux, but with an older API of Jazz.

Today a script can only do what the program around it offers, so `jazz` is limited to its small
library. With native packages, anybody can add what's missing, like sound, windows or a
database, and share it.

- **A package is a directory** with a manifest, some `.jz` files, and a dynamic library for each
  system.
- **No new syntax.** The `.jz` file declares functions with `external`, like the files in
  [lib](../lib) do.
- **To use one**, put it into `packages` next to your script and import it.
- **One library fits all.** It works in `jazz` and in every program that embeds it, even when
  they were built with different compilers.
- **Problems show up before the script starts**, like a missing function, a wrong type or an old
  dependency.

### To decide

These choices change how Jazz works today, or are hard to take back:

1. **Imports start next to the script**, not in the working directory. Scripts that rely on the
   working directory would have to change.
2. **Every package needs a `jazz.json`**, even without a library, so that it has a version.
3. **No `jazz add` at first.** People share archives. The command can come later without changing
   any package.

## Using a package

Unpack it next to your script, or next to `jazz` to share it between projects:

```
main.jz
packages/
  hello/
```

```
import hello;

print(hello.double(21)); // 42
```

**Only use packages from people you trust.** A library can do everything on your computer that
you can.

### Where Jazz looks for imports

For `import hello;`, `jazz` tries these in order:

1. `lib/hello.jz` next to `jazz`
2. `hello` in the directory given with `--packages`
3. `hello.jz` next to the script
4. `packages/hello` next to the script
5. `packages/hello` next to `jazz`

Your files win over installed packages, so installing one never changes what your script means.
Inside a package it's the other way around, so your files don't get in its way.

Only the files of a package can use its name. Otherwise, a script could declare its functions
again with the wrong types. Paths passed to `fs` or `syntax` still start in the working
directory.

### When something is wrong

All of these stop the script from loading, and go to the [reporter](embedding.md#problems) of the
program:

| Problem | Message |
| --- | --- |
| No library for this system | ``Error: The package `hello` has no library for linux-arm64, only for windows-x64, linux-x64`` |
| A function is missing in the library | ``Error at packages/hello/hello.jz:3:17: `hello.add` is missing in packages/hello/linux-x64/hello.so`` |
| A function has other types | ``Error at packages/hello/hello.jz:3:17: `hello.add` is (float, int) -> int in the script, but (int, int) -> int in packages/hello/linux-x64/hello.so`` |
| A dependency is missing | ``Error at packages/http/http.jz:3:8: The package `http` needs `url` 1.2.0, which isn't installed`` |
| A dependency is too old | ``Error at packages/http/http.jz:3:8: The package `http` needs `url` 1.2.0, but packages/url has 1.0.3`` |
| The library needs a newer Jazz | ``Error: Can't load packages/hello/linux-x64/hello.so for the package `hello`: It needs a newer version of Jazz`` |
| The library can't start | ``Error: The package `sound` can't start: No audio device`` |
| Your own file has the package's name | ``Error at main.jz:3:7: Unknown name `hello`, hello.jz doesn't have `package hello;` `` |

## Making a package

This one has a function in C and one in Jazz:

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
| `name` | **Required.** The name of the package and of its directory |
| `version` | **Required.** Three numbers, like `"1.2.0"` |
| `libraries` | The library for each system. Leave it out if there is only Jazz code |
| `dependencies` | Every package that this one imports, with the oldest version that works, like `{"url": "1.2.0"}` |
| `jazz` | The oldest version of Jazz that works |

Other keys, like `license`, are for people and tools. Jazz ignores them.

A system is `windows`, `linux` or `macos`, followed by `-x64` or `-arm64`. Two of them can share
a file, like a universal library on macOS.

An installed dependency fits if its first number is the same and the rest isn't lower. So
**raise the first number when others have to change their code**.

### The .jz file

```
package hello;

export external add(a: int, b: int) -> int;

export double(n: int) -> int {
  return add(n, n);
}
```

In a package with `libraries`, the library implements everything that is `external`. A package
can have more files: `import hello.words;` loads `words.jz` from its directory.

Names of packages and imported files are limited to ASCII letters, digits and `_`, because a
letter like `é` can change when an archive is unpacked on another system.

### The library

Only `jz_package_open` is required. It registers the functions under their full names, with
[their types](embedding.md#types-in-c):

```c
#include "jz_package.h"

static bool
add(jz_script* script, const jz_value* args, size_t arg_count,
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
  return jz_vm_register(vm, "hello.add", "(int, int) -> int", add, NULL, NULL);
}
```

C++ is shorter, and finds out the types itself:

```cpp
#include "jz.hpp"
#include "jz_package.h"

bool
jz_package_open(jz_vm* vm)
{
  return jz::bind(vm, "hello.add", [](int32_t a, int32_t b) { return a + b; });
}
```

The [embedding guide](embedding.md) applies here too, except for machines and for loading scripts.
So a library can also [call functions](embedding.md#calling-a-script-in-c) that a script gives it.

### State

`jz_package_open` runs for every script that imports the package. **Keep state there, not in
global variables.** This package counts from one in every script:

```c
#include "jz_package.h"

#include <stdlib.h>

static bool
next(jz_script* script, const jz_value* args, size_t arg_count,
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
  if (!number
      || !jz_vm_register(vm, "ticket.next", "() -> int", next, number, free)) {
    free(number);
    return false;
  }

  return true;
}
```

- **The state lives as long as the script is loaded**, so it stays between calls. A program that
  loads a changed script starts with a new one.
- **Several functions can share it.** All functions of a package are released together, so pass
  `release` only to the first one that you register. In C++, let the lambdas share a
  `std::shared_ptr`.
- **Handles can outlive it**, when the program frees its machine first. If releasing one needs the
  state, give it [a share](embedding.md#handles-in-c).

If the package can't start, say why with `jz_package_error`, and return `false`:

```c
jz_package_error(vm, "No audio device");
```

### Building it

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

This puts the package for your system into `build/packages/hello`, and makes sure it works on
other computers, for example by linking the C runtime statically on Windows. The new
`--packages` option lets you try it without installing.

There is nothing to link to, so a single command works as well:

| System | Command |
| --- | --- |
| Windows | `cl /LD /std:c17 /I jazz\include hello.c` |
| Linux | `gcc -shared -fPIC -fvisibility=hidden -I jazz/include hello.c -o hello.so` |
| macOS | `clang -dynamiclib -fvisibility=hidden -I jazz/include hello.c -o hello.dylib` |

**Link other libraries statically** if you can. You can also ship them next to yours, but with
unique file names. If two packages bring the same name, both get the one loaded first.

### Sharing it

Build the library on each system, for example with a GitHub workflow, and share an archive of
the directory. On Linux, build on an old system, because the library may not load on systems
that are older than that.

## Programs that embed Jazz

Nothing changes until a program calls `jz_vm_add_packages`. Without it, no script can load a
library.

- **Your loader comes first**, so packages can't replace your program's files.
- **Your functions win** over those of a package. If you register all of them, the library isn't
  even loaded. That makes packages work where libraries can't be loaded, like in a browser.
- **Don't add a directory** if you don't trust the people who can put files there.
- **A [guard](embedding.md#endless-scripts) doesn't stop a library**, only scripts.

## How it works

### Libraries use the Jazz of the program

A struct or handle in a `jz_value` is just an index into a table of the thread. A library with
its own copy of Jazz would look into its own, empty table. So it has to **use the Jazz of the
program that loads it**.

That program hands over a table with a pointer for each function a library may call, described
in `jz_api.h`. `jz_package.h` wraps the pointers in functions with the usual names, so the code
looks the same as in a program, and [jz.hpp](../include/jz.hpp) works in both.

The library exports a single variable, `jz_package_info`, which `jz_package.h` defines. Other
languages can export the same struct without using C:

```c
typedef struct
{
  uint32_t version;   /* Of the table that the library was made for */
  const jz_api** api; /* Where the program that loads it puts the table */
  bool (*open)(jz_vm* vm);
} jz_package_export;
```

### From loading a script to unloading it

1. **Check.** Jazz reads the `jazz.json` of each package, then parses and checks all files. With
   `--ast`, `--bytecode` or a mistake in the script, it loads no library.
2. **Load.** Dependencies first, Jazz loads each library, compares the version, hands over the
   table and calls `jz_package_open`. A library can only register names of its own package. In
   the end, every `external` function must be there, with the right types.
3. **Run and call.** The functions are already looked up, so calling a library costs about the same
   as calling the program.
4. **Unload.** When nothing uses the script anymore, or its machine is freed, the functions of its
   packages are released.

What `jz_package_open` registers **belongs to the script that is loading**, not to the machine. So
scripts don't share the state of a package, and a library never replaces a function of the program.
If the program has a function with the same name, the one of the library is never called, but still
released at the end.

Libraries stay loaded until the process ends. The next script only calls `jz_package_open` again.

On Windows, a library finds others only in its own directory and the system, never in `PATH` or
the working directory. On Linux and macOS, packages can't see each other's functions by accident.

### Versions of the table

`JZ_API_VERSION` is a single number. New functions go to the end of the table and raise it. So a
library works with the Jazz it was built for **and every later one**.

From the first release on, this can't change anymore:

- A `jz_value` has 8 bytes and is passed by value.
- Ids are FNV-1a hashes of names.
- `jz_name` has a text and an id. The numbers of `jz_kind` stay, and new ones follow at the end.
- Types are spelled as they are now, so old libraries still fit.
- The functions in the table keep their parameters and what they do.

Everything else can, like the inside of a value, how arrays are stored, and the bytecode.

### New functions

| Function | What it does |
| --- | --- |
| `jz_vm_add_packages(vm, directory)`<br>`vm.add_packages(directory)` in C++ | Lets scripts import the packages in a directory |
| `jz_package_error(vm, fmt, ...)` | Explains why `jz_package_open` returns `false` |
| `jz_source_is_import(source)` | Tells a loader if a file is for an `import`, or if the script asked for it with `syntax.parseFile` |

## Releases of Jazz

Nobody should have to build Jazz to try a package. Each system gets a download with `jazz`,
`lib`, `include` and `cmake`, which is enough to run scripts and make packages.

- Jazz needs a **version number**, which it doesn't have yet, like `JZ_VERSION` in `jz.h`.
  `jazz --version` should also print the name of the system, as used in `jazz.json`.
- On Windows, link the C runtime statically, or `jazz` needs `VCRUNTIME140.dll`.
- On Linux, don't link everything statically, or `jazz` can't load libraries.
- Scripts could start with `#!/usr/bin/env jazz`, which is an error today.

## Limits

- The playground can't load libraries.
- Only one version of a package can be installed, and two packages can't share a name.
- A library can have threads, but they can't use the machine. They can fill a queue that the
  script asks for.
- On Windows, text that a library prints itself can end up in the wrong order in a file. Better
  return it and let the script print it.
- `int` and `float` have 32 bits, and there is no type for binary data. Packages for databases
  or the network will soon need more.

## Rejected ideas

| Idea | Why not |
| --- | --- |
| A copy of Jazz in every library | It [wouldn't find](#libraries-use-the-jazz-of-the-program) the program's structs and handles |
| Jazz as a shared library | Every program would have to switch to it, and ship a build that fits all packages |
| Linking to functions of the program | On Windows, it ties a library to one `.exe`. It would work in `jazz.exe`, but not in a game |
| One exported C function per `external` | Names like `Counter.value` need extra rules, and there's no place for state |
| A function that runs when a script is unloaded | `release` already does, and nobody has to remember it |
| Calling any C library directly | The `.jz` file would have to describe C types and who frees what. Mistakes would crash |

## What was tested

**The prototype is older than the current API**, so these are still to be tested:

- Functions that belong to a script, and are released with it
- The types of a library, and `jz_package_error`
- Problems that go to the reporter

Otherwise, it has everything above except `vm.add_packages` and the releases. All 127 tests of
Jazz pass with it on Windows (Visual Studio 2022) and Linux (GCC 15), though the expected message
of one had to change. Also tested:

- **Packages** in C and C++ with structs, handles, generic functions and callbacks, and a small
  one in Rust
- **Mixed compilers**: Clang with Visual Studio, and GCC 11 with GCC 15
- **Mistakes**: every message in the table above, and errors in `jazz.json`
- **Threads**: eight that use the same package, with ThreadSanitizer
- **Memory**: errors and leaks, with AddressSanitizer and Valgrind
- **Speed**: as fast as calling the program on Windows, 2 to 3 ns slower on Linux

macOS, ARM and the browser weren't available.

## Steps

Each step is useful by itself. In the prototype, the first four took about 1,700 new lines, together
with `jz_call`, which Jazz has now:

1. Fix what's in the way. On Windows, `jazz` doesn't find `lib` when its path has letters like
   `é` or `ж`.
2. Look for imports next to the script. This also fixes `syntax.parseFile("json.jz")`, which
   reads the library's file today instead of yours.
3. Add packages without libraries, with `jazz.json`, dependencies and `--packages`.
4. Add libraries, with functions that belong to a script, the table, `jz_package.h`, the CMake
   function, and tests that build small packages, including broken ones.
5. Write a guide for authors, and add an example package.
6. Make releases.
