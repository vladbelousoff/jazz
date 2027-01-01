# Native packages

With a package, a script can use what `jazz` itself doesn't offer, like sound, windows or a
database.

- **A package is a directory** with a `jazz.json`, some `.jz` files, and maybe a library in C or C++.
- **To use one**, put it into `packages` next to your script and import it.
- **Source code is enough.** `jazz` builds the library with CMake the first time you need it.
- **Problems show up before the script starts**, like a missing function, a wrong type or an old
  dependency.

| You want to | Read |
| --- | --- |
| Use packages that others made | [Using a package](#using-a-package) |
| Make your own | [Making a package](#making-a-package) |
| Allow packages in your program | [Programs that embed Jazz](#programs-that-embed-jazz) |
| Change how it works inside | [How it works](#how-it-works) |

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

If you [installed](../README.md#getting-started) `jazz`, "next to `jazz`" means in
`/usr/local/lib/jazz`, or on Windows in `%LOCALAPPDATA%\Microsoft\WindowsApps\jazz`. **You need write
access to a package there**, because `jazz` builds it in its directory.

**Only use packages from people you trust.** A library can do everything on your computer that
you can, and so can its `CMakeLists.txt`.

If a package only has source code for your system, the first start takes a few seconds. You need
CMake and a C or C++ compiler for it. The result stays in the `build` directory of the package, and
**is made again when its files change**.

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
| The code of the package has a mistake | ``Can't build the package `hello`: hello.c:6:10: error: ...``, and where to find the rest |
| There is no CMake | ``Can't build the package `hello`: It needs CMake, which isn't installed`` |
| No library for this system, and no source code | ``The package `hello` has no library for linux-arm64, only for windows-x64, linux-x64`` |
| A function is missing in the library | `` `hello.add` is missing in packages/hello/linux-x64/hello.so`` |
| A function has other types | `` `hello.add` is (float, int) -> int in the script, but (int, int) -> int in packages/hello/linux-x64/hello.so`` |
| A dependency is missing | ``The package `http` needs `url` 1.2.0, which isn't installed`` |
| A dependency is too old | ``The package `http` needs `url` 1.2.0, but packages/url has 1.0.3`` |
| The library is from another Jazz | ``Can't load packages/hello/linux-x64/hello.so for the package `hello`: It was built for another version of Jazz`` |
| The library can't start | ``The package `sound` can't start: No audio device`` |
| Your own file has the package's name | ``Unknown name `hello`, hello.jz doesn't have `package hello;` `` |

## Making a package

**Start from the example**, [examples/packages/random](../examples/packages/random). It has an object
with methods, a generic function, errors, and functions in Jazz. Copy the directory, then change
`random` to the name of your package:

- The directory, `random.jz` and `random.cpp`
- `name` in `jazz.json`
- `package random;` in the `.jz` file
- All names in `CMakeLists.txt`
- Every `"random.` in the `.cpp` file, like in `"random.create"`

If you miss one, the message tells you what doesn't fit.

The rest of this chapter explains each file with an even smaller package. It has one function in C and
one in Jazz:

```
hello/
  jazz.json
  hello.jz
  CMakeLists.txt
  hello.c
```

A package without a library only needs the first two.

### The manifest

```json
{
  "name": "hello",
  "version": "1.0.0",
  "description": "Adds numbers",
  "license": "MIT"
}
```

| Key | Meaning |
| --- | --- |
| `name` | **Required.** The name of the package and of its directory |
| `version` | **Required.** Three numbers, like `"1.2.0"` |
| `dependencies` | Every package that this one imports, with the oldest version that works, like `{"url": "1.2.0"}` |
| `libraries` | [Finished libraries](#sharing-it), so that others don't have to build them |

Other keys, like `license`, are for people and tools. Jazz ignores them.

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

The library implements everything that is `external`. A package can have more files:
`import hello.words;` loads `words.jz` from its directory. **Each file needs `package hello;`.**

Names of packages and imported files are limited to ASCII letters, digits and `_`, because a
letter like `é` can change when an archive is unpacked on another system.

### The library

Only `jz_package_init` is required. It registers the functions under their full names, with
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
jz_package_init(jz_vm* vm)
{
  return jz_vm_register(vm, "hello.add", "(int, int) -> int", add, NULL, NULL);
}
```

C++ is shorter, and finds out the types itself:

```cpp
#include "jz.hpp"
#include "jz_package.h"

bool
jz_package_init(jz_vm* vm)
{
  return jz::bind(vm, "hello.add", [](int32_t a, int32_t b) { return a + b; });
}
```

**Include `jz_package.h` in only one file**, the one with `jz_package_init`. The others need just
`jz.h` or `jz.hpp`.

The [embedding guide](embedding.md) applies here too, except for machines and for loading scripts.
So a library can also [call functions](embedding.md#calling-a-script-in-c) that a script gives it.

### State

`jz_package_init` runs for every script that imports the package. **Keep state there, not in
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
jz_package_init(jz_vm* vm)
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

Put a `CMakeLists.txt` **into the root of the package**, next to `jazz.json`. This is all you need:

```cmake
cmake_minimum_required(VERSION 3.21)
project(hello C)

find_package(Jazz REQUIRED)
jz_add_package(hello hello.c)
```

Then run a script that imports the package, and `jazz` builds it. To try a package without
installing it, say where the directory with your packages is:

```sh
jazz --packages path/to/packages test.jz
```

- **The name has to be the one of the package.** List all C and C++ files after it. For C++, write
  `project(hello CXX)`.
- **It's a normal CMake target**, so you can use `target_link_libraries(hello PRIVATE ...)`.
- **Link other libraries statically** if you can. Otherwise two packages can bring different ones
  with the same name, and both get the one loaded first.

To build it yourself, for example in an editor, run `cmake -B build -DJazz_DIR=<jazz>/cmake`, where
`<jazz>` is the directory with `lib` and `include`, like `/usr/local/lib/jazz`.

### Sharing it

**Share the directory without `build`**, and everybody with a compiler can use it.

To spare others the compiler, add libraries that are ready. Take them from
`build/<system>` after running a script, give them a simple name, and list them in `jazz.json`:

```json
"libraries": {
  "windows-x64": "windows-x64/hello.dll",
  "linux-x64": "linux-x64/hello.so",
  "macos-arm64": "macos-arm64/hello.dylib"
}
```

A system is `windows`, `linux` or `macos`, followed by `-x64` or `-arm64`. A library in this list is
always used as it is, and **the others are built from the source code**. They only work with the
version of Jazz that they were built for. On Linux, build them on an old system, because they may not
load on systems that are older than that.

## Programs that embed Jazz

Your program decides what scripts can do. Until it calls these, they can't use any package:

```cpp
vm.add_packages("packages");    // jz_vm_add_packages in C
vm.build_packages("jazz/cmake"); // jz_vm_build_packages in C
```

The first is enough for packages that have a library for your system. **The second allows running
CMake** for the others. It gets the directory with [JazzConfig.cmake](../cmake/JazzConfig.cmake), and
[include](../include) has to be next to that directory.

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
  size_t size;        /* Of jz_api, to notice other versions */
  const jz_api** api; /* Where the program that loads it puts the table */
  bool (*init)(jz_vm* vm);
} jz_package_export;
```

Jazz still changes a lot, so **a library only works with the version it was built for**. Packages with
source code don't notice, because they are built again.

### Building

`jazz` builds into `build/<system>` of the package, and adds a number to the name of the library. It
stands for the files of the package and of Jazz, with their sizes and times. So nothing runs when there
is already a library with the right number. A lock makes sure that only one process builds at a time.

### From loading a script to unloading it

1. **Check.** Jazz reads the `jazz.json` of each package, then parses and checks all files. With
   `--ast`, `--bytecode` or a mistake in the script, it loads no library.
2. **Load.** Dependencies first, Jazz builds and loads each library that the script needs, hands over
   the table and calls `jz_package_init`. A library can only register names of its own package. In
   the end, every `external` function must be there, with the right types.
3. **Run and call.** The functions are already looked up, so calling a library costs about the same
   as calling the program.
4. **Unload.** When nothing uses the script anymore, or its machine is freed, the functions of its
   packages are released.

What `jz_package_init` registers **belongs to the script that is loading**, not to the machine. So
scripts don't share the state of a package, and a library never replaces a function of the program.
If the program has a function with the same name, the one of the library is never called, but still
released at the end.

Libraries stay loaded until the process ends. The next script only calls `jz_package_init` again.

On Windows, a library finds others only in its own directory and the system, never in `PATH` or
the working directory. On Linux and macOS, packages can't see each other's functions by accident.

## Limits

- The playground can't load packages.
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

## What's next

**There is no `jazz add` yet.** People share archives, and the command can come later without changing
any package.
