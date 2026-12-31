# Jazz

**A small, strictly typed scripting language for gameplay code.**
Embed it in a C or C++ game, and write the game logic in scripts.

**[Learn the language](examples/README.md)** ·
**[Embed it in your game](docs/embedding.md)** ·
**[Build and run](#build-and-run)**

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

println(json.encode(hurt)); // {"name":"Ada","hp":70}
println(hero.hp); // 100, the original didn't change
```

## Why Jazz?

- **Mistakes show up early.** Types are checked before a script runs. Forget
  `Died` above, and you get `` Error at 15:10: `match` doesn't handle `Died` ``.
- **No surprise changes.** Values are immutable. An update makes a new value, and
  copies memory only when something else still uses the old one.
- **Data and functions, no classes.** You get structs, enums, traits, generics and
  closures instead.
- **Easy to embed.** Jazz is pure C, and its only dependency is
  [yyjson](https://github.com/ibireme/yyjson), which CMake downloads for you.

## Build and run

You need **CMake 3.21** and a **C17 compiler**.

```sh
cmake -S . -B build
cmake --build build
build/jazz examples/hello.jz
```

Functions like `println`, `filter` and `map` are built in. The rest of the library is in
[lib](lib), which the build copies next to the program. So **keep the `lib` directory
there** if you move `jazz` somewhere else.

| Import | What you get |
| --- | --- |
| [`import files;`](lib/files.jz) | [Text files and directories](examples/files.jz) |
| [`import json;`](lib/json.jz) | Any value as JSON |
| [`import process;`](lib/process.jz) | [The arguments of the script, and printing to stderr](examples/arguments.jz) |
| [`import syntax;`](lib/syntax.jz) | The tokens and the syntax tree of Jazz code, [for your own tools](examples/parsing.jz) |

Visual Studio puts the program in `build/Debug` instead.

| Command | What it does |
| --- | --- |
| `jazz file.jz` | Runs a script |
| `jazz file.jz one two` | Runs it with arguments. Everything after the script belongs to it |
| `jazz --ast file.jz` | Prints the syntax tree as JSON |
| `jazz --bytecode file.jz` | Prints the compiled instructions |

## Add it to your game

**1. Link the library** in your `CMakeLists.txt`:

```cmake
add_subdirectory(jazz)
target_link_libraries(game PRIVATE jz)
```

**2. Give scripts a function to call.** This is C++20, and there is a
[C API](docs/embedding.md#c) too:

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

**3. Ship `json.jz`, `process.jz` and `syntax.jz`** if your scripts import them. Copy them from
[lib](lib) to the working directory of your game, or
[load them](docs/embedding.md#imports) from anywhere else. Add `files.jz` only if
[scripts may use the disk](docs/embedding.md#files).

**4. Read the [embedding guide](docs/embedding.md)** to share your own structs,
enums and objects with scripts.

## Work on Jazz

**Run the tests:**

```sh
ctest --test-dir build -C Debug
```

**Check the speed** by comparing release builds from before and after your change:

```sh
python3 bench/compare.py old/jazz new/jazz
```
