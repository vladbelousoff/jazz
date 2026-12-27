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

`println` prints any value and ends the line, `print` doesn't end it. Every
value has a `toString` method that returns the same text. Arrays, dictionaries
and structs become compact JSON. The `toJson` method turns any value into JSON,
and can indent it:

```
println("hp: " + player.hp.toString());
println(player.toJson());
println(player.toJson(JsonIndent.TwoSpaces)); // Or FourSpaces
```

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

static int
game_main(int argc, char** argv)
{
  jz_vm* vm = jz_vm_new();
  if (!vm) {
    return 1;
  }

  bool ok = jz_vm_register(vm, "playSound", play_sound, NULL)
         && jz_vm_exec(vm, "external playSound(name: string);\n"
                           "playSound(\"jump\");\n");
  jz_vm_free(vm);
  return !ok;
}

int
main(int argc, char** argv)
{
  return jz_main(argc, argv, game_main);
}
```

The sections below explain every function. Functions that return `bool` return
`false` on failure, and only write to `out` when they succeed.

### Starting up

| Function | Description |
| --- | --- |
| `jz_main(argc, argv, main_fn)` | Sets up the library, calls `main_fn(argc, argv)` and returns its result, or 1 when the setup fails |

Call `jz_main` once, and use all other functions only while `main_fn` runs. In
debug builds it reports leaked memory at the end.

### Running a script without a host

| Function | Description |
| --- | --- |
| `jz_exec(input)` | Checks, compiles and runs a script on a temporary machine |
| `jz_dump_ast(input)` | Prints the syntax tree as JSON, without checking the types |
| `jz_dump_bytecode(input)` | Checks and compiles a script, then prints its instructions |

`input` is the null-terminated source code, not a path. Errors go to `stderr`,
everything else to `stdout`.

```c
static bool
run_simple(void)
{
  const char* script = "println(1 + 2);";
  return jz_dump_ast(script)
      && jz_dump_bytecode(script)
      && jz_exec(script); // Prints 3
}
```

### Machines

| Function | Description |
| --- | --- |
| `jz_vm_new()` | Creates a machine, or returns `NULL` when out of memory |
| `jz_vm_free(vm)` | Frees a machine, `NULL` is fine |
| `jz_vm_register(vm, name, fn, user)` | Sets the implementation of an external function |
| `jz_vm_exec(vm, input)` | Checks, compiles and runs a script |
| `jz_vm_error(vm, fmt, ...)` | Sets the error message of a failing external function, with the format of `printf` |

- A machine can run many scripts, one after another. It keeps the registered
  functions, but no variables. It still works after a script fails.
- Each machine reserves over 16 MB for its stack, so reuse them.
- Every thread needs its own machine, and can't share values with others.
- While a script runs, `jz_vm_register` and `jz_vm_exec` fail on its machine.
- Registering a name again replaces the function. This also works for the
  built-in `print` and `println`, for example to send them to a game console.
- The name is copied. `user` is passed to every call as it is, and must stay
  valid as long as scripts can call the function.
- A missing function is an error only when a script calls it.

### External functions

```c
typedef bool (*jz_external_fn)(jz_vm* vm, const jz_value* args,
                               size_t arg_count, jz_value* result, void* user);
```

- `args` are in the order of the declaration, even if the script names them. For
  a method the first one is `self`. They are borrowed, so don't release them.
- `result` starts as null. Leave it alone when the function returns nothing,
  otherwise set a value of the declared type.
- Return `false` to stop the script. The machine releases `result` in that case
  too, and `jz_vm_exec` reports the line and the message of `jz_vm_error`.

`user` gives the function access to the state of the host:

```c
typedef struct
{
  int32_t score;
} game;

static bool
add_score(jz_vm* vm, const jz_value* args, size_t arg_count,
          jz_value* result, void* user)
{
  game* state = user;
  int32_t points;
  if (arg_count != 1 || !jz_get_int(args[0], &points)) {
    return false;
  }

  if (points < 0) {
    jz_vm_error(vm, "Can't add %d points", (int)points);
    return false;
  }

  state->score += points;
  *result = jz_int(state->score);
  return true;
}

