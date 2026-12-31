# Jazz

Jazz is a small, strictly typed scripting language. You can run scripts from the command
line, or embed Jazz in a C or C++ program.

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

Types are checked before a script runs. If you forget to handle `Died` in the script above,
it won't start, and you'll see ``Error at 15:10: `match` doesn't handle `Died` ``.

Values are immutable. "Changing" a player gives you a new player, and the old one stays as
it was. This is cheaper than it sounds, because memory is only copied when something else
still uses the old value.

There are no classes. You work with structs, enums, traits, generics and closures. The
[examples](examples/README.md) go through all of them and are the best place to learn the
language. You can run and change them in the
[playground](https://vladbelousoff.github.io/jazz/), without installing anything.

Jazz itself is written in plain C. It depends only on
[yyjson](https://github.com/ibireme/yyjson), which CMake downloads for you.

## Building

You need CMake 3.21 or newer and a C17 compiler.

```sh
cmake -S . -B build
cmake --build build
build/jazz examples/hello.jz
```

With Visual Studio, the program ends up in `build/Debug` instead of `build`.

The build also copies the [lib](lib) directory next to the program. If you move `jazz`
somewhere else, move `lib` along with it, or imports like `json` won't be found.

## Running scripts

`jazz file.jz` runs a script. Anything you put after the file name is passed on to the
script, even if it looks like an option.

Two options help when you want to see what Jazz makes of your code: `jazz --ast file.jz`
prints the syntax tree as JSON, and `jazz --bytecode file.jz` prints the compiled
instructions.

Common functions like `print`, `input` and `map` are always available. The rest of the
library has to be imported:

- [`console`](lib/console.jz) prints to `stderr`, or without a new line at the end
  ([example](examples/builtins.jz)).
- [`files`](lib/files.jz) reads and writes text files, and works with directories
  ([example](examples/files.jz)).
- [`json`](lib/json.jz) turns any value into JSON.
- [`process`](lib/process.jz) gives you the script's arguments
  ([example](examples/arguments.jz)).
- [`syntax`](lib/syntax.jz) gives you the tokens and the syntax tree of Jazz code, in case
  you want to write your own tools ([example](examples/parsing.jz)).

## The playground

The playground is Jazz compiled to WebAssembly, with an editor around it. Besides the
output, it shows the syntax tree and the bytecode of your script. Scripts run and stay in
your browser, and the files they write are gone after each run.

To build it yourself, install [Emscripten](https://emscripten.org/docs/getting_started/downloads.html):

```sh
emcmake cmake -S . -B build/web
cmake --build build/web
```

This makes a single file, `build/web/site/index.html`, which you can open without a server.
On Windows, `emcmake` also needs [Ninja](https://ninja-build.org) or Make.

Every push to `main` [publishes](.github/workflows/playground.yml) the page on GitHub Pages.

## Embedding Jazz

Link the library in your `CMakeLists.txt`:

```cmake
add_subdirectory(jazz)
target_link_libraries(app PRIVATE jz)
```

Then give your scripts something to call. This example uses the C++20 API, but there is also
a [C API](docs/embedding.md#the-c-api).

```cpp
#include "jz.hpp"

#include <cstdio>
#include <string>

int
main()
{
  jz::library library;
  jz::vm vm;
  vm.bind("playSound", [](const std::string& name) {
    std::printf("Playing %s\n", name.c_str());
  });

  return !vm.exec(R"(
    external playSound(name: string);
    playSound("jump");
  )");
}
```

If your scripts import `console`, `json`, `process` or `syntax`, ship those files from
[lib](lib) with your program. Jazz looks for them in the working directory, unless you [load
them yourself](docs/embedding.md#imports). Think twice before you ship `files.jz`, since it lets
scripts [read and write anything](docs/embedding.md#access-to-files) that your program can.

The [embedding guide](docs/embedding.md) covers the rest, including how to share structs,
enums and objects with scripts.

## Working on Jazz itself

Run the tests with:

```sh
ctest --test-dir build -C Debug --output-on-failure
```

They need a C++20 compiler, and CMake downloads [doctest](https://github.com/doctest/doctest)
for them. Most tests are scripts that say in comments what they should print:

```
print(1 + 2); // => 3
```

To add one, put a file into [tests/run](tests/run). Scripts with mistakes that Jazz should
find before they run go into [tests/fail](tests/fail), and scripts that stop with an error
while they run go into [tests/crash](tests/crash). The comments are explained in
[check_script.cpp](tests/check_script.cpp).
