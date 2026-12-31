# Embedding Jazz

A script uses `external` to declare what it needs from your program. Your program implements
it under the same name and then runs the script.

There are two APIs. The [C++20 API](#the-c20-api) converts types for you, so use that one if
you can. The [C API](#the-c-api) works everywhere, but you have to convert values and count
references yourself. The first part of this guide applies to both.

## Machines

Scripts run on a machine, which is a `jz::vm` in C++ and a `jz_vm` in C. Each machine
reserves over 9 MB of memory, so reuse it instead of creating one for every script. The
functions you register stay between scripts, but the variables of a script don't. A machine
still works after a script fails.

Every thread needs its own machine, and threads can't share values. While a machine is
running a script, it can't start another one, and you can't register functions on it.

You pass the source code of a script to the machine, not a path. The code has to be UTF-8,
but names in it can only have ASCII letters, digits and `_`. Errors are printed to `stderr`.

If your program holds on to values from a script, release them in time. Structs,
handles, enums, functions, and anything that contains one of these must be released before
the script ends.

You can replace `print`, `input` and `prompt` with your own functions, for example to use a
window instead of the terminal. `print` gets one value for each line. `input` gets nothing
and `prompt` gets the text to show, and both return a string, or null when there is no more
input. The other builtins can't be replaced.

Unless you replace both `input` and `prompt`, scripts can read from the `stdin` of your
program, and wait there until a line comes.

## Names

If a file starts with `package game;`, the package is part of every name your program sees.
The function `save` becomes `"game.save"`, and the struct `Player` becomes `"game.Player"`.

Your program finds structs and enums by this name, even private ones. If two files declare
private structs with the same full name, your program can't choose between them, so give the
types it uses unique names.

### Names are ids

Types, fields and enum members are compared as numbers instead of text. The number is a
64-bit hash of the name. It never changes, so you can keep it in a variable for as long as
you like.

Two names can have the same id, but that is extremely unlikely. If it happens inside of a
script, Jazz reports both names and doesn't run it. Jazz can't notice when an id from your
program is the same as the one of a different name in the script, because it only gets the
number. The functions that you register are found by their text, so they are never mixed up.

| | C++20 | C |
| --- | --- | --- |
| Get an id | `jz::id("Hit")`, or just `"Hit"` where one is expected | `jz_id_of("Hit")` |
| Compare | `id == "Hit"`, or a `switch` | `id == jz_id_of("Hit")` |
| Get the text back | `value.member_name()`<br>`vm.type_arg_name(index)` | `jz_get_member_name(value, &name)`<br>`jz_type_arg_name(vm, index)` |

In C++, the compiler can compute the ids of constants, so they cost nothing at runtime.

## Imports

`import game.math;` asks for the file `game/math.jz`. By default, Jazz looks for it in the
working directory. The same goes for the library, so if your scripts use
[console.jz](../lib/console.jz), [json.jz](../lib/json.jz),
[process.jz](../lib/process.jz) or [syntax.jz](../lib/syntax.jz), copy those files there.

To load files from somewhere else, like an archive, set a loader. In C++:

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

The loader is asked for every import, including library files like `json.jz`. A file is
loaded only once per script, no matter how often it is imported.

`syntax.parseFile` and `syntax.tokenizeFile` use the loader too, and there the script picks
the path. If you don't trust your scripts, check the path in your loader, or don't ship
`syntax.jz`.

### Access to files

With [files.jz](../lib/files.jz), scripts can use any file and directory that your program
can. It works on the disk directly and ignores your loader.

If you don't trust your scripts, don't ship it. And if your loader also reads files from
users, like mods or plugins, make it refuse `files.jz`, because they could bring their own
copy.

You can also limit what scripts can reach by replacing the functions, like `"files.read"`,
with your own that check the path. Make sure to replace all of them.

### Arguments

An embedded script has no arguments, so `args` of [process.jz](../lib/process.jz) returns an
empty array unless you replace `"process.args"` with your own function.

### Other output

[console.jz](../lib/console.jz) lets scripts print to `stderr`, and to `stdout` without a new
line. If you replace `print`, replace `"console.write"` and `"console.error"` too, because
they don't use your function.

## The C++20 API

Everything is in one header, [jz.hpp](../include/jz.hpp). It doesn't need exceptions or
RTTI.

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

`vm.bind` takes lambdas, function pointers, and members of [handle types](#handles). If a
lambda captures something by reference, that has to live for as long as scripts can call the
lambda. Parameters have to be taken by value or `const&`, and they can't be `auto`.

### Errors

If a function can fail, return a `jz::result<T>`. Returning a `jz::error` stops the script
and prints your message:

```cpp
vm.bind("spend", [&score](int32_t points) -> jz::result<int32_t> {
  if (points > score) {
    return jz::error("Not enough points");
  }
  return score -= points;
});
```

Use `jz::result<void>` if there is nothing to return. Don't let exceptions escape from your
functions, because that ends the process.

### Types

| Jazz | C++ |
| --- | --- |
| `bool` | `bool` |
| `int` | Any integer type. A number that doesn't fit is an error |
| `float` | `float`, or `double` with the precision of a `float` |
| `string` | `std::string` or `std::string_view`, and `const char*` for results |
| `?T` | `std::optional<T>` |
| `[T]` | `std::vector<T>` |
| `[K: V]` | `std::unordered_map<K, V>` |
| `struct` | Your type, or a `std::shared_ptr` to it, with [`jz::as_struct`](#structs) |
| `enum` | A C++ `enum` or a `std::variant`, with [`jz::as_enum`](#enums) |
| `external struct` | Your type, with [`jz::as_handle`](#handles) |
| Anything | [`jz::value`](#values-of-any-type) |

If you take a `std::string_view`, it is only valid until your function returns.

If your function returns something big that your program keeps, return a `const&`. Then it is
converted directly, without copying it first. A lambda needs `-> const auto&` for that.

Dictionaries remember the order of their keys, but a `std::unordered_map` doesn't. A script
that loops over a dictionary from your program can get the entries in any order.

To support a type that isn't listed here, specialize `jz::converter<T>` with functions of
[the C API](#values):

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

You can leave out the direction that you don't need.

### Structs

Structs are copied between the game and the script. You list the fields once:

```cpp
struct vec2 { float x; float y; };

template <>
inline constexpr auto jz::type_of<vec2> =
  jz::as_struct("Vec2", jz::field("x", &vec2::x), jz::field("y", &vec2::y));
```

After that, your functions can take and return the struct. Methods are named `Struct.method`
and get `self` as their first parameter:

```cpp
vm.bind("Vec2.scaled", [](vec2 self, float factor) {
  return vec2{self.x * factor, self.y * factor};
});
```

The script declares both like this:

```
struct Vec2 { x: float, y: float }
struct Vec2 impl { external scaled(factor: float) -> Vec2; }
```

If your functions return a struct, list all of its fields. The defaults in the script don't
apply to structs that come from your program.

You can also take and return a `std::shared_ptr` to the struct, where `nullptr` is `null`.
It is still copied, so the script doesn't see it when you change the original later. To
share one object, use a [handle](#handles).

With a `std::shared_ptr`, a struct can have a field of its own type, like in a list or a
tree. The pointers must not form a cycle, because copying it would never end.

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

If none of the members have values, use a C++ `enum`:

```cpp
enum class state { idle, running };

template <>
inline constexpr auto jz::type_of<state> = jz::as_enum(
  "State", jz::member("Idle", state::idle),
  jz::member("Running", state::running));
```

Otherwise, use a `std::variant` with a separate type for each member:

```cpp
struct hit { int32_t amount; };
struct died {};
using event = std::variant<hit, died>;

template <>
inline constexpr auto jz::type_of<event> = jz::as_enum(
  "Event", jz::member<hit>("Hit", jz::field("amount", &hit::amount)),
  jz::member<died>("Died"));
```

List every member, because reading one that isn't listed fails.

### Handles

With a handle, a script can hold on to an object of your program without copying it. All the
script can do with it is pass it to your functions.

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

Who owns the object depends on what you return:

| Return type | Owner |
| --- | --- |
| `std::unique_ptr<T>` | The script. The object is deleted after its last use |
| `std::shared_ptr<T>` | Both. The object lives until neither the script nor your program uses it |
| `T*` | Your program, which has to keep the object alive |

To use a handle in a function, take a `T&`. For a `?T`, take a `T*`, which is `nullptr` when
the script passes `null`.

If you want to keep the object after your function returns, take a `std::shared_ptr<T>`. It
is also `nullptr` for `null`. This only works for objects that you returned as a
`std::shared_ptr<T>`, and stops the script for others.

Give every handle type its own name. The name is the only thing that is checked before the
pointer is cast, so two types with the same name would be mixed up.

### Values of any type

A `jz::value` can hold anything. Use it where a generic function has a `T`. To find out what
`T` is, call `vm.type_arg` or `vm.type_arg_name`:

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

These are the functions of a `jz::value`:

| Function | Returns |
| --- | --- |
| `value.is_null()` | Whether it is `null` |
| `value.as<T>()` | The value as a C++ type |
| `value.field<T>(name)` | A field of a struct, or a value of an enum member |
| `value.member(enum_name)` | The [id](#names-are-ids) of the member, if the value belongs to that enum |
| `value.member_name()` | The name of the member as text, for any enum |
| `value.size()` | The length of an array |
| `value.item<T>(index)` | An item of an array |

All of them except `is_null` return a `std::optional`, which is empty if the value has a
different type. References are counted for you, but you still have to let go of values
[before the script ends](#machines).

You can use a member in a `switch`:

```cpp
if (auto member = value.member("Event")) {
  switch (*member) {
    case jz::id("Hit"): score += *value.field<int32_t>("amount"); break;
    case jz::id("Died"): score = 0; break;
  }
}
```

### Mixing in the C API

Sometimes you need a function that only the C API has. These convert between the two:

| Function | What it does |
| --- | --- |
| `vm.get()`, `value.get()` | Borrows the C type |
| `jz::value::adopt(raw)` | Takes over your reference |
| `jz::value::retain(raw)` | Adds a reference |
| `value.release()` | Gives the reference to you |

## The C API

Include [jz.h](../include/jz.h). You can also use it from C++ versions before C++20. Lambdas
without captures work as callbacks there, but exceptions must not leave them.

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

Functions that can fail return `false` when they do, and they only write to `out` when they
succeed.

### Functions

| Function | What it does |
| --- | --- |
| `jz_init()` | Starts the library. Call it before anything else |
| `jz_shutdown()` | Stops the library. Call it last, after freeing everything. Debug builds report leaks here |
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

There are also two functions that don't need a machine, which is handy for tools.
`jz_exec(input)` runs a script on a temporary machine. `jz_dump_ast(input)` prints the
syntax tree as JSON, without checking types or loading imports.

### External functions

Your function gets its arguments in `args`, in the order of the declaration. You only borrow
them. Methods are registered as `"Struct.method"` and get `self` as the first argument.

`result` starts as `null`, and what you put there must match the declared type. `user` is
the pointer you passed to `jz_vm_register`, which has to stay valid for as long as scripts
can call the function.

Return `false` to stop the script. If you had already set `result`, the machine releases it.
Calling a function that isn't registered stops the script as well.

### Generic functions

A function like `external get<T>(entity: int) -> ?T;` is registered once for all types. When
it is called, `jz_type_arg(vm, 0)` returns the [id](#names-are-ids) of what `T` is in that
call, or zero if there is no such parameter:

```c
if (jz_type_arg(vm, 0) == jz_id_of("Health")) {
```

`jz_type_arg_name(vm, 0)` returns the text instead, spelled like in the script, or `NULL`.
Copy it if you want to keep it.

### Values

Every `name`, `member` and `field` in this table is an [id](#names-are-ids), like
`jz_id_of("Player")`.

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

Nothing is converted when you read a value. `jz_get_float` fails for an `int`, for example.

When you create a struct, set all of its fields, because the defaults in the script don't
apply. The same goes for the values of an enum member.

Strings are UTF-8, and their length is in bytes. The text you read ends with a null
character, so you can pass `NULL` for the length if you don't need it. The text you get from
`jz_get_member_name` is valid until the script ends.

The keys of a dictionary must all have the same type, which is `int`, `bool`, `string` or an
enum without values. `jz_dict_put` fails for others. The entries stay in the order in which
their keys were added.

You can't read functions. All you can do is retain, store and return them.

### Handles in C

A handle lets a script hold a pointer to an object of your program:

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

Register these as `"loadTexture"` and `"Texture.width"`, and declare them in the script:

```
external struct Texture;
struct Texture impl { external width() -> int; }
external loadTexture() -> Texture;
```

The release function, which is `free` here, runs once, when nothing uses the handle anymore.
Pass `NULL` if your program keeps the object. If `jz_new_handle` fails, the release function
doesn't run, so you have to clean up yourself.

If the object counts its references, use `jz_new_shared_handle`. It takes a second pointer,
the owner, which stands for the reference of the script. The release function gets the owner
instead of the object, and `jz_get_handle_owner` returns it. The C++ API uses this for
`std::shared_ptr`.

### Ownership

Values are reference-counted. `jz_retain(value)` adds a reference and returns the value, and
`jz_release(value)` drops one. For simple values like numbers, both do nothing.

You own what you create with `jz_new_...`, so you have to release it, store it or return it.

`jz_array_push`, `jz_dict_put` and `jz_set_field` take over what you pass to them, including
the key. You don't have to release it afterwards, even if the call fails.

What you get from `args` or `jz_get_...` belongs to someone else. Retain it before you store
or return it.

If you change an array, dictionary, struct or enum that has other references, it is copied
first, so nobody else sees the change.
