# Embedding Jazz

Your program loads a script and calls its functions. The script declares what it needs from your
program with `external`, and your program implements it under the same name. That's the whole idea.

**Use the [C++20 API](#the-c20-api) if you can**, because it converts types for you. The
[C API](#the-c-api) works everywhere, but you convert values and count references yourself.

| I want to | Go to |
| --- | --- |
| Call my functions from a script | [C++](#the-c20-api), [C](#the-c-api) |
| Call functions of a script | [C++](#calling-a-script), [C](#calling-a-script-in-c) |
| Keep the state of a script | [State](#state) |
| Show errors in my program | [Problems](#problems) |
| Stop a script that takes too long | [Endless scripts](#endless-scripts) |
| Debug scripts from an editor | [Debugging](debugging.md#in-your-program) |
| Stop a script with an error | [C++](#errors), [C](#external-functions) |
| Share structs and enums | [C++](#structs), [C](#values) |
| Let scripts hold my objects | [C++](#handles), [C](#handles-in-c) |
| Load scripts from an archive | [Imports](#imports) |
| Run scripts I don't trust | [Untrusted scripts](#untrusted-scripts) |

## Machines and scripts

Scripts run on a machine: `jz::vm` in C++, `jz_vm` in C.

- **Reuse it.** Each one reserves over 9 MB, and can have many scripts. It still works after a
  script fails.
- **One per thread.** Threads can't share scripts or values either.
- **Register your functions first.** A script only loads if your program has everything that it
  declares as `external`, [with the same types](#types-have-to-match). You can replace a function
  later, but loaded scripts keep the old one.

A loaded script is a `jz::script` in C++, and a `jz_script` in C. **Load it once**, then call its
functions as often as you like.

- **It has types of its own.** A struct of one script doesn't fit into another, even if both come
  from the same file.
- **Running it is optional.** That runs what is outside of functions, and calls don't need it.
- **Values can stay** after the script ran. In C++, they keep their script loaded. In C, release them
  [before the script](#ownership).
- **Without its machine**, a script can't run anymore, but you can still read its values.

Scripts have to be UTF-8.

### Types have to match

Jazz compares your functions with what the script declares, **before anything runs**:

```
Error at game.jz:1:10: `add` is (float, int) -> int in the script, but (int, int) -> int in the host
```

- **In C++**, this needs nothing from you. In C, you [spell the type](#types-in-c) yourself.
- **Your functions can accept more** than the script declares, and return less. So a `?Texture`
  parameter is fine for `Texture`, and a `Texture` result for `?Texture`.
- **Generic functions** are checked for each type that the script uses.
- **Structs and enums** are only compared by name. If their fields don't fit, calls fail.
- **Functions that you find in a script** are checked in the same way.

### State

Functions can't use the variables of the file, so a script remembers nothing between calls. **Keep
its state in your program**, pass it in and take the new one back:

```
struct World { time: float = 0.0 }

start() -> World { return World {}; }

update(world: World, dt: float) -> World {
  return World { ..world, time: world.time + dt };
}
```

- **Give the state away**, and it changes in place, no matter how big it is.
- **Keep a copy**, and the old state stays as it was. Only what changes is copied.
- **After a failure, a state that you gave away is gone.**

### Problems

Mistakes in a script and errors while it runs go to `stderr`. **Set a reporter** to get them instead:

```cpp
vm.set_reporter([&](const jz_report& report) {
  editor.mark(report.file, report.line, report.message);
  log(report.text); // All of it in one line
});
```

| Field | What it is |
| --- | --- |
| `kind` | `JZ_REPORT_LOAD` for what keeps a script from loading, `JZ_REPORT_RUN` for what fails later |
| `file` | `NULL` if it isn't known |
| `line`, `column` | Start at 1, or 0 if they aren't known. Only `JZ_REPORT_LOAD` has a column |
| `function` | The function that was running, or `NULL` |
| `message` | What is wrong |
| `text` | Everything above in one line |
| `callers`, `caller_count` | The functions that led there, with the `file` and the `line` of each call. The innermost one comes first |
| `hidden_caller_count` | How many more there were. Only the first 10 are listed |

- **Every problem is reported once**, where it happens. So after a call fails, you don't have to
  report it again.
- **Copy the texts** if you need them later. They are gone when the reporter returns.
- **A reporter can't use the machine.** Calls of a script fail in there.
- **Without its machine**, a script has no reporter either, and uses `stderr`.

What a script prints itself isn't a problem, so `print` and `console.error` [stay the same](#input-and-output).

### Endless scripts

`while true {}` hangs your program, unless you set a guard. It is asked after a number of steps, again
and again, and **returns `false` to stop the script**. A step is a round of a loop, or a call in the
script:

```cpp
auto end = clock::now() + 100ms;
vm.set_guard(100'000, [&] { return clock::now() < end; });
```

- **For a limit of steps**, just return `false`. Each call from your program starts at zero.
- **For a stop button**, return a `std::atomic<bool>` that another thread changes.
- **A stopped call fails** like any other, and is [reported](#problems). The script can be called again.
- **Only scripts are stopped.** Your own functions aren't, and neither is a single builtin like
  `input`.
- **A guard can't call scripts**, and there is no limit for memory.

In C, this is `jz_vm_set_guard`.

## Names

In a [package](native-packages.md), its name is part of every name that your program sees: `save` in
the package `game` becomes `"game.save"`, and `Player` becomes `"game.Player"`. Everything else is
just `"save"` and `"Player"`.

Your program can use private structs and enums too. Just keep their full names unique, because
it can't choose between two with the same one.

### Names are ids

Types, fields and enum members are compared as numbers, not text. An id is a 64-bit hash of the
name. It never changes, so keep it for as long as you like.

| | C++20 | C |
| --- | --- | --- |
| Get an id | `jz::id("Hit")`, or just `"Hit"` where one is expected | `jz_id_of("Hit")` |
| Compare | `id == "Hit"`, or a `switch` | `id == jz_id_of("Hit")` |
| Get the text back | `value.member()->text`<br>`script.type_arg(0)->text` | `jz_get_member(value, &name)`<br>`jz_script_type_arg(script, 0, &name)` |

Two names with the same id are extremely unlikely. If a script has them, Jazz reports both and
doesn't run it. It can't notice when your program's id clashes with another name in the script.
Functions are found by their text, so they never get mixed up.

## Imports

`import game.player;` loads `game/player.jz`, and **paths start next to the script**, also for imports in
other files:

| You load the script with | Imports start |
| --- | --- |
| `vm.load("scripts/main.jz")`, `jz_script_load` | In `scripts` |
| A text | In the working directory |
| A loader | Wherever it looks for them |

The library works the same way, so **copy the files you need from [lib](../lib)**. To load from
somewhere else, set a loader. In C++:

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

jz_vm_set_loader(vm, load, NULL, NULL);
```

The loader gets every import, including library files like `json.jz`, and the path of a script that
you load without its text. It also gets the paths for `syntax.parseFile`, and in C,
`jz_source_is_import(source)` tells them apart. Each file is loaded only once per script.

### Packages

Scripts can also import [packages](native-packages.md), which may bring their own library in C or
C++. **They can't until you allow it:**

```cpp
vm.add_packages("packages"); // A directory with packages
vm.build_packages("jazz");   // Runs Meson for those with only source code
```

Your loader and your functions win over packages. See
[what to know before you do this](native-packages.md#programs-that-embed-jazz).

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

**Set a [guard](#endless-scripts)**, or a script can run forever. It can still use up your memory.

Three library files reach beyond the script:

- **[process.jz](../lib/process.jz) can run any program**, and read environment
  variables, which may hold passwords. Don't ship it, and make your loader refuse it, like `fs.jz`.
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
  jz::vm vm;
  int32_t score = 0;
  vm.bind("addScore", [&score](int32_t points) { return score += points; });

  return !vm.load("score.jz", R"(
    external addScore(points: int) -> int;
    print(addScore(10)); // 10
  )").run();
}
```

`vm.bind` takes lambdas, function pointers, and members of [handle types](#handles). Take
parameters by value or `const&`, not as `auto`. What a lambda captures by reference has to
outlive the machine.

### Calling a script

`load` gets a file from your loader, or takes the text. `find` returns a function, which you call like
any other:

```cpp
jz::script script = vm.load("game.jz");
auto start = script.find<jz::value()>("start");
auto update = script.find<jz::value(jz::value, float)>("update");

std::optional<jz::value> world = start();
while (world && is_running) {
  world = update(std::move(*world), 0.016f);
}
```

- **Names are [full names](#names)**, like `"game.update"` or `"Player.heal"`. Generic functions can't
  be found.
- **Check if it's there** with `if (update)`. It's empty if the script has no such function, or one
  with [other types](#types-have-to-match), which is reported. An empty function does nothing when you
  call it, and so does an empty script, which you get if loading fails.
- **A call returns a `std::optional`**, or a `bool` for `void`. It is empty after a failure, and the
  reason [was reported](#problems).
- **`std::move` a `jz::value`** to [give it away](#state).

Your functions can call scripts as well, even the one that runs. Only the destructor of a
[handle](#handles) can't.

Scripts can also give you functions, which you can keep:

```cpp
std::vector<jz::function<void(int32_t)>> handlers;
vm.bind("onHit", [&](jz::function<void(int32_t)> handler) {
  handlers.push_back(std::move(handler));
});
```

```
external onHit(handler: (int));
onHit((amount: int) => print(amount));
```

**To load a changed file**, move the state through a C++ type:

```cpp
auto saved = world->as<world_state>();
script = vm.load("game.jz");
world = script.make(*saved);
```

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
| `[K: V]` | `std::unordered_map<K, V>`, or `std::vector<std::pair<K, V>>` to keep the order |
| `struct` | Your type, or a `std::shared_ptr` to it, with [`jz::as_struct`](#structs) |
| `enum` | An `enum class`, an `enum` or a `std::variant`, with [`jz::as_enum`](#enums) |
| `Result<T>` and other generic enums | A `std::variant` for each `T`, also [with `jz::as_enum`](#enums) |
| `external struct` | Your type, with [`jz::as_handle`](#handles) |
| `(A) -> R`, or `(A)` without a result | [`jz::function<R(A)>`, `jz::function<void(A)>`](#calling-a-script) |
| Anything | [`jz::value`](#values-of-any-type) |

A `std::string_view` parameter is only valid until your function returns. To return something
big without copying it first, return a `const&`. A lambda needs `-> const auto&` for that.

For any other type, specialize `jz::converter<T>` with [the C API](#values). You can leave out
the direction you don't need:

```cpp
template <>
struct jz::converter<celsius> {
  static constexpr const char* type = "float"; // In the script

  static bool load(jz_script*, jz_value from, celsius& out) {
    return jz_get_float(from, &out.degrees);
  }

  static bool save(jz_script*, const celsius& from, jz_value* out) {
    *out = jz_float(from.degrees);
    return true;
  }
};
```

Without `type`, the script can declare anything, and calls fail if a value doesn't fit.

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

If no member has values, use an `enum class` or a plain `enum`, with any underlying type:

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

**A generic enum needs only its name**, without the types. So this is a `Result<T>` for every `T`:

```cpp
template <typename T>
struct ok { T value; };
struct failed { std::string message; };
template <typename T>
using outcome = std::variant<ok<T>, failed>;

template <typename T>
inline constexpr auto jz::type_of<outcome<T>> = jz::as_enum(
  "result.Result", jz::member<ok<T>>("Ok", jz::field("value", &ok<T>::value)),
  jz::member<failed>("Failed", jz::field("message", &failed::message)));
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

A `jz::value` holds anything. Use it where a generic function has a `T`. To ask what `T` is, take the
script that calls you as a `const jz::script&` before everything else:

```cpp
vm.bind("log", [](const jz::script& script, const jz::value& value) {
  if (auto number = value.as<int32_t>()) {
    std::printf("%d\n", static_cast<int>(*number));
  } else {
    std::printf("A %s\n", script.type_arg(0)->text);
  }
});
```

```
external log<T>(value: T);
```

Everything here except `is_null` and `kind` returns a `std::optional`, which is empty when the type
doesn't match:

| Function | Returns |
| --- | --- |
| `value.is_null()` | Whether it is `null` |
| `value.kind()` | `JZ_KIND_INT`, `JZ_KIND_STRUCT` and so on |
| `value.as<T>()` | The value as a C++ type |
| `value.type()` | The name of the struct, enum or handle |
| `value.field<T>(name)` | A field of a struct, or a value of an enum member |
| `value.field_at(index)` | The name and the value of a field |
| `value.member(enum_name)` | The [id](#names-are-ids) of the member, if the value belongs to that enum |
| `value.member()` | The name of the member, for any enum |
| `value.size()` | The length of an array or a dictionary |
| `value.item<T>(index)` | An item of an array |
| `value.entry<T>(key)` | What a dictionary has for the key |
| `value.entry_at(index)` | A key and its value, in order |

Names have a `text` and an `id`. Without a `T`, you get a `jz::value`.

A member works in a `switch`:

```cpp
if (auto member = value.member("Event")) {
  switch (*member) {
    case jz::id("Hit"): score += *value.field<int32_t>("amount"); break;
    case jz::id("Died"): score = 0; break;
  }
}
```

To log or save a struct that your program doesn't know, go through its fields:

```cpp
for (size_t i = 0; auto field = value.field_at(i); ++i) {
  auto& [name, item] = *field;
  log(name.text, item);
}
```

References are counted for you, and a value keeps its script loaded, so you can store it anywhere.
`script.make(x)` turns a C++ value into a `jz::value`.

### Mixing in the C API

| Function | What it does |
| --- | --- |
| `vm.get()`, `script.get()`, `value.get()` | Borrows the C type |
| `jz::script::adopt(raw)`, `jz::value::adopt(script, raw)` | Takes over your reference |
| `jz::script::retain(raw)`, `jz::value::retain(script, raw)` | Adds a reference |
| `value.release()` | Gives the reference to you |
| `jz::bind(vm, name, function)` | `vm.bind` for a `jz_vm*` |

## The C API

Include [jz.h](../include/jz.h). It also works from older C++, with lambdas that capture nothing
as callbacks. Exceptions must not leave them.

```c
#include "jz.h"

#include <string.h>

static bool
add_score(jz_script* script, const jz_value* args, size_t arg_count,
          jz_value* result, void* user)
{
  int32_t points;
  if (arg_count != 1 || !jz_get_int(args[0], &points) || points < 0) {
    jz_script_error(script, "The points can't be negative");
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
  int32_t score = 0;
  jz_vm* vm = jz_vm_new();
  if (!vm) {
    return 1;
  }

  const char text[] = "external addScore(points: int) -> int;\n"
                      "print(addScore(10)); // 10\n";
  jz_vm_register(vm, "addScore", "(int) -> int", add_score, &score, NULL);
  jz_script* script = jz_script_load_text(vm, "score.jz", text, strlen(text));
  bool ok = jz_script_run(script);
  jz_script_release(script);
  jz_vm_free(vm);
  return !ok;
}
```

Functions that can fail return `false`, and only write to `out` when they succeed.

### Functions

| Function | What it does |
| --- | --- |
| `jz_vm_new()` | Creates a machine, or returns `NULL` when out of memory |
| `jz_vm_free(vm)` | Frees a machine. `NULL` is fine |
| `jz_vm_register(vm, name, type, fn, user, release)` | Implements an `external` function, or replaces it |
| `jz_vm_set_loader(vm, loader, user, release)` | Changes how [files](#imports) are found. `NULL` goes back to the default |
| `jz_vm_set_reporter(vm, reporter, user, release)` | Changes where [problems](#problems) go. `NULL` goes back to `stderr` |
| `jz_vm_set_guard(vm, steps, guard, user, release)` | Sets what can [stop a script](#endless-scripts). `NULL` removes it |
| `jz_vm_debug(vm, address)` | Lets a [debugger](debugging.md#in-your-program) connect, and returns the port or 0 |
| `jz_vm_wait_for_debugger(vm)` | Waits until one is there. Fails if it doesn't want the script to run |
| `jz_vm_add_packages(vm, directory)` | Lets scripts import the [packages](#packages) in a directory |
| `jz_vm_build_packages(vm, directory)` | Lets it run Meson for packages with only source code |
| `jz_source_set(source, text, length)` | Gives the text of a file to Jazz, which copies it |
| `jz_source_read(source, path)` | Reads the text of a file |
| `jz_source_is_import(source)` | Tells a loader if the path is for an `import` |
| `jz_script_load(vm, path)` | Gets a script from the loader, and checks and compiles it |
| `jz_script_load_text(vm, file, text, length)` | The same with a text. The file is only for messages, and can be `NULL` |
| `jz_script_retain(script)`<br>`jz_script_release(script)` | Adds or drops a reference. `NULL` is fine |
| `jz_script_run(script)` | Runs what is outside of functions. `NULL` just fails, so you can check once |
| `jz_script_find(script, name, type, &out)` | Finds a function with this [type](#types-in-c) |
| `jz_call(function, args, count, &out)` | [Calls](#calling-a-script-in-c) a function |
| `jz_script_has_type(script, name)` | Tells if it has a struct, enum or `external struct` with this [id](#names-are-ids) |
| `jz_script_error(script, fmt, ...)` | Explains why your function fails |
| `jz_script_type_arg(script, index, &name)` | Tells what a [type parameter](#generic-functions) is |
| `jz_id_of(name)`<br>`jz_id_of_text(text, length)` | Returns the [id](#names-are-ids) of a name |

### External functions

- **`args`** are in the order of the declaration, and you only borrow them. Methods are
  registered as `"Struct.method"` and get `self` first.
- **`result`** starts as `null`. What you put there must match the declared type.
- **`user`** is the pointer you registered. `release` gets it when nothing needs the function
  anymore. Pass `NULL` if you free it yourself, after the machine.
- **Return `false`** to stop the script. If you already set `result`, it is released for you.

### Types in C

Spell the type like in a script, but without the names of the parameters:

| Script | Type |
| --- | --- |
| `external playSound(name: string);` | `"(string)"` |
| `external find(name: string) -> ?Player;` | `"(string) -> ?Player"` |
| `external width() -> int;` in `Texture` | `"(Texture) -> int"`, as methods start with `self` |
| `external onHit(handler: (int));` | `"((int))"` |
| `external get<T>(entity: int) -> ?T;` | `"(int) -> ?_"`, as `_` is any type |
| `external load() -> Result<int>;` | `"() -> result.Result<int>"`, or without `<int>` for all types |

Pass `NULL` to turn the check off. Then look at every argument yourself, as in `add_score`.

### Calling a script in C

`jz_call` takes over the arguments, even when it fails. So [the state](#state) changes in place, if you
don't retain it:

```c
jz_value update;
if (jz_script_find(script, "update", "(World, float) -> World", &update)) {
  jz_value args[] = {world, jz_float(0.016f)};
  world = jz_null(); // It's gone, even if the call fails
  ok = jz_call(update, args, 2, &world);
}
```

The result is yours. Pass `NULL` if you don't need it.

### Generic functions

Register `external get<T>(entity: int) -> ?T;` once for all types. `jz_script_type_arg` tells what `T`
is in this call, with its text and its [id](#names-are-ids):

```c
jz_name type;
if (jz_script_type_arg(script, 0, &type) && type.id == jz_id_of("Health")) {
```

The text is valid as long as the script.

### Values

Every `name`, `member` and `field` here is an [id](#names-are-ids), like `jz_id_of("Player")`.

| Jazz | Create | Read |
| --- | --- | --- |
| `null` | `jz_null()` | `jz_is_null(value)` |
| `bool` | `jz_bool(value)` | `jz_get_bool(value, &out)` |
| `int` | `jz_int(value)` | `jz_get_int(value, &out)` |
| `float` | `jz_float(value)` | `jz_get_float(value, &out)` |
| `string` | `jz_new_string(text, length, &out)` | `jz_get_string(value, &text, &length)` |
| `[T]` | `jz_new_array(&out)`<br>`jz_array_push(&array, value)` | `jz_get_count(array, &out)`<br>`jz_get_item(array, index, &out)` |
| `[K: V]` | `jz_new_dict(&out)`<br>`jz_dict_put(&dict, key, value)` | `jz_get_count(dict, &out)`<br>`jz_get_entry(dict, key, &out)`<br>`jz_get_entry_at(dict, index, &key, &out)` |
| `struct` | `jz_new_struct(script, name, &out)`<br>`jz_set_field(&target, field, value)` | `jz_get_field(value, field, &out)` |
| `enum` | `jz_new_enum(script, name, member, &out)`<br>`jz_set_field(&target, value_name, value)` | `jz_get_enum(value, name, &member)`<br>`jz_get_field(value, value_name, &out)` |
| `external struct` | `jz_new_handle(script, name, pointer, release, &out)`<br>`jz_new_shared_handle(script, name, pointer, owner, release, &out)` | `jz_get_handle(value, name, &out)`<br>`jz_get_handle_owner(value, name, &out)` |

- **Nothing is converted.** `jz_get_float` fails for an `int`, for example.
- **Set every field** of a struct and every value of an enum member. The script's defaults
  don't apply.
- **Strings** are UTF-8 with the length in bytes. The text you read ends with a null character,
  so pass `NULL` if you don't need the length.
- **Dictionary keys** are all `int`, all `bool`, all `string`, or all an enum without values.
  Entries stay in the order they were added.
- **Functions** of a script can be called with [`jz_call`](#calling-a-script-in-c).

For a value of any type, these tell what it is. A `jz_name` has a `text` and an `id`, and is valid as
long as the script:

| Function | Returns |
| --- | --- |
| `jz_get_kind(value)` | `JZ_KIND_INT`, `JZ_KIND_STRUCT` and so on |
| `jz_get_type(value, &name)` | The name of the struct, enum or handle |
| `jz_get_member(value, &name)` | The member of any enum |
| `jz_get_field_at(value, index, &name, &out)` | A field of a struct or a value of an enum member, until there are no more |

### Handles in C

A handle is a pointer to your object, with a function that frees it:

```c
typedef struct
{
  int32_t width;
} texture;

static bool
load_texture(jz_script* script, const jz_value* args, size_t arg_count,
             jz_value* result, void* user)
{
  texture* image = malloc(sizeof(*image));
  if (!image) {
    return false;
  }

  image->width = 64;
  if (!jz_new_handle(script, jz_id_of("Texture"), image, free, result)) {
    free(image); // The script didn't take it
    return false;
  }
  return true;
}

static bool
texture_width(jz_script* script, const jz_value* args, size_t arg_count,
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

The release function runs once, when nothing uses the handle anymore, and it can't call scripts.
Pass `NULL` if your program keeps the object. It doesn't run when `jz_new_handle` fails, so free
the object yourself.

If your object counts its own references, use `jz_new_shared_handle`. It also takes an owner,
which stands for the script's reference. The release function gets the owner instead of the
object, and `jz_get_handle_owner` returns it.

### Ownership

Values are reference-counted. `jz_retain` adds a reference and returns the value, `jz_release`
drops one. For numbers and other simple values, both do nothing.

| Value | What to do |
| --- | --- |
| From `jz_new_...` | It's yours. Release it, store it or return it |
| From `jz_script_find` or `jz_call` | The same |
| Passed to `jz_call`, `jz_array_push`, `jz_dict_put` or `jz_set_field` | It's gone, even if the call fails. The same goes for the key |
| From `args` or `jz_get_...` | It's borrowed. Retain it before you store or return it |

**Release the values of a script before the script**, if they are structs, handles, enums, functions, or
contain one of these.

Changing an array, dictionary, struct or enum that has other references copies it first, so
nobody else sees the change.