static bool
run_score(jz_vm* vm, game* state)
{
  return jz_vm_register(vm, "addScore", add_score, state)
      && jz_vm_exec(vm, "external addScore(points: int) -> int;\n"
                        "println(addScore(10));\n");
}
```

### Simple values

`jz_value` holds any value of a script. Its members are an implementation
detail, so use these functions instead:

| Jazz type | Create | Read |
| --- | --- | --- |
| `null` | `jz_null()` | `jz_is_null(value)` |
| `bool` | `jz_bool(value)` | `jz_get_bool(value, &out)` |
| `int` | `jz_int(value)` | `jz_get_int(value, &out)` |
| `float` | `jz_float(value)` | `jz_get_float(value, &out)` |
| `string` | `jz_new_string(text, length, &out)` | `jz_get_string(value, &text, &length)` |

The `jz_get` functions return `false` when the value has another type. Nothing
is converted, so `jz_get_float` fails for an `int`. This is also how to find out
the type of an `any` parameter, or whether an optional one is null:

```c
static bool
describe(jz_vm* vm, const jz_value* args, size_t arg_count,
         jz_value* result, void* user)
{
  bool flag;
  int32_t integer;
  float number;
  const char* text;
  size_t length;
  char buffer[64];

  if (arg_count != 1) {
    return false;
  }

  if (jz_is_null(args[0])) {
    snprintf(buffer, sizeof(buffer), "nothing");
  } else if (jz_get_bool(args[0], &flag)) {
    snprintf(buffer, sizeof(buffer), "bool %d", flag);
  } else if (jz_get_int(args[0], &integer)) {
    snprintf(buffer, sizeof(buffer), "int %d", (int)integer);
  } else if (jz_get_float(args[0], &number)) {
    snprintf(buffer, sizeof(buffer), "float %.2f", number);
  } else if (jz_get_string(args[0], &text, &length)) {
    snprintf(buffer, sizeof(buffer), "string of %zu bytes", length);
  } else {
    snprintf(buffer, sizeof(buffer), "something else");
  }

  return jz_new_string(buffer, strlen(buffer), result);
}
```

```
external describe(value: any) -> string;
println(describe(1.5)); // float 1.50
println(describe("hero")); // string of 4 bytes
```

`jz_new_string` copies `length` bytes. The text from `jz_get_string` ends with a
null character and is valid as long as the value. Pass `NULL` as the length when
you don't need it.

### Arrays

| Function | Description |
| --- | --- |
| `jz_new_array(&out)` | Creates an empty array |
| `jz_array_push(&array, value)` | Adds a value to the end, and takes it over |
| `jz_get_length(array, &out)` | Reads the number of items |
| `jz_get_item(array, index, &out)` | Borrows an item, or fails when the index is out of range |

```c
static bool
twice(jz_vm* vm, const jz_value* args, size_t arg_count,
      jz_value* result, void* user)
{
  size_t length;
  if (arg_count != 1 || !jz_get_length(args[0], &length)
      || !jz_new_array(result)) {
    return false;
  }

  for (size_t i = 0; i < length; ++i) {
    jz_value item;
    int32_t number;
    if (!jz_get_item(args[0], i, &item) || !jz_get_int(item, &number)
        || !jz_array_push(result, jz_int(number * 2))) {
      return false;
    }
  }

  return true;
}
```

```
external twice(items: [int]) -> [int];
println(twice([1, 2, 3])); // [2,4,6]
```

### Structs

| Function | Description |
| --- | --- |
| `jz_new_struct(vm, name, &out)` | Creates a struct that the running script declares, without any fields set |
| `jz_struct_set(&target, field, value)` | Sets a field, and takes the value over. Fails when the field doesn't exist or has another type |
| `jz_get_field(value, field, &out)` | Borrows a field |

The host must set every field, because the defaults of the script do not apply:

```c
static bool
spawn(jz_vm* vm, const jz_value* args, size_t arg_count,
      jz_value* result, void* user)
{
  jz_value position;
  if (arg_count != 1 || !jz_new_struct(vm, "Vec2", &position)) {
    return false;
  }

  if (!jz_struct_set(&position, "x", jz_float(1.0f))
      || !jz_struct_set(&position, "y", jz_float(2.0f))) {
    jz_release(position);
    return false;
  }

  if (!jz_new_struct(vm, "Enemy", result)) {
    jz_release(position);
    return false;
  }

  // The arguments are borrowed, so storing one needs jz_retain
  return jz_struct_set(result, "position", position)
      && jz_struct_set(result, "name", jz_retain(args[0]));
}

static bool
enemy_x(jz_vm* vm, const jz_value* args, size_t arg_count,
        jz_value* result, void* user)
{
  jz_value position;
  jz_value x;
  float number;
  if (arg_count != 1 || !jz_get_field(args[0], "position", &position)
      || !jz_get_field(position, "x", &x) || !jz_get_float(x, &number)) {
    return false;
  }

  *result = jz_float(number);
  return true;
}
```

Methods are registered with the name of their struct, here `"Enemy.x"`:

```
struct Vec2 { x: float, y: float }
struct Enemy { name: string, position: Vec2 }
struct Enemy impl {
  external x() -> float;
}

