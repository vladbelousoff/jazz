# Jazz

Jazz is a small, strictly typed scripting language. Run scripts from the command line, or
embed Jazz in your C or C++ program.

**[Try it in your browser](https://vladbelousoff.github.io/jazz/)** ·
[Learn the language](examples/README.md) ·
[Debug it](docs/debugging.md) ·
[Embed it](docs/embedding.md)

```
import json;

struct Player {
  name: string,
  hp: int = 100,
}

enum Event {
  Hit(amount: int),
  Heal(amount: int),
  Died,
}

apply(player: Player, event: Event) -> Player {
  return match event {
    Hit(amount) => Player { ..player, hp: player.hp - amount },
    Heal(amount) => Player { ..player, hp: player.hp + amount },
    Died => Player { ..player, hp: 0 },
  };
}

let hero = Player { name: "Ada" };
let hurt = apply(hero, Event.Hit(30));

print(json.encode(hurt)); // {"name":"Ada","hp":70}
print(hero.hp); // 100, the original didn't change
```

- **Mistakes show up early.** Forget to handle `Died` above, and the script won't even start:
  ``Error at 15:10: `match` doesn't handle `Died` ``.
- **Values never change.** You get a new player, and the old one stays as it was. Memory is
  only copied when something still uses the old value.
- **No classes.** You get structs, enums, traits, generics and closures instead.
- **Plain C.** The only dependency is [yyjson](https://github.com/ibireme/yyjson), and CMake
  downloads it for you.

## Getting started

**Download** the archive for your system from the
[releases](https://github.com/vladbelousoff/jazz/releases), unpack it, and run an example:

```sh
./jazz examples/hello.jz
```

- **On macOS**, run `xattr -dr com.apple.quarantine .` in the directory first. Otherwise macOS refuses
  to start programs that you downloaded.
- **On Linux**, you need glibc 2.28 or newer, which distributions have since about 2019.

**To run `jazz` from any directory**, keep the unpacked files together and link to the program:

```sh
sudo mkdir -p /usr/local/bin
sudo ln -s "$PWD/jazz" /usr/local/bin/jazz
```

On Windows, search the start menu for "Edit environment variables for your account", and add the
unpacked directory to `Path`.

**Or build it yourself**, with CMake 3.21 or newer and a C17 compiler:

```sh
cmake -S . -B build
cmake --build build
build/jazz examples/hello.jz
```

With Visual Studio, look for the program in `build/Debug`. If you move `jazz`, **move what
is next to it too**: the library `libjz.so`, `libjz.dylib` or `jz.dll`, and the directories `lib`
and `include`.

**To run `jazz` from any directory**, install it:

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build build --config RelWithDebInfo
sudo cmake --install build --config RelWithDebInfo
```

- **Better install `RelWithDebInfo`.** The default is `Debug`, which is good for working on Jazz, but runs
  scripts much slower. `RelWithDebInfo` is optimized, and a debugger can still show where it crashed.
- **On Linux and macOS**, it goes to `/usr/local/jazz`, with a link in `/usr/local/bin`.
- **On Windows**, leave out `sudo`. It goes to `%LOCALAPPDATA%\Microsoft\WindowsApps`, which is already
  in `Path`.
- **Another place?** Add a prefix, like `--prefix ~/.local`. On most Linux systems, that one works
  without `sudo`. On Windows, add that directory to `Path` yourself.
- **To update it**, install again. That replaces the old files, but keeps your `packages`.
- **To remove it** on Linux and macOS, delete the directory and the link. On Windows, delete `jazz.exe`,
  `jz.dll`, `jz.lib`, `lib` and `include`, but look into the last two first, because other programs can
  use them too.

| Command | What it does |
| --- | --- |
| `jazz file.jz one two` | Runs a script with the arguments `one` and `two` |
| `jazz --check file.jz` | Finds the mistakes without running it, also in scripts for other programs |
| `jazz --ast file.jz` | Prints the syntax tree as JSON |
| `jazz --bytecode file.jz` | Prints the compiled instructions |
| `jazz --version` | Prints the version and the system, like `jazz 0.1.0 linux-x64` |
| `jazz --debug 25299 file.jz` | Waits for a [debugger](docs/debugging.md), like Visual Studio Code or Neovim |
| `jazz --packages directory file.jz` | Also looks for [packages](docs/native-packages.md) in this directory |

## The library

Basics like `print`, `input` and `range` are always there. Import the rest:

| Package | What it's for |
| --- | --- |
| [`console`](lib/console.jz) | Printing to `stderr`, or without a new line ([example](examples/output.jz)) |
| [`fs`](lib/fs.jz) | Text files and directories ([example](examples/files.jz)) |
| [`json`](lib/json.jz) | Turning values into JSON and back ([example](examples/output.jz)) |
| [`math`](lib/math.jz) | `sqrt`, `min`, `sin` and the like ([example](examples/math.jz)) |
| [`process`](lib/process.jz) | The arguments of the script ([example](examples/arguments.jz)) |
| [`result`](lib/result.jz) | `Result<T>`, for functions that can fail ([example](examples/errors.jz)) |
| [`syntax`](lib/syntax.jz) | Tokens and syntax trees, for writing your own tools ([example](examples/parsing.jz)) |

**Need more?** [Packages](docs/native-packages.md) can add anything that C and C++ can do. Put them
into `packages` next to your script, and `jazz` builds them when you import them. For a start, try
[dice.jz](examples/dice.jz), which gets its random numbers from a package.

## Embedding

Link the library in your `CMakeLists.txt`:

```cmake
add_subdirectory(jazz)
target_link_libraries(app PRIVATE jz)
```

Jazz is then **inside of your program**, so there is no other file to ship. Only
[packages with a library](docs/native-packages.md#programs-that-embed-jazz) need it as a shared library.

Then give your scripts something to call:

```cpp
#include "jz.hpp"

#include <cstdio>
#include <string>

int
main()
{
  jz::vm vm;
  vm.bind("playSound", [](const std::string& name) {
    std::printf("Playing %s\n", name.c_str());
  });

  jz::script script = vm.load("game.jz", R"(
    external playSound(name: string);
    jump(height: int) -> int {
      playSound("jump");
      return height + 1;
    }
  )");
  auto jump = script.find<int(int)>("jump");
  return jump(2) != 3;
}
```

This is the C++20 API, and there is [one for C](docs/embedding.md#the-c-api) too. The
[embedding guide](docs/embedding.md) shows how to keep the state of a script, share structs, enums
and objects, and [what to ship](docs/embedding.md#imports) with your program.

## The playground

The [playground](https://vladbelousoff.github.io/jazz/) is Jazz compiled to WebAssembly. Your
scripts never leave the browser. Click a line number and then "Debug" to
[stop there](docs/debugging.md#in-the-playground). To build it, install
[Emscripten](https://emscripten.org/docs/getting_started/downloads.html), and on Windows also
[Ninja](https://ninja-build.org) or Make:

```sh
emcmake cmake -S . -B build/web -DCMAKE_BUILD_TYPE=Release
cmake --build build/web
```

Then open `build/web/site/index.html`. Every push to `main`
[publishes](.github/workflows/playground.yml) a new version.

## Working on Jazz

```sh
ctest --test-dir build -C Debug --output-on-failure
```

**After changing the C code**, run them with sanitizers too. They find memory errors and, on Linux,
leaks:

```sh
cmake -S . -B build/sanitize -DCMAKE_BUILD_TYPE=Debug -DJZ_SANITIZE=ON
cmake --build build/sanitize
ctest --test-dir build/sanitize --output-on-failure
```

If the linker can't find `libasan`, install it (`libasan` and `libubsan` on Fedora), or use Clang with
`CC=clang CXX=clang++`.

The tests need a C++20 compiler. Most are scripts that say what they should print:

```
print(1 + 2); // => 3
```

To add one, drop a file into the right directory. [check_script.cpp](tests/check_script.cpp)
explains the comments. The [examples](examples) are tested the same way.

| Directory | For scripts that |
| --- | --- |
| [tests/run](tests/run) | Work |
| [tests/fail](tests/fail) | Have mistakes that Jazz finds before they run |
| [tests/crash](tests/crash) | Stop with an error while they run |
| [tests/packages](tests/packages) | Import packages |
| [tests/native](tests/native) | Import packages with a library in C or C++ |

### Making a release

1. Change `JZ_VERSION` in [include/jz.h](include/jz.h), and push it to `main`.
2. Push a tag with the same version, like `git tag v0.1.0 && git push origin v0.1.0`.
3. [GitHub](.github/workflows/release.yml) builds and tests Jazz on Windows, Linux and macOS, and makes
   a **draft** with an archive for each. Check it on the page with the releases, and publish it.

To only build and test everywhere, start the workflow `Release` by hand. Without a tag, it makes no
draft.
