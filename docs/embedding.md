# Embedding Jazz

A script declares what it needs from your program with `external`. Your program implements it
under the same name, then runs the script. That's the whole idea.

**Use the [C++20 API](#the-c20-api) if you can**, because it converts types for you. The
[C API](#the-c-api) works everywhere, but you convert values and count references yourself.

| I want to | Go to |
| --- | --- |
| Call my functions from a script | [C++](#the-c20-api), [C](#the-c-api) |
| Stop a script with an error | [C++](#errors), [C](#external-functions) |
| Share structs and enums | [C++](#structs), [C](#values) |
| Let scripts hold my objects | [C++](#handles), [C](#handles-in-c) |
| Load scripts from an archive | [Imports](#imports) |
| Run scripts I don't trust | [Untrusted scripts](#untrusted-scripts) |

## Machines

Scripts run on a machine: `jz::vm` in C++, `jz_vm` in C.

- **Reuse it.** Each one reserves over 9 MB. Your functions stay registered between scripts,
  the script's variables don't. A machine still works after a script fails.
- **One per thread.** Threads can't share values either.
- **One script at a time.** While it runs, you can't start another or register functions.
- **Let go of values before the script ends**, if they are structs, handles, enums, functions,
  or contain one of these.

You pass the source code, not a path. It has to be UTF-8. Errors go to `stderr`.

## Names

After `package game;`, the package is part of every name your program sees: `save` becomes
`"game.save"`, and `Player` becomes `"game.Player"`.

Your program can use private structs and enums too. Just keep their full names unique, because
it can't choose between two with the same one.

### Names are ids

Types, fields and enum members are compared as numbers, not text. An id is a 64-bit hash of the
name. It never changes, so keep it for as long as you like.

| | C++20 | C |
| --- | --- | --- |
| Get an id | `jz::id("Hit")`, or just `"Hit"` where one is expected | `jz_id_of("Hit")` |
| Compare | `id == "Hit"`, or a `switch` | `id == jz_id_of("Hit")` |
| Get the text back | `value.member_name()`<br>`vm.type_arg_name(index)` | `jz_get_member_name(value, &name)`<br>`jz_type_arg_name(vm, index)` |

Two names with the same id are extremely unlikely. If a script has them, Jazz reports both and
doesn't run it. It can't notice when your program's id clashes with another name in the script.
Functions are found by their text, so they never get mixed up.

## Imports

`import game.math;` loads `game/math.jz` from the working directory. The library works the same
way, so **copy the files you need from [lib](../lib)**. To load from somewhere else, set a
loader. In C++:

```cpp
vm.set_loader([&](std::string_view path) -> std::optional<std::string> {
  return archive.read(path); // std::nullopt when there is no such file
});
```

And in C:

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

The loader gets every import, including library files like `json.jz`. Each file is loaded only
once per script.

## Input and output

Scripts use your program's `stdin` and `stdout` unless you register your own functions:

| Name | Gets | Returns |
| --- | --- | --- |
| `"print"` | A value to print on its own line | |
| `"input"` | | A string, or null when there is no more input |
| `"prompt"` | The text to show | The same as `input` |
| `"console.write"`, `"console.error"` | A value to print | |
| `"process.args"` | | The script's arguments, otherwise an empty array |

**Replace `input` and `prompt` together**, or a script can still block on `stdin`. And replacing
`print` doesn't change what [`console`](../lib/console.jz) does. The other builtins can't be
replaced.

## Untrusted scripts

Two library files reach beyond the script:

- **[fs.jz](../lib/fs.jz) can use any file your program can**, and ignores your loader. Don't
  ship it. If your loader also reads files from users, like mods, make it refuse `fs.jz`, or
  they could bring their own copy. Alternatively, replace *all* of its functions, like
  `"fs.read"`, with ones that check the path.
- **[syntax.jz](../lib/syntax.jz) lets the script pick a path**, in `parseFile` and
  `tokenizeFile`. These do use your loader, so check the path there, or don't ship it.

## The C++20 API

Everything is in [jz.hpp](../include/jz.hpp). It needs no exceptions or RTTI.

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
    print(addScore(10)); // 10
  )");
}
```

`vm.bind` takes lambdas, function pointers, and members of [handle types](#handles). Take
parameters by value or `const&`, not as `auto`. What a lambda captures by reference has to
outlive the scripts that call it.

### Errors

Return a `jz::result<T>`, or `jz::result<void>` if there is nothing to return. A `jz::error`
stops the script and prints your message:

```cpp
vm.bind("spend", [&score](int32_t points) -> jz::result<int32_t> {
  if (points > score) {
    return jz::error("Not enough points");
  }
  return score -= points;
});
```

**Never let an exception escape** from your function. It ends the process.

### Types

| Jazz | C++ |
| --- | --- |
| `bool` | `bool` |
| `int` | Any integer type. A number that doesn't fit is an error |
| `float` | `float`, or `double` with the precision of a `float` |
| `string` | `std::string`, `std::string_view`, and `const char*` for results |
| `?T` | `std::optional<T>` |
| `[T]` | `std::vector<T>` |
| `[K: V]` | `std::unordered_map<K, V>`, which loses the order of the keys |
| `struct` | Your type, or a `std::shared_ptr` to it, with [`jz::as_struct`](#structs) |
| `enum` | A C++ `enum` or a `std::variant`, with [`jz::as_enum`](#enums) |
| `external struct` | Your type, with [`jz::as_handle`](#handles) |
| Anything | [`jz::value`](#values-of-any-type) |

A `std::string_view` parameter is only valid until your function returns. To return something
big without copying it first, return a `const&`. A lambda needs `-> const auto&` for that.

For any other type, specialize `jz::converter<T>` with [the C API](#values). You can leave out
the direction you don't need:

```cpp
template <>
struct jz::converter<celsius> {
  static bool load(jz_value from, celsius& out) { return jz_get_float(from, &out.degrees); }

  static bool save(jz_vm*, const celsius& from, jz_value* out) {
    *out = jz_float(from.degrees);
    return true;
  }
};
```

### Structs

List the fields once, and your functions can take and return the struct. It is **copied** each
time. Methods are named `Struct.method` and get `self` first:

```cpp
struct vec2 { float x; float y; };

template <>
inline constexpr auto jz::type_of<vec2> =
  jz::as_struct("Vec2", jz::field("x", &vec2::x), jz::field("y", &vec2::y));
```

```cpp
vm.bind("Vec2.scaled", [](vec2 self, float factor) {
  return vec2{self.x * factor, self.y * factor};
});
```

In the script:

```
struct Vec2 { x: float, y: float }
struct Vec2 impl { external scaled(factor: float) -> Vec2; }
```

If you return a struct, **list all of its fields**. The script's defaults don't apply to it.

A `std::shared_ptr` to the struct works too, with `nullptr` as `null`. It is still a copy, so
use a [handle](#handles) to share one object. It also lets a struct contain itself, like in a
list or a tree, but never in a cycle, because copying that wouldn't end:

```cpp
struct node { int32_t number; std::shared_ptr<node> next; };

template <>
inline constexpr auto jz::type_of<node> = jz::as_struct(
  "Node", jz::field("number", &node::number), jz::field("next", &node::next));
```

```
struct Node { number: int, next: ?Node }
```

### Enums

If no member has values, use a C++ `enum`:

```cpp
enum class state { idle, running };

template <>
inline constexpr auto jz::type_of<state> = jz::as_enum(
  "State", jz::member("Idle", state::idle),
  jz::member("Running", state::running));
```

Otherwise, use a `std::variant` with a type for each member:

```cpp
struct hit { int32_t amount; };
struct died {};
using event = std::variant<hit, died>;

template <>
inline constexpr auto jz::type_of<event> = jz::as_enum(
  "Event", jz::member<hit>("Hit", jz::field("amount", &hit::amount)),
  jz::member<died>("Died"));
```

**List every member**, because reading one that isn't listed fails.

### Handles

A handle lets a script hold on to your object without copying it. All it can do with it is
pass it back to your functions.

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

In the script:

```
external struct Texture;
struct Texture impl { external width() -> int; }
external loadTexture(path: string) -> Texture;
```

What you return decides who owns the object:

| Return | Owner |
| --- | --- |
| `std::unique_ptr<T>` | The script. The object is deleted after its last use |
| `std::shared_ptr<T>` | Both. The object lives until nobody uses it |
| `T*` | Your program, which has to keep the object alive |

What you take depends on what you need:

| Take | When |
| --- | --- |
| `T&` | You just use the object |
| `T*` | The script may pass `null` |
| `std::shared_ptr<T>` | You keep the object, and `null` is fine too. Only works if you returned it as one, otherwise the script stops |

**Give every handle type its own name.** Only the name is checked before the pointer is cast.

### Values of any type

A `jz::value` holds anything. Use it where a generic function has a `T`, and ask the machine
what `T` is:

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

Everything here except `is_null` returns a `std::optional`, which is empty when the type
doesn't match:

| Function | Returns |
| --- | --- |
| `value.is_null()` | Whether it is `null` |
| `value.as<T>()` | The value as a C++ type |
| `value.field<T>(name)` | A field of a struct, or a value of an enum member |
| `value.member(enum_name)` | The [id](#names-are-ids) of the member, if the value belongs to that enum |
| `value.member_name()` | The name of the member, for any enum |
| `value.size()` | The length of an array |
| `value.item<T>(index)` | An item of an array |

A member works in a `switch`:

```cpp
if (auto member = value.member("Event")) {
  switch (*member) {
    case jz::id("Hit"): score += *value.field<int32_t>("amount"); break;
    case jz::id("Died"): score = 0; break;
  }
}
```

References are counted for you, but you still have to let go of values
[before the script ends](#machines).

### Mixing in the C API

| Function | What it does |
| --- | --- |
| `vm.get()`, `value.get()` | Borrows the C type |
| `jz::value::adopt(raw)` | Takes over your reference |
| `jz::value::retain(raw)` | Adds a reference |
| `value.release()` | Gives the reference to you |

## The C API

Include [jz.h](../include/jz.h). It also works from older C++, with lambdas that capture nothing
as callbacks. Exceptions must not leave them.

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
                           "print(addScore(10)); // 10\n");
  jz_vm_free(vm);
  jz_shutdown();
  return !ok;
}
```

Functions that can fail return `false`, and only write to `out` when they succeed.

### Functions

| Function | What it does |
| --- | --- |
| `jz_init()` | Starts the library. Call it first |
| `jz_shutdown()` | Stops the library. Call it last, after freeing everything. Debug builds report leaks here |
| `jz_vm_new()` | Creates a machine, or returns `NULL` when out of memory |
| `jz_vm_free(vm)` | Frees a machine. `NULL` is fine |
| `jz_vm_register(vm, name, fn, user)` | Implements an `external` function, or replaces it |
| `jz_vm_exec(vm, input)` | Checks, compiles and runs a script |
| `jz_vm_dump_bytecode(vm, input)` | Prints the compiled instructions |
| `jz_vm_set_loader(vm, loader, user)` | Changes how [imports](#imports) are found. `NULL` goes back to the default |
| `jz_source_set(source, text, length)` | Gives the text of an import to Jazz, which copies it |
| `jz_source_read(source, path)` | Reads the text of an import from a file |
| `jz_vm_error(vm, fmt, ...)` | Explains why your function fails |
| `jz_type_arg(vm, index)`<br>`jz_type_arg_name(vm, index)` | Tells what a [type parameter](#generic-functions) is |
| `jz_id_of(name)`<br>`jz_id_of_text(text, length)` | Returns the [id](#names-are-ids) of a name |
| `jz_exec(input)` | Runs a script on a temporary machine |
| `jz_dump_ast(input)` | Prints the syntax tree as JSON, without checking types or loading imports |

### External functions

- **`args`** are in the order of the declaration, and you only borrow them. Methods are
  registered as `"Struct.method"` and get `self` first.
- **`result`** starts as `null`. What you put there must match the declared type.
- **`user`** is the pointer you registered. Keep it valid while scripts can call the function.
- **Return `false`** to stop the script. If you already set `result`, it is released for you.

Calling a function that nobody registered stops the script too.

### Generic functions

Register `external get<T>(entity: int) -> ?T;` once for all types. `jz_type_arg` returns the
[id](#names-are-ids) of what `T` is in this call, or zero if there is no such parameter:

```c
if (jz_type_arg(vm, 0) == jz_id_of("Health")) {
```

`jz_type_arg_name` returns the text instead, or `NULL`. Copy it if you want to keep it.

### Values

Every `name`, `member` and `field` here is an [id](#names-are-ids), like `jz_id_of("Player")`.

| Jazz | Create | Read |
| --- | --- | --- |
| `null` | `jz_null()` | `jz_is_null(value)` |
| `bool` | `jz_bool(value)` | `jz_get_bool(value, &out)` |
| `int` | `jz_int(value)` | `jz_get_int(value, &out)` |
| `float` | `jz_float(value)` | `jz_get_float(value, &out)` |
| `string` | `jz_new_string(text, length, &out)` | `jz_get_string(value, &text, &length)` |
| `[T]` | `jz_new_array(&out)`<br>`jz_array_push(&array, value)` | `jz_get_length(array, &out)`<br>`jz_get_item(array, index, &out)` |
| `[K: V]` | `jz_new_dict(&out)`<br>`jz_dict_put(&dict, key, value)` | `jz_get_entry_count(dict, &out)`<br>`jz_get_entry(dict, index, &key, &value)` |
| `struct` | `jz_new_struct(vm, name, &out)`<br>`jz_set_field(&target, field, value)` | `jz_get_field(value, field, &out)` |
| `enum` | `jz_new_enum(vm, name, member, &out)`<br>`jz_set_field(&target, value_name, value)` | `jz_get_enum(value, name, &member)`<br>`jz_get_field(value, value_name, &out)` |
| `external struct` | `jz_new_handle(vm, name, pointer, release, &out)`<br>`jz_new_shared_handle(vm, name, pointer, owner, release, &out)` | `jz_get_handle(value, name, &out)`<br>`jz_get_handle_owner(value, name, &out)` |

- **Nothing is converted.** `jz_get_float` fails for an `int`, for example.
- **Set every field** of a struct and every value of an enum member. The script's defaults
  don't apply.
- **Strings** are UTF-8 with the length in bytes. The text you read ends with a null character,
  so pass `NULL` if you don't need the length. Text from `jz_get_member_name` is valid until the
  script ends.
- **Dictionary keys** are all `int`, all `bool`, all `string`, or all an enum without values.
  Entries stay in the order they were added.
- **Functions** of a script can only be retained, stored and returned.

### Handles in C

A handle is a pointer to your object, with a function that frees it:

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

Register these as `"loadTexture"` and `"Texture.width"`. In the script:

```
external struct Texture;
struct Texture impl { external width() -> int; }
external loadTexture() -> Texture;
```

The release function runs once, when nothing uses the handle anymore. Pass `NULL` if your
program keeps the object. It doesn't run when `jz_new_handle` fails, so free the object yourself.

If your object counts its own references, use `jz_new_shared_handle`. It also takes an owner,
which stands for the script's reference. The release function gets the owner instead of the
object, and `jz_get_handle_owner` returns it.

### Ownership

Values are reference-counted. `jz_retain` adds a reference and returns the value, `jz_release`
drops one. For numbers and other simple values, both do nothing.

| Value | What to do |
| --- | --- |
| From `jz_new_...` | It's yours. Release it, store it or return it |
| Passed to `jz_array_push`, `jz_dict_put` or `jz_set_field` | It's gone, even if the call fails. The same goes for the key |
| From `args` or `jz_get_...` | It's borrowed. Retain it before you store or return it |

Changing an array, dictionary, struct or enum that has other references copies it first, so
nobody else sees the change.
