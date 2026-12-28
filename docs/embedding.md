# Embedding Jazz

- [C](#c): every function of [jz.h](../include/jz.h)
- [C++20](#c20): the wrapper [jz.hpp](../include/jz.hpp)

## C

```c
#include "jz.h"

#include <stdlib.h>

typedef struct
{
  int32_t width;
} texture;

static bool
load_texture(jz_vm* vm, const jz_value* args, size_t arg_count,
             jz_value* result, void* user)
{
  int32_t width;
  if (arg_count != 1 || !jz_get_int(args[0], &width) || width <= 0) {
    jz_vm_error(vm, "A positive width is needed");
    return false; // Stops the script
  }

  texture* image = malloc(sizeof(*image));
  if (!image) {
    return false;
  }

  image->width = width;
  if (!jz_new_handle(vm, "Texture", image, free, result)) {
    free(image);
    return false;
  }

  ++*(int*)user;
  return true;
}

static bool
texture_size(jz_vm* vm, const jz_value* args, size_t arg_count,
             jz_value* result, void* user)
{
  void* image;
  if (arg_count != 1 || !jz_get_handle(args[0], "Texture", &image)) {
    return false;
  }

  jz_value width = jz_int(((texture*)image)->width);
  return jz_new_struct(vm, "Size", result)
      && jz_set_field(result, "width", width)
      && jz_set_field(result, "height", width);
}

int
main(void)
{
  if (!jz_init()) {
    return 1;
  }

  int loaded = 0;
  jz_vm* vm = jz_vm_new();
  bool ok = vm
         && jz_vm_register(vm, "loadTexture", load_texture, &loaded)
         && jz_vm_register(vm, "Texture.size", texture_size, NULL)
         && jz_vm_exec(vm, "external struct Texture;\n"
                           "struct Size { width: int, height: int }\n"
                           "struct Texture impl { external size() -> Size; }\n"
                           "external loadTexture(width: int) -> Texture;\n"
                           "println(loadTexture(64).size().width); // 64\n");
  jz_vm_free(vm);
  jz_shutdown();
  return !ok;
}
```

Functions that return `bool` return `false` on failure, and only write to `out`
when they succeed.

### Library and machines

| Function | Description |
| --- | --- |
| `jz_init()` | Call it first |
| `jz_shutdown()` | Call it last, with everything freed. Debug builds report leaks |
| `jz_vm_new()` | Creates a machine, or returns `NULL` when out of memory |
| `jz_vm_free(vm)` | Frees a machine, `NULL` is fine |
| `jz_vm_register(vm, name, fn, user)` | Implements an `external` function, or replaces it |
| `jz_vm_exec(vm, input)` | Checks, compiles and runs a script |
| `jz_vm_error(vm, fmt, ...)` | Explains why an external function fails |
| `jz_exec(input)` | Runs a script on a temporary machine |
| `jz_dump_ast(input)` | Prints the syntax tree as JSON, without checking types or loading imports |
| `jz_dump_bytecode(input)` | Prints the instructions |

- `input` is null-terminated UTF-8 source code, not a path. Errors go to `stderr`.
- Imports are relative to the working directory of the process.
- A machine keeps its functions between scripts, but no variables. It still works
  after a script fails.
- Reuse machines, because each reserves over 9 MB.
- Every thread needs its own machine, and can't share values with others.
- `jz_vm_register` and `jz_vm_exec` fail while the machine runs a script.
- The host can replace `print` and `println` too, but scripts can't.

### External functions

- `args` are borrowed, and in the order of the declaration. A method is
  registered as `"Struct.method"`, and gets `self` first.
- `result` starts as null, and must match the declared type. The machine releases
  it when the function fails.
- `user` must stay valid as long as scripts can call the function.
- Calling a function that isn't registered stops the script.
- A generic function like `external get<T>(entity: int) -> ?T;` is registered once
  for all types. `jz_type_arg(vm, 0)` returns what `T` is in this call, spelled like
  in the script, or `NULL` if there is no such parameter. Copy it to keep it.

### Values

| Jazz type | Create | Read |
| --- | --- | --- |
| `null` | `jz_null()` | `jz_is_null(value)` |
| `bool` | `jz_bool(value)` | `jz_get_bool(value, &out)` |
| `int` | `jz_int(value)` | `jz_get_int(value, &out)` |
| `float` | `jz_float(value)` | `jz_get_float(value, &out)` |
| `string` | `jz_new_string(text, length, &out)` | `jz_get_string(value, &text, &length)` |
| `[T]` | `jz_new_array(&out)`<br>`jz_array_push(&array, value)` | `jz_get_length(array, &out)`<br>`jz_get_item(array, index, &out)` |
| `struct` | `jz_new_struct(vm, name, &out)`<br>`jz_set_field(&target, field, value)` | `jz_get_field(value, field, &out)` |
| `enum` | `jz_new_enum(vm, name, member, &out)`<br>`jz_set_field(&target, value_name, value)` | `jz_get_enum(value, name, &member)`<br>`jz_get_field(value, value_name, &out)` |
| `external struct` | `jz_new_handle(vm, name, pointer, release, &out)` | `jz_get_handle(value, name, &out)` |

- Reading fails when the value has another type. Nothing is converted, so
  `jz_get_float` fails for an `int`.
- Strings are UTF-8, with the length in bytes. The text that is read ends with a
  null character, and its length can be `NULL`.
- Set every field of a new struct, because defaults don't apply. The same goes for
  the values of a member of an enum.
- The `member` that `jz_get_enum` finds is valid until the script ends.
- `release` runs once, when nothing uses the handle anymore, and can be `NULL`.
  It doesn't run when `jz_new_handle` fails.
- Dictionaries and functions can only be retained, stored and returned.

### Ownership

Values are reference-counted. `jz_retain(value)` adds a reference and returns the
value, and `jz_release(value)` drops one. Both do nothing for simple values.

- You own what the `jz_new` functions create. Release it, store it or return it.
- `jz_array_push` and `jz_set_field` take the value over, even when they fail.
- Arguments and what the `jz_get` functions return are borrowed. Retain them
  before you store or return them.
- Changing an array or a struct with other references copies it first.
- Release structs, handles, enums, functions, and anything that contains them
  before `jz_vm_exec` returns. They refer to the program.

### C++ before C++20

`jz.h` works as it is, and lambdas without captures can be callbacks. Don't let
exceptions leave them, because they can't pass through C code.

## C++20

[jz.hpp](../include/jz.hpp) is a single header that needs neither exceptions nor
RTTI:

```cpp
#include "jz.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <utility>

struct vec2
{
  float x;
  float y;
};

struct texture
{
  std::string path;
  int32_t width;
};

template <>
inline constexpr auto jz::type_of<vec2> =
  jz::as_struct("Vec2", jz::field("x", &vec2::x), jz::field("y", &vec2::y));

template <>
inline constexpr auto jz::type_of<texture> = jz::as_handle("Texture");

int
main()
{
  jz::library library; // Create it first, so that it is destroyed last
  jz::vm vm;
  if (!library || !vm) {
    return 1;
  }

  int32_t score = 0;
  vm.bind("addScore", [&score](int32_t points) -> jz::result<int32_t> {
    if (points < 0) {
      return jz::error("Can't add " + std::to_string(points) + " points");
    }
    return score += points;
  });
  vm.bind("Vec2.scaled", [](vec2 self, float factor) {
    return vec2{self.x * factor, self.y * factor};
  });
  vm.bind("loadTexture", [](std::string path) {
    return std::make_unique<texture>(texture{std::move(path), 64});
  });
  vm.bind("Texture.width", &texture::width);

  return !vm.exec(R"(
    struct Vec2 { x: float, y: float }
    struct Vec2 impl { external scaled(factor: float) -> Vec2; }
    external struct Texture;
    struct Texture impl { external width() -> int; }
    external addScore(points: int) -> int;
    external loadTexture(path: string) -> Texture;

    println(addScore(10)); // 10
    println(Vec2 { x: 1.0, y: 2.0 }.scaled(2.0).y); // 4.0
    println(loadTexture("hero.png").width()); // 64
  )");
}
```

### Functions

`vm.bind` takes function pointers, lambdas, and members of handle types.

- What a lambda captures by reference must stay valid as long as scripts can call
  it.
- To fail, return a `jz::error` as a `jz::result<T>` or `jz::result<void>`.
- Parameters are values or `const` references, and can't be `auto`.
- Take or return a `jz::value` where a generic function has a `T`, and read the
  type with `vm.type_arg(0)`.
- An exception that leaves a function ends the process.

### Types

| Jazz type | C++ type |
| --- | --- |
| `bool` | `bool` |
| `int` | Any integer. Numbers that don't fit are errors |
| `float` | `float`, or `double` with the precision of a `float` |
| `string` | `std::string`, `std::string_view`, and `const char*` for results |
| `?T` | `std::optional<T>` |
| `[T]` | `std::vector<T>` |
| `struct` | A type with `jz::as_struct`, which copies the fields |
| `enum` | A C++ `enum` or a `std::variant` with `jz::as_enum` |
| `external struct` | A type with `jz::as_handle` |
| Anything | `jz::value` |

- A `std::string_view` parameter is valid until the function returns.
- To return a struct, list all of its fields.
- Use a C++ `enum` when no member has values, and a `std::variant` with a type for
  each member otherwise:

  ```cpp
  struct hit { int32_t amount; };
  struct died {};
  using event = std::variant<hit, died>;

  template <>
  inline constexpr auto jz::type_of<state> = jz::as_enum(
    "State", jz::member("Idle", state::idle),
    jz::member("Running", state::running));

  template <>
  inline constexpr auto jz::type_of<event> = jz::as_enum(
    "Event", jz::member<hit>("Hit", jz::field("amount", &hit::amount)),
    jz::member<died>("Died"));
  ```

- A member that `jz::as_enum` doesn't list can't be read.
- Return a `std::unique_ptr<T>` to give a handle to the script, or a `T*` to keep
  it. Take a `T&`, or a `T*` for a `?T`.
- Give every handle type its own name, because only the name is checked before
  the pointer is cast.
- Specialize `jz::converter<T>` for other types.

### jz::value

It counts references itself, but the last rule of [ownership](#ownership) still
applies. All but `is_null` return a `std::optional`, which is empty when the type
is different:

| Function | Description |
| --- | --- |
| `value.is_null()` | Checks for `null` |
| `value.as<T>()` | Converts the value |
| `value.member(name)` | Reads the member of the enum with that name |
| `value.field<T>(name)` | Converts a field of a struct, or a value of a member |
| `value.size()` | Reads the length of an array |
| `value.item<T>(index)` | Converts an item of an array |

To use `jz.h` as well, `vm.get()` and `value.get()` return the C types.
`jz::value::adopt` takes a `jz_value` over, `jz::value::retain` adds a reference,
and `value.release()` gives it away.
