# Native packages

With a package, a script can use what `jazz` itself doesn't offer, like sound, windows or a
database.

- **A package is a directory** with a `jazz.json`, the `.jz` files listed in it, and maybe a library in C
  or C++.
- **To use one**, put it into `packages` next to your script and import it.
- **Source code is enough.** `jazz` builds the library with Meson the first time you need it.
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
`/usr/local/jazz`, or on Windows in `%LOCALAPPDATA%\Microsoft\WindowsApps`.

**Only use packages from people you trust.** A library can do everything on your computer that
you can, and so can its `meson.build`.

If a package only has source code for your system, the first start takes a few seconds. You need
[Meson](https://mesonbuild.com) and a C or C++ compiler for it. The result stays in the `build`
directory of the package, or [in your cache](#building) if you can't write there. It **is made again
when its files change**.

### Where Jazz looks for imports

For `import hello;`, `jazz` tries these in order:

1. `lib/hello.jz` next to `jazz`
2. `hello` in the directory given with `--packages`
3. `hello.jz` next to the script
4. `packages/hello` next to the script
5. `packages/hello` next to `jazz`

Your files win over installed packages, so installing one never changes what your script means.
Inside a package it's the other way around, so your files don't get in its way.

**The names of the [library](../README.md#the-library) are taken**, so a package can't be called `math` or
`json`.

Only the files in its `jazz.json` belong to a package. Otherwise, a script could declare its functions
again with the wrong types. Paths passed to `fs` or `syntax` still start in the working
directory.

### When something is wrong

All of these stop the script from loading, and go to the [reporter](embedding.md#problems) of the
program:

| Problem | Message |
| --- | --- |
| The code of the package has a mistake | ``Can't build the package `hello`: hello.c:6:10: error: ...``, and where to find the rest |
| There is no Meson | ``Can't build the package `hello`: It needs Meson, which isn't installed`` |
| The library is for another version of Jazz, and there is no source code | ``Can't load packages/hello/linux-x64/hello.so for the package `hello`: It was built for Jazz 0.0.2, but this is 0.1.0`` |
| No library for this system, and no source code | ``The package `hello` has no library for linux-arm64, only for windows-x64, linux-x64`` |
| A function is missing in the library | `` `hello.add` is missing in packages/hello/linux-x64/hello.so`` |
| A function has other types | `` `hello.add` is (float, int) -> int in the script, but (int, int) -> int in packages/hello/linux-x64/hello.so`` |
| A dependency is missing | ``The package `http` needs `url` 1.2.0, which isn't installed`` |
| A dependency is too old, or too new | ``The package `http` needs `url` 1.2.0, but packages/url has 1.0.3`` |
| The package isn't there | ``Can't read the module `hello` from hello.jz, and no package is called `hello` `` |
| The name is taken | ``The package in packages/math needs another name, because `math` belongs to the library`` |
| The program has Jazz inside | ``Can't load packages/hello/linux-x64/hello.so for the package `hello`: This program has Jazz inside, not as a shared library`` |
| The library can't start | ``The package `sound` can't start: No audio device`` |
| Your own file has the package's name | ``Unknown name `hello`, hello.jz is only a file and not a package`` |
| A file of the package isn't there | ``Can't read packages/hello/words.jz, which is in the jazz.json of `hello` `` |
| Only a part is imported | ``A package is imported as a whole, with `import hello;` `` |

## Making a package

**Start from the example**, [examples/packages/random](../examples/packages/random). It has an object
with methods, a generic function, errors, and functions in Jazz. Copy the directory, then change
`random` to the name of your package:

- The directory, `random.jz` and `random.cpp`
- `name` and `files` in `jazz.json`
- Both names in `meson.build`
- Every `"random.` in the `.cpp` file, like in `"random.create"`

If you miss one, the message tells you what doesn't fit.

The rest of this chapter explains each file with an even smaller package. It has one function in C and
one in Jazz:

```
hello/
  jazz.json
  hello.jz
  meson.build
  hello.c
```

A package without a library only needs the first two.

### The manifest

```json
{
  "name": "hello",
  "version": "1.0.0",
  "files": ["hello.jz"],
  "description": "Adds numbers",
  "license": "MIT"
}
```

| Key | Meaning |
| --- | --- |
| `name` | **Required.** The name of the package and of its directory |
| `version` | **Required.** Three numbers, like `"1.2.0"` |
| `files` | **Required.** All `.jz` files of the package, like `["hello.jz", "words.jz"]` |
| `dependencies` | Every package that this one imports, with the oldest version that works, like `{"url": "1.2.0"}` |
| `libraries` | [Finished libraries](#sharing-it), so that others don't have to build them |

Other keys, like `license`, are for people and tools. Jazz ignores them.

An installed dependency fits if its first number is the same and the rest isn't lower. So
**raise the first number when others have to change their code**. Before `1.0.0`, raise the second one
instead: `0.2.0` doesn't fit if somebody needs `0.1.0`.

### The .jz files

```
export external add(a: int, b: int) -> int;

export double(n: int) -> int {
  return add(n, n);
}
```

The library implements everything that is `external`.

**`import hello;` gives a script all files** in `jazz.json`. They know each other, so they don't
import each other. Only what has an `export` is visible outside of its file. Files can be in
directories too, like `"words/english.jz"`.

Names of packages and files are limited to ASCII letters, digits and `_`, and for files also `-` and
`.`, because a letter like `é` can change when an archive is unpacked on another system.

### The library

Only `JZ_PACKAGE` is required. It registers the functions under their full names, with
[their types](embedding.md#types-in-c):

```c
#include "jz.h"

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

JZ_PACKAGE(vm)
{
  return jz_vm_register(vm, "hello.add", "(int, int) -> int", add, NULL, NULL);
}
```

C++ is shorter, and finds out the types itself:

```cpp
#include "jz.hpp"

JZ_PACKAGE(vm)
{
  return jz::bind(vm, "hello.add", [](int32_t a, int32_t b) { return a + b; });
}
```

The [embedding guide](embedding.md) applies here too, except for machines and for loading scripts.
So a library can also [call functions](embedding.md#calling-a-script-in-c) that a script gives it.

### State

`JZ_PACKAGE` runs for every script that imports the package. **Keep state there, not in
global variables.** This package counts from one in every script:

```c
#include "jz.h"

#include <stdlib.h>

static bool
next(jz_script* script, const jz_value* args, size_t arg_count,
     jz_value* result, void* user)
{
  int32_t* number = user;
  *result = jz_int(++*number);
  return true;
}

JZ_PACKAGE(vm)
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

Put a `meson.build` **into the root of the package**, next to `jazz.json`. This is all you need:

```meson
project('hello', 'c')

shared_module('hello', 'hello.c')
```

Then run a script that imports the package, and `jazz` builds it. To try a package without
installing it, say where the directory with your packages is:

```sh
jazz --packages path/to/packages test.jz
```

- **The name has to be the one of the package.** List all C and C++ files after it.
- **For C++**, write `project('hello', 'cpp', default_options: 'cpp_std=c++20')`.
- **Everything else is normal Meson**, like `dependencies: dependency('sdl3')`. `jazz` only adds where
  `jz.h` and its library are.
- **Link other libraries statically** if you can. Otherwise two packages can bring different ones
  with the same name, and both get the one loaded first.

Your editor finds everything it needs in `build/<system>/meson/compile_commands.json`, after the first
build.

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

A system is `windows`, `linux` or `macos`, followed by `-x64` or `-arm64`.

- **A library only works with the version of Jazz that it was built for.** So also share the source
  code. Then `jazz` builds it for everybody with another version or system.
- **A library that works is used as it is**, even after you change the source code. So list it when
  you are done.
- **On Linux, build on an old system**, because it may not load on systems that are older than that.

## Programs that embed Jazz

Your program decides what scripts can do. Until it calls these, they can't use any package:

```cpp
vm.add_packages("packages"); // jz_vm_add_packages in C
vm.build_packages("jazz");   // jz_vm_build_packages in C
```

The first is enough for packages that have a library for your system. **The second allows running
Meson** for the others. It gets a directory with the shared library of Jazz, on Windows also `jz.lib`, and
[include](../include). Add the `jz_version.h` to `include` that Meson makes in
`subprojects/jazz/include` of your build directory.

**Libraries need Jazz as a shared library**, so ship `jz.dll`, `libjz.so` or `libjz.dylib` with your
program:

```meson
jazz = subproject('jazz', default_options: 'default_library=shared')
executable('app', 'app.cpp', dependencies: jazz.get_variable('jazz_dep'))
```

With `static`, Jazz is inside of your program, and only packages without a library work.

- **Your loader comes first**, so packages can't replace your program's files.
- **Your functions win** over those of a package. If you register all of them, the library isn't
  even loaded. That makes packages work where libraries can't be loaded, like in a browser.
- **Don't add a directory** if you don't trust the people who can put files there.
- **A [guard](embedding.md#endless-scripts) doesn't stop a library**, only scripts.

## How it works

### Libraries use the Jazz of the program

A struct or handle in a `jz_value` is just an index into a table of the thread. A library with
its own copy of Jazz would look into its own, empty table. So Jazz is **a shared library that the
program and all packages use together**: `jz.dll`, `libjz.so` or `libjz.dylib`.

`jazz` tells Meson to link to it. The program has loaded it already, so a package never searches for it,
and doesn't bring its own.

Jazz still changes a lot, so **a library only works with the version it was built for**. `JZ_PACKAGE`
remembers that version, and Jazz looks at it before it runs anything else. If it's another one, or if the
library can't be loaded, Jazz builds the source code instead.

### Building

`jazz` builds into `build/<system>` of the package, and adds a number to the name of the library. It
stands for the files of the package and of Jazz, with their sizes and times. So nothing runs when there
is already a library with the right number. A lock makes sure that only one process builds at a time.

If you can't write to the package, it builds into `jazz` in the cache of the user. That is `~/.cache`,
`~/Library/Caches` on macOS, and `%LOCALAPPDATA%` on Windows. Everything there can be deleted.

### From loading a script to unloading it

1. **Check.** Jazz reads the `jazz.json` of each package, then parses and checks all files. With
   `--check`, `--ast`, `--bytecode` or a mistake in the script, it loads no library.
2. **Load.** Dependencies first, Jazz builds and loads each library that the script needs, and calls
   `JZ_PACKAGE`. A library can only register names of its own package. In
   the end, every `external` function must be there, with the right types.
3. **Run and call.** The functions are already looked up, so calling a library costs about the same
   as calling the program.
4. **Unload.** When nothing uses the script anymore, or its machine is freed, the functions of its
   packages are released.

What `JZ_PACKAGE` registers **belongs to the script that is loading**, not to the machine. So
scripts don't share the state of a package, and a library never replaces a function of the program.
If the program has a function with the same name, the one of the library is never called, but still
released at the end.

Libraries stay loaded until the process ends. The next script only calls `JZ_PACKAGE` again.

On Windows, a library finds others only in its own directory and the system, never in `PATH` or
the working directory. On Linux and macOS, packages can't see each other's functions by accident.

## Limits

- The playground can only load packages without a library.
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
| A table with a pointer for each function of Jazz | Every function had to be written down three times. In return, programs could have Jazz inside and still load libraries |
| Linking to functions of the program | On Windows, it ties a library to one `.exe`. It would work in `jazz.exe`, but not in a game |
| One exported C function per `external` | Names like `Counter.value` need extra rules, and there's no place for state |
| A function that runs when a script is unloaded | `release` already does, and nobody has to remember it |
| Calling any C library directly | The `.jz` file would have to describe C types and who frees what. Mistakes would crash |

## What's next

**There is no `jazz add` yet.** People share archives, and the command can come later without changing
any package.
