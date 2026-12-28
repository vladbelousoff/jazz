# Jazz

Jazz is a functional embedded scripting language. Its core design principles are:

- Simple, familiar syntax wherever possible
- Immutable values with copy-on-write optimization
- No object-oriented programming
- Strictly typed
- One obvious way to accomplish each task
- Designed primarily for efficient gameplay programming
- Everything is written in pure C with a single third-party dependency:
  [yyjson](https://github.com/ibireme/yyjson)

## Running

```sh
cmake -S . -B build
cmake --build build
ctest --test-dir build -C Debug
```

- `jazz file.jz` checks the types, compiles the program and runs it
- `jazz --bytecode file.jz` prints the instructions of the register machine
- `jazz --ast file.jz` prints the syntax tree as JSON

`println` prints any value. `toString` returns the same text, and `toJson` turns
any value into JSON:

```
println("hp: " + player.hp.toString());
println(player.toJson(JsonIndent.TwoSpaces)); // Compact without an argument
```

## Text

Scripts are UTF-8, with or without a byte order mark. Strings can contain any
characters, and names can use the letters of any language:

```
let имя = "Мир";
println("Привет, " + имя + " 🎮");
```

## Modules

`import game.math` loads `game/math.jz`. Paths start in the directory where the
script is executed, also for imports inside of modules:

```
import game.math

println(Vec2 { x: 3.0, y: 4.0 }.lengthSquared());
```

- All files share one namespace, so everything a module declares can be used
  directly, and two files can't declare the same name.
- Each file is loaded once. Its statements run before those of the file that
  imports it, wherever the `import` is.
- Modules can import each other.

## Embedding

The whole interface is in [jz.h](include/jz.h), and works from both C and C++.
Add the project to your CMake build and link the `jz` library:

```cmake
add_subdirectory(jazz)
target_link_libraries(game PRIVATE jz)
```

A script declares what it needs with `external`, and the host registers a C
function for each of those names before running it:

```c
#include "jz.h"

#include <stdio.h>

static bool
play_sound(jz_vm* vm, const jz_value* args, size_t arg_count,
           jz_value* result, void* user)
{
  const char* name;
  if (arg_count != 1 || !jz_get_string(args[0], &name, NULL)) {
    jz_vm_error(vm, "A sound name is needed");
    return false;
  }

  printf("Playing %s\n", name);
  return true;
}

static bool
run_script(void)
{
  jz_vm* vm = jz_vm_new();
  if (!vm) {
    return false;
  }

  bool ok = jz_vm_register(vm, "playSound", play_sound, NULL)
         && jz_vm_exec(vm, "external playSound(name: string);\n"
                           "playSound(\"jump\");\n");
  jz_vm_free(vm);
  return ok;
}

int
main(void)
{
  if (!jz_init()) {
    return 1;
  }

  bool ok = run_script();
  jz_shutdown();
  return !ok;
}
```

See [docs/embedding.md](docs/embedding.md) for every function, the ownership rules
and C++.
