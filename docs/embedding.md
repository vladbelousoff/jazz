# Embedding Jazz

A script **declares** what it needs from your game with `external`. Your game
**implements** it under the same name, then runs the script.

**Pick your API:**

- **[C++20](#c20)** converts types for you. Use this one if you can.
- **[C](#c)** works everywhere, but you convert values and count references.

**Or jump to what you need:**

| I want to... | C++20 | C |
| --- | --- | --- |
| Run my first script | [Quick start](#quick-start) | [Quick start](#quick-start-1) |
| Load scripts from an archive | [Imports](#imports) | [Imports](#imports) |
| Decide which files scripts can use | [Files](#files) | [Files](#files) |
| Stop a script with an error | [Errors](#errors) | [External functions](#external-functions) |
| Share a struct | [Structs](#structs) | [Values](#values) |
| Share an enum | [Enums](#enums) | [Values](#values) |
| Give scripts a game object | [Handles](#handles) | [Handles](#handles-1) |
| Support any type | [Any type](#any-type) | [Generic functions](#generic-functions) |
| Compare names, like enum members | [Names are ids](#names-are-ids) | [Names are ids](#names-are-ids) |
| Avoid leaks and crashes | [Rules](#rules-for-both-apis) | [Ownership](#ownership) |

## Rules for both APIs

A **machine** (`jz::vm` or `jz_vm`) runs your scripts.

- **Reuse machines.** Each one reserves over 9 MB.
- **Use one machine per thread.** Threads can't share values either.
- **Functions stay, variables don't.** A machine keeps your functions between
  scripts, and still works after a script fails.
- **Don't nest.** While a machine runs a script, it can't start another one or
  register functions.
- **Let go of values in time.** Structs, handles, enums, functions, and anything
  that contains them must be released **before the script ends**.
- **Pass source code, not a path.** It has to be UTF-8. Errors go to `stderr`.
- **Packages are part of the name.** In a file with `package game;`, the function
  `save` is `"game.save"` for your game, and the struct `Player` is
  `"game.Player"`. Give structs and enums that your game uses a unique name, also
  private ones.

You can replace `print` and `println` with your own functions, for example to write
to the console of your game. The other builtins always stay the same.

### Names are ids

Types, fields and enum members are **compared as numbers, not as text**. An id is a
64-bit hash of the name, so it never expires, and you can keep it in a variable.

| | C++20 | C |
| --- | --- | --- |
| Get an id | `jz::id("Hit")`, or just `"Hit"` where one is expected | `jz_id_of("Hit")` |
| Compare | `id == "Hit"`, or a `switch` | `id == jz_id_of("Hit")` |
| Get the text back | `value.member_name()`<br>`vm.type_arg_name(index)` | `jz_get_member_name(value, &name)`<br>`jz_type_arg_name(vm, index)` |

In C++, the compiler can compute ids of constants, so they cost nothing at runtime.

## Imports

`import game.math;` asks for `game/math.jz`. By default, Jazz reads these files
**from the working directory**. So copy [json.jz](../lib/json.jz),
[process.jz](../lib/process.jz) and [syntax.jz](../lib/syntax.jz) there if your scripts
use them.

**To load them from somewhere else**, like the archive of your game, set a loader:

```cpp
vm.set_loader([&](std::string_view path) -> std::optional<std::string> {
  return archive.read(path); // std::nullopt when there is no such file
});
```

```c
static bool
load(jz_source* source, const char* path, void* user)
{
  char file[256];
  snprintf(file, sizeof(file), "scripts/%s", path);
  return jz_source_read(source, file); // Or jz_source_set with a text
}

jz_vm_set_loader(vm, load, NULL);
```

A loader gets **every** import, also `json.jz`. Each script imports a
file only once.

**Scripts choose the path themselves** in `syntax.parseFile` and
`syntax.tokenizeFile`, which use the loader too. If you don't trust your scripts, check
the path in your loader, or don't ship `syntax.jz`.

### Files

[files.jz](../lib/files.jz) lets scripts **use any file and directory** that your
game can. It works on the disk, and **doesn't use the loader**.

- **If you don't trust your scripts,** don't ship it. When your loader also reads mods,
  make it refuse `files.jz`, because a mod could bring its own copy.
- **To limit it,** replace **all** of its functions, for example `"files.read"`, with
  your own that check the path.

### Arguments and errors

With [process.jz](../lib/process.jz), scripts can print to `stderr`. Its `args` is **empty
in a game**, unless you replace `"process.args"` with your own function. You can replace
`"process.eprint"` and `"process.eprintln"` the same way, for example to write to a log.

## C++20

Include [jz.hpp](../include/jz.hpp). It is a single header, and needs neither
exceptions nor RTTI.

### Quick start

```cpp
#include "jz.hpp"

#include <cstdint>

int
main()
{
  jz::library library; // Create it first, so that it is destroyed last
  jz::vm vm;
  if (!library || !vm) {
    return 1;
  }

  int32_t score = 0;
  vm.bind("addScore", [&score](int32_t points) { return score += points; });

  return !vm.exec(R"(
    external addScore(points: int) -> int;
    println(addScore(10)); // 10
  )");
}
```

`vm.bind` takes lambdas, function pointers, and members of [handles](#handles).

- Whatever a lambda **captures by reference** must live as long as scripts can
  call it.
- Take parameters **by value or `const&`**. They can't be `auto`.

### Errors

Return a `jz::result<T>` to be able to fail. A `jz::error` **stops the script**
and prints your message:

```cpp
vm.bind("spend", [&score](int32_t points) -> jz::result<int32_t> {
  if (points > score) {
    return jz::error("Not enough points");
  }
  return score -= points;
});
```

Use `jz::result<void>` when there is nothing to return. **Don't let exceptions
escape**, because they end the process.

### Types

| Jazz | C++ |
| --- | --- |
| `bool` | `bool` |
| `int` | Any integer type. A number that doesn't fit is an error |
| `float` | `float`, or `double` with the precision of a `float` |
| `string` | `std::string` or `std::string_view`, and `const char*` for results |
| `?T` | `std::optional<T>` |
| `[T]` | `std::vector<T>` |
| `struct` | Your type, with [`jz::as_struct`](#structs) |
| `enum` | A C++ `enum` or a `std::variant`, with [`jz::as_enum`](#enums) |
| `external struct` | Your type, with [`jz::as_handle`](#handles) |
| Anything | [`jz::value`](#any-type) |

A `std::string_view` parameter is only valid **until your function returns**. To
support another type, specialize `jz::converter<T>`.

### Structs

Structs are **copied** between the game and the script. List the fields once:

```cpp
struct vec2 { float x; float y; };

template <>
inline constexpr auto jz::type_of<vec2> =
  jz::as_struct("Vec2", jz::field("x", &vec2::x), jz::field("y", &vec2::y));
```

Now functions can take and return it. A method is named `Struct.method`, and gets
`self` first:

```cpp
vm.bind("Vec2.scaled", [](vec2 self, float factor) {
  return vec2{self.x * factor, self.y * factor};
});
```

```
struct Vec2 { x: float, y: float }
struct Vec2 impl { external scaled(factor: float) -> Vec2; }
```

To return a struct, **list all of its fields**. The defaults in the script don't
apply.

### Enums

When **no member has values**, use a C++ `enum`:

```cpp
enum class state { idle, running };

template <>
inline constexpr auto jz::type_of<state> = jz::as_enum(
  "State", jz::member("Idle", state::idle),
  jz::member("Running", state::running));
```

**Otherwise**, use a `std::variant` with one type for each member:

```cpp
struct hit { int32_t amount; };
struct died {};
using event = std::variant<hit, died>;

template <>
inline constexpr auto jz::type_of<event> = jz::as_enum(
  "Event", jz::member<hit>("Hit", jz::field("amount", &hit::amount)),
  jz::member<died>("Died"));
```

**List every member.** Reading one that isn't listed fails.

### Handles

A handle lets a script hold an object of your game **without copying it**. The
script can only use it through your functions:

```cpp
struct texture { std::string path; int32_t width; };

template <>
inline constexpr auto jz::type_of<texture> = jz::as_handle("Texture");
```

```cpp
vm.bind("loadTexture", [](std::string path) {
  return std::make_unique<texture>(texture{std::move(path), 64});
});
vm.bind("Texture.width", &texture::width);
```

```
external struct Texture;
struct Texture impl { external width() -> int; }
external loadTexture(path: string) -> Texture;
```

What you return decides **who owns the object**:

| Type | Meaning |
| --- | --- |
| Return `std::unique_ptr<T>` | The script owns it, and deletes it after the last use |
| Return `T*` | Your game owns it, and must keep it alive |
| Take `T&` | Uses the object |
| Take `T*` | Uses a `?T`, so it can be `nullptr` |

**Give every handle type its own name.** Only the name is checked before the
pointer is cast.

### Any type

`jz::value` holds a value of **any type**. Use it where a generic function has a
`T`, and ask for the type with `vm.type_arg` or `vm.type_arg_name`:

```cpp
vm.bind("log", [&vm](const jz::value& value) {
  if (auto number = value.as<int32_t>()) {
    std::printf("%d\n", static_cast<int>(*number));
  } else {
    std::printf("A %s\n", std::string(*vm.type_arg_name(0)).c_str());
  }
});
```

```
external log<T>(value: T);
```

| Function | What you get |
| --- | --- |
| `value.is_null()` | Whether it is `null` |
| `value.as<T>()` | The value as a C++ type |
| `value.field<T>(name)` | A field of a struct, or a value of an enum member |
| `value.member(enum_name)` | The [id](#names-are-ids) of the member, if the value belongs to that enum |
| `value.member_name()` | The name of the member as text, for any enum |
| `value.size()` | The length of an array |
| `value.item<T>(index)` | An item of an array |

All but `is_null` return a `std::optional`, which is **empty when the type is
different**. References are counted for you, but you still have to
[let go of values in time](#rules-for-both-apis).

A member works in a `switch`:

```cpp
if (auto member = value.member("Event")) {
  switch (*member) {
    case jz::id("Hit"): score += *value.field<int32_t>("amount"); break;
    case jz::id("Died"): score = 0; break;
  }
}
```

### Mixing in the C API

| Function | What it does |
| --- | --- |
| `vm.get()`, `value.get()` | Borrows the C type |
| `jz::value::adopt(raw)` | Takes over your reference |
| `jz::value::retain(raw)` | Adds a reference |
| `value.release()` | Gives the reference to you |

## C

Include [jz.h](../include/jz.h). It works in **C++ before C++20** too. There,
lambdas without captures can be callbacks, but exceptions must not leave them.

### Quick start

```c
#include "jz.h"

static bool
add_score(jz_vm* vm, const jz_value* args, size_t arg_count,
          jz_value* result, void* user)
{
  int32_t points;
  if (arg_count != 1 || !jz_get_int(args[0], &points) || points < 0) {
    jz_vm_error(vm, "The points can't be negative");
    return false; // Stops the script
  }

  int32_t* score = user;
  *score += points;
  *result = jz_int(*score);
  return true;
}

int
main(void)
{
  if (!jz_init()) {
    return 1;
  }

  int32_t score = 0;
  jz_vm* vm = jz_vm_new();
  bool ok = vm
         && jz_vm_register(vm, "addScore", add_score, &score)
         && jz_vm_exec(vm, "external addScore(points: int) -> int;\n"
                           "println(addScore(10)); // 10\n");
  jz_vm_free(vm);
  jz_shutdown();
  return !ok;
}
```

**Every function that returns `bool` returns `false` on failure**, and only writes
to `out` when it succeeds.

### Library and machines

| Function | What it does |
| --- | --- |
| `jz_init()` | Starts the library. **Call it first** |
| `jz_shutdown()` | Stops it. **Call it last**, with everything freed. Debug builds report leaks |
| `jz_vm_new()` | Creates a machine, or returns `NULL` when out of memory |
| `jz_vm_free(vm)` | Frees a machine. `NULL` is fine |
| `jz_vm_register(vm, name, fn, user)` | Implements an `external` function, or replaces it |
| `jz_vm_exec(vm, input)` | Checks, compiles and runs a script |
| `jz_vm_dump_bytecode(vm, input)` | Prints the compiled instructions |
| `jz_vm_set_loader(vm, loader, user)` | Changes how [imports](#imports) are found. `NULL` goes back to the default |
| `jz_source_set(source, text, length)` | Gives the text to Jazz, which copies it |
| `jz_source_read(source, path)` | Reads the text from a file |
| `jz_vm_error(vm, fmt, ...)` | Explains why your function fails |
| `jz_type_arg(vm, index)`<br>`jz_type_arg_name(vm, index)` | Tells what a [type parameter](#generic-functions) is |
| `jz_id_of(name)`<br>`jz_id_of_text(text, length)` | Returns the [id](#names-are-ids) of a name |

Two functions need no machine, which is handy for tools:

| Function | What it does |
| --- | --- |
| `jz_exec(input)` | Runs a script on a temporary machine |
| `jz_dump_ast(input)` | Prints the syntax tree as JSON, without checking types or loading imports |

### External functions

- **`args`** has the arguments in the order of the declaration. You only borrow
  them.
- **`result`** starts as `null`, and must match the declared type. If you fail, the
  machine releases it.
- **`user`** is the pointer you registered. It must stay valid as long as scripts
  can call the function.
- **Methods** are registered as `"Struct.method"`, and get `self` first.
- **Return `false`** to stop the script. Calling a function that isn't registered
  stops it too.

### Generic functions

Register a function like `external get<T>(entity: int) -> ?T;` **once for all
types**. Inside it, `jz_type_arg(vm, 0)` returns the [id](#names-are-ids) of what `T`
is in this call, or zero if there is no such parameter:

```c
if (jz_type_arg(vm, 0) == jz_id_of("Health")) {
```

`jz_type_arg_name(vm, 0)` returns the text, spelled like in the script, or `NULL`.
**Copy it** if you want to keep it.

### Values

Every `name`, `member` and `field` here is an [id](#names-are-ids), like
`jz_id_of("Player")`.

| Jazz | Create | Read |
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

- **Nothing is converted.** Reading fails when the type is different, so
  `jz_get_float` fails for an `int`.
- **Set every field** of a new struct, and every value of an enum member. Defaults
  don't apply.
- **Strings** are UTF-8, with the length in bytes. The text you read ends with a
  null character, so you can pass `NULL` for the length.
- **The text** from `jz_get_member_name` is valid until the script ends.
- **Dictionaries and functions** can't be read. You can only retain, store and
  return them.

### Handles

A handle lets a script hold a pointer to an object of your game:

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
  if (!jz_new_handle(vm, jz_id_of("Texture"), image, free, result)) {
    free(image); // The script didn't take it
    return false;
  }
  return true;
}

static bool
texture_width(jz_vm* vm, const jz_value* args, size_t arg_count,
              jz_value* result, void* user)
{
  void* image;
  if (arg_count != 1
      || !jz_get_handle(args[0], jz_id_of("Texture"), &image)) {
    return false;
  }

  *result = jz_int(((texture*)image)->width);
  return true;
}
```

Register them as `"loadTexture"` and `"Texture.width"`:

```
external struct Texture;
struct Texture impl { external width() -> int; }
external loadTexture() -> Texture;
```

The release function, here `free`, runs **once**, when nothing uses the handle
anymore. Pass `NULL` if your game keeps the object. It **doesn't run** when
`jz_new_handle` fails.

### Ownership

Values are **reference-counted**. `jz_retain(value)` adds a reference and returns
the value, and `jz_release(value)` drops one. Both do nothing for simple values.

| Value | Who owns it | What to do |
| --- | --- | --- |
| Created with `jz_new_...` | **You** | Release it, store it or return it |
| Passed to `jz_array_push` or `jz_set_field` | **The array, struct or enum** | Nothing, even when the call fails |
| From `args` or `jz_get_...` | **Someone else** | Retain it before you store or return it |

Changing an array, struct or enum that has other references **copies it first**, so
nobody else sees the change.
