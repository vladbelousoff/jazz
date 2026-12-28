# Jazz

A small embedded scripting language for gameplay code:

- Functional, without object-oriented programming
- Strictly typed, with generics and familiar syntax
- Immutable values with copy-on-write
- Pure C, with [yyjson](https://github.com/ibireme/yyjson) as the only dependency

```
import game.math // Loads game/math.jz from the working directory

struct Player { name: string, hp: int = 100 }

let player = Player { name: "Мир 🎮" };
println(player.name + ": " + player.hp.toString());
println(player.toJson());
```

See the [examples](examples/README.md) to learn the language.

## Running

```sh
cmake -S . -B build
cmake --build build
ctest --test-dir build -C Debug
```

Then run `jazz file.jz`. Add `--ast` or `--bytecode` to print the syntax tree or
the instructions instead.

To see what a change does to the speed, compare two release builds:

```sh
python3 bench/compare.py old/jazz new/jazz
```

## Embedding

```cmake
add_subdirectory(jazz)
target_link_libraries(game PRIVATE jz)
```

Use [jz.h](include/jz.h) from C and C++, or [jz.hpp](include/jz.hpp) from C++20:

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

  return !vm.exec("external playSound(name: string);\n"
                  "playSound(\"jump\");\n");
}
```

See [docs/embedding.md](docs/embedding.md) for the full reference.