external spawn(name: string) -> Enemy;
println(spawn("Bat").x());
```

### Handles

An `external struct` wraps a pointer of the host. Scripts can store it and call
its methods, but can't look inside.

| Function | Description |
| --- | --- |
| `jz_new_handle(vm, name, pointer, release, &out)` | Wraps a pointer. `release` runs once, when nothing uses the handle anymore, and can be `NULL` |
| `jz_get_handle(value, name, &out)` | Reads the pointer, or fails when the handle belongs to another struct |

When `jz_new_handle` fails it doesn't call `release`, so the pointer still
belongs to the host.

```c
typedef struct
{
  int32_t width;
} texture;

static bool
load_texture(jz_vm* vm, const jz_value* args, size_t arg_count,
             jz_value* result, void* user)
{
  texture* image = malloc(sizeof(*image));
  if (!image) {
    return false;
  }

  image->width = 64;
  if (!jz_new_handle(vm, "Texture", image, free, result)) {
    free(image);
    return false;
  }

  return true;
}

static bool
texture_width(jz_vm* vm, const jz_value* args, size_t arg_count,
              jz_value* result, void* user)
{
  void* pointer;
  if (arg_count != 1 || !jz_get_handle(args[0], "Texture", &pointer)) {
    return false;
  }

  *result = jz_int(((texture*)pointer)->width);
  return true;
}

static bool
run_texture(jz_vm* vm)
{
  return jz_vm_register(vm, "loadTexture", load_texture, NULL)
      && jz_vm_register(vm, "Texture.width", texture_width, NULL)
      && jz_vm_exec(vm, "external struct Texture;\n"
                        "struct Texture impl {\n"
                        "  external width() -> int;\n"
                        "}\n"
                        "external loadTexture() -> Texture;\n"
                        "println(loadTexture().width());\n");
}
```

### Ownership

| Function | Description |
| --- | --- |
| `jz_retain(value)` | Returns the same value with one more reference |
| `jz_release(value)` | Drops a reference |

Values are reference-counted. For simple values both functions do nothing, so
the same rules work for every type:

- What a `jz_new` function creates belongs to you. Release it, store it in
  another value, or return it through `result`.
- `jz_array_push` and `jz_struct_set` take the value over, even when they fail.
  Don't release it afterwards.
- Arguments and what the `jz_get` functions return are borrowed. Retain them
  before you store or return them.
- Changing an array or a struct with other references copies it first, so scripts
  never see their values change.

```c
static bool
with_bonus(jz_vm* vm, const jz_value* args, size_t arg_count,
           jz_value* result, void* user)
{
  if (arg_count != 1) {
    return false;
  }

  *result = jz_retain(args[0]);
  return jz_array_push(result, jz_int(100)); // The argument stays the same
}
```

```
external withBonus(items: [int]) -> [int];
let items = [1, 2];
println(withBonus(items)); // [1,2,100]
println(items); // [1,2]
```

Structs, handles, enums and functions refer to the program that created them.
Release them before `jz_vm_exec` returns, and copy out what you need for later.
The same goes for arrays and dictionaries that contain them.

The host can't create or read dictionaries, enums and functions. It can only
retain them, to store them in another value or to return them.

### C++

Include `jz.h` as usual, it declares everything as `extern "C"`. Lambdas that
capture nothing work as callbacks, and `user` can carry the rest. Don't let
exceptions leave a callback, because they can't pass through the C code of the
library:

```cpp
#include "jz.h"

#include <exception>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

static bool
log_message(jz_vm* vm, const jz_value* args, size_t arg_count,
            jz_value*, void* user)
{
  const char* text;
  size_t length;
  if (arg_count != 1 || !jz_get_string(args[0], &text, &length)) {
    return false;
  }

  try {
    auto* messages = static_cast<std::vector<std::string>*>(user);
    messages->emplace_back(text, length);
    return true;
  } catch (const std::exception& error) {
    jz_vm_error(vm, "%s", error.what());
    return false;
  }
}

int
main(int argc, char** argv)
{
  return jz_main(argc, argv, [](int, char**) {
    std::unique_ptr<jz_vm, decltype(&jz_vm_free)> vm(jz_vm_new(), jz_vm_free);
    std::vector<std::string> messages;
    if (!vm || !jz_vm_register(vm.get(), "log", log_message, &messages)
        || !jz_vm_exec(vm.get(), "external log(text: string);\n"
                                 "log(\"Hello from C++\");\n")) {
      return 1;
    }

    for (const auto& message : messages) {
      std::cout << message << '\n';
    }
    return 0;
  });
}
```
