# The new C and C++ APIs

> **This is partly done.** Loaded scripts, `jz_call`, the reporter, types that are checked on load,
> the guard and looking into values are in Jazz, and the [embedding guide](embedding.md) explains them.
> The rest is a design, tested with [a prototype](#what-was-tested) on Linux. See [the steps](#steps).

At first, a program could only run a script from start to end. In the new API, **it loads a script once
and then calls its functions**:

```cpp
#include "jz.hpp"

#include <cstdio>

int
main()
{
  jz::vm vm;
  vm.bind("playSound", [](const std::string& name) {
    std::printf("Playing %s\n", name.c_str());
  });

  jz::script script = vm.load("game.jz");
  auto start = script.find<jz::value()>("start");
  auto update = script.find<jz::value(jz::value, float)>("update");

  auto world = start();
  for (int frame = 0; world && frame < 3; ++frame) {
    world = update(std::move(*world), 0.5f);
  }
  return !world;
}
```

```
external playSound(name: string);

struct World { time: float = 0.0 }

start() -> World { return World {}; }

update(world: World, dt: float) -> World {
  let time = world.time + dt;
  if time >= 1.0 && world.time < 1.0 {
    playSound("bell");
  }
  return World { ..world, time: time };
}
```

| Problem before | In the new API |
| --- | --- |
| A program can't call a script | [`find` and `jz_call`](#calling-a-script) |
| Every `exec` compiles the script again | [Scripts stay loaded](#scripts) |
| Keeping a value after `exec` reads freed memory | [Values keep their script loaded](#lifetimes) |
| A wrong declaration fails in the middle of the script | [Checked on load](#checking-types-on-load) |
| Errors only go to `stderr` | [A reporter](#problems) |
| `while true {}` hangs the program | [A guard](#stopping-a-script) |
| A program can't look into a value it doesn't know | [Kinds, names and fields](#values) |

### Decisions

1. **A missing function stops the script from loading**, even if nothing calls it. So `jazz` can't
   run scripts that are made for another program anymore, like
   [externals.jz](../examples/externals.jz). But a typo in a name shows up immediately.
2. **Function types get an optional result**, as functions have. So a script can declare a
   callback without one, like `f: (int)`.
3. **There is no memory limit for now**, so a script can still use up all memory. A limit would need
   the size of every block, which release builds don't keep.

## How it fits together

| | C++ | C | What it is |
| --- | --- | --- | --- |
| Machine | `jz::vm` | `jz_vm` | The stack, your functions and settings. One per thread |
| Script | `jz::script` | `jz_script` | A loaded file with its imports, types and functions |
| Function | `jz::function<R(Args...)>` | `jz_value` | A function or closure of a script |
| Value | `jz::value` | `jz_value` | Anything else |

A machine can have many scripts. Each has types of its own, so **a struct of one script doesn't
fit into another**, even if both come from the same file.

### Your program keeps the state

Functions in Jazz can't use the variables of the file, so there is nothing for a script to
remember between calls. **The state is a value that you pass in and get back**, like `world` above.

- **Move it in**, and it changes in place. Adding an item to an array of 10,000 took 0.2 µs.
- **Pass a copy** to keep the old state too, for example for undo. Only what changes is copied. The
  same array took 14 µs.
- **After a failure, a moved state is gone.** Pass a copy if you want to continue with the old one.

### Lifetimes

Nothing in C++ has to be destroyed in a certain order:

- **Values and functions keep their script loaded**, so they can stay as long as you like.
- **When the machine is gone**, its scripts can't run anymore. Calls fail, but values can still be
  read.
- **Your lambdas belong to the machine.** One can even own values of a script that uses it, without
  a leak.

C has one rule: **release the values of a script before the script itself**.

`jz::library`, `jz_init` and `jz_shutdown` are gone. They only tracked leaks in debug builds, and
`jz_print_leaks` does that now.

## Scripts

| C++ | C | What it does |
| --- | --- | --- |
| `vm.load("game.jz")` | `jz_script_load(vm, path)` | Gets the file from your loader, or from the working directory |
| `vm.load("game.jz", text)` | `jz_script_load_text(vm, file, text, length)` | Takes the text. The name is only for error messages |
| `script.run()` | `jz_script_run(script)` | Runs what is outside of functions. Calls don't need it |

`vm.load("main.jz", text).run()` replaces `vm.exec(text)`. A script that didn't load is empty, and
running it just returns `false`.

**To reload a changed file**, load it again. Old values don't fit the new script, so take the state
through a C++ type:

```cpp
world_state saved = *world.as<world_state>();
jz::script next = vm.load("game.jz");
auto moved = next.make(saved);
```

This works while the fields of both still match. If the script removed a field or changed its type,
`make` returns nothing. If it added one, the next call fails, because the new field isn't set.

### Calling a script

`find` takes the full name, like `"game.update"` or `"Player.heal"`. Generic functions can't be
found.

- **No such function**: the result is empty, and nothing is reported. So a handler like `onKey` can
  be optional.
- **Another type**: the result is empty too, but the problem is reported.
- **A call** returns a `std::optional`, or a `bool` for `void`. It is empty after a failure.

Scripts can also give you functions. They are normal parameters:

```cpp
std::vector<jz::function<bool(int32_t)>> handlers;
vm.bind("onHit", [&](jz::function<bool(int32_t)> handler) {
  handlers.push_back(std::move(handler));
});
```

You can call a script while another one runs, up to 200 levels deep. But **a function that releases
an object can't**, because it can run in the middle of any other.

In C, `jz_call` **takes over the arguments**, even when it fails. That's what makes changes in
place possible:

```c
jz_value args[] = {world, jz_float(0.5f)};
world = jz_null(); /* The call takes it over */
ok = jz_call(update, args, 2, &world);
```

### Checking types on load

`vm.bind` knows the C++ types, so Jazz compares them with the declaration before the script starts:

```
Error at game.jz:1:10: `add` is (float, int) -> int in the script, but (int, int) -> int in the host
Error at game.jz:2:10: The host has no function `nope`
```

In C, you spell the type like in a script. `_` fits everything, and `NULL` turns the check off:

```c
jz_vm_register(vm, "playSound", "(string)", play_sound, NULL, NULL);
```

- **Only real mistakes are reported.** If you take a `?Texture`, the script can declare `Texture`.
- **Generic functions** are checked for each type that the script uses.
- **A pointer** you return may be declared as `Texture` or `?Texture`. If it is null and shouldn't
  be, the call fails.
- **Your own converters** can name their type with `static constexpr const char* type = "float";`.
  Without it, they count as `_`.

**You can bind a name again at any time.** Scripts that are already loaded keep the old function.

## Problems

A reporter gets everything that would go to `stderr`:

```cpp
vm.set_reporter([&](const jz_report& report) {
  editor.mark(report.file, report.line, report.message);
  log(report.text); // All of it in one line
});
```

**Every problem is reported once**, where it happens. If a script calls you, you call another
script, and that one fails, you can still continue or stop with an error of your own.

`jz_script_error` explains why your function fails. Outside of one, it reports the message right
away.

## Stopping a script

A guard is called after a number of steps, again and again. A step is a call or a round of a loop.
Return `false` to stop the script:

```cpp
auto end = clock::now() + 100ms;
vm.set_guard(100'000, [&] { return clock::now() < end; });
```

This works for time limits, for a maximum number of steps, and for a stop button, with a
`std::atomic<bool>` that another thread sets. Your own functions aren't interrupted.

Counting the steps costs something even without a guard: between nothing and 7% in three small
benchmarks.

## Values

A program can now look into any value, for example to log or save it:

| C++ | C | Returns |
| --- | --- | --- |
| `value.kind()` | `jz_get_kind` | `JZ_KIND_INT`, `JZ_KIND_STRUCT` and so on |
| `value.type()` | `jz_get_type` | The name of a struct, enum or handle |
| `value.member()` | `jz_get_member` | The name of the enum member |
| `value.field_at(index)` | `jz_get_field_at` | The name and value of a field, until there are no more |
| `value.size()` | `jz_get_count` | The count of an array **or dictionary** |
| `value.entry(key)` | `jz_get_entry` | The value for a key |
| `value.entry_at(index)` | `jz_get_entry_at` | A key and its value, in order |
| `script.make(x)` | `jz_new_...` | A new value from a C++ one |

Names come as a `jz_name`, with the text and the id together.

Also new in C++:

- **A function can take the script that calls it**, as a `const jz::script&` before everything else.
  So `type_arg` doesn't need the machine in the lambda anymore:

  ```cpp
  vm.bind("typeName", [](const jz::script& script) {
    return std::string(script.type_arg(0)->text);
  });
  ```

- **`std::vector<std::pair<K, V>>`** is a dictionary that keeps its order.
- **`jz::bind(vm, name, function)`** works with a `jz_vm*`, which
  [native packages](native-packages.md) need.

## jz.h

`jz_id`, `jz_id_of`, `jz_id_of_text`, `jz_value` and the source functions stay as they are.

```c
#define JZ_VERSION "0.1.0"

typedef struct
{
  const char* text; /* Valid as long as the script */
  jz_id id;
} jz_name;

typedef struct jz_vm jz_vm;
typedef struct jz_script jz_script;

/* Machines. Every `release` can be NULL, and gets `user` at the end */

jz_vm* jz_vm_new(void);
void jz_vm_free(jz_vm* vm);

typedef bool (*jz_external_fn)(jz_script* script, const jz_value* args, size_t arg_count,
                               jz_value* result, void* user);

/* Doesn't release `user` when it fails, which is only without memory */
bool jz_vm_register(jz_vm* vm, const char* name, const char* type, jz_external_fn fn,
                    void* user, void (*release)(void* user));

typedef bool (*jz_loader_fn)(jz_source* source, const char* path, void* user);

void jz_vm_set_loader(jz_vm* vm, jz_loader_fn loader, void* user, void (*release)(void* user));

typedef enum
{
  JZ_REPORT_LOAD, /* The script has a mistake, or doesn't fit the host */
  JZ_REPORT_RUN,  /* It failed while it was running */
} jz_report_kind;

/* Valid until the reporter returns. New fields can follow at the end */
typedef struct
{
  jz_report_kind kind;
  const char* file;     /* NULL when it isn't known */
  uint32_t line;        /* From 1, or 0 when it isn't known */
  uint32_t column;      /* The same, and always 0 for JZ_REPORT_RUN */
  const char* function; /* The one that was running, or NULL */
  const char* message;
  const char* text; /* All of it in one line, as printed without a reporter */
} jz_report;

/* The reporter and the guard can't use the machine */
typedef void (*jz_reporter_fn)(const jz_report* report, void* user);

void jz_vm_set_reporter(jz_vm* vm, jz_reporter_fn reporter, void* user,
                        void (*release)(void* user));

typedef bool (*jz_guard_fn)(void* user);

void jz_vm_set_guard(jz_vm* vm, uint32_t steps, jz_guard_fn guard, void* user,
                     void (*release)(void* user));

/* Scripts. Loading returns NULL after reporting what is wrong */

jz_script* jz_script_load(jz_vm* vm, const char* path);
jz_script* jz_script_load_text(jz_vm* vm, const char* file, const char* text, size_t length);
jz_script* jz_script_retain(jz_script* script);
void jz_script_release(jz_script* script);

bool jz_script_run(jz_script* script);
bool jz_script_find(jz_script* script, const char* name, const char* type, jz_value* out);
bool jz_script_has_type(const jz_script* script, jz_id name);

/* Takes over the arguments, even when it fails. `out` can be NULL */
bool jz_call(jz_value function, jz_value* args, size_t arg_count, jz_value* out);

/* For a running `external` function */
void jz_script_error(jz_script* script, const char* fmt, ...);
bool jz_script_type_arg(const jz_script* script, size_t index, jz_name* out);

/* New values */

jz_value jz_null(void);
jz_value jz_bool(bool value);
jz_value jz_int(int32_t value);
jz_value jz_float(float value);

bool jz_new_string(const char* text, size_t length, jz_value* out);
bool jz_new_array(jz_value* out);
bool jz_new_dict(jz_value* out);
bool jz_new_struct(jz_script* script, jz_id name, jz_value* out);
bool jz_new_enum(jz_script* script, jz_id name, jz_id member, jz_value* out);
bool jz_new_handle(jz_script* script, jz_id name, void* pointer,
                   void (*release)(void* pointer), jz_value* out);
bool jz_new_shared_handle(jz_script* script, jz_id name, void* pointer, void* owner,
                          void (*release)(void* owner), jz_value* out);

/* These take over the value and the key, even when they fail */
bool jz_array_push(jz_value* array, jz_value value);
bool jz_dict_put(jz_value* dict, jz_value key, jz_value value);
bool jz_set_field(jz_value* target, jz_id field, jz_value value);

/* Reading. Results are borrowed */

typedef enum
{
  JZ_KIND_NONE, /* A struct that was released already */
  JZ_KIND_NULL,
  JZ_KIND_BOOL,
  JZ_KIND_INT,
  JZ_KIND_FLOAT,
  JZ_KIND_STRING,
  JZ_KIND_ARRAY,
  JZ_KIND_DICT,
  JZ_KIND_STRUCT,
  JZ_KIND_ENUM,
  JZ_KIND_HANDLE,
  JZ_KIND_FUNCTION,
} jz_kind;

jz_kind jz_get_kind(jz_value value);
bool jz_is_null(jz_value value);
bool jz_get_type(jz_value value, jz_name* out);
bool jz_get_bool(jz_value value, bool* out);
bool jz_get_int(jz_value value, int32_t* out);
bool jz_get_float(jz_value value, float* out);
bool jz_get_string(jz_value value, const char** text, size_t* length);
bool jz_get_handle(jz_value value, jz_id name, void** out);
bool jz_get_handle_owner(jz_value value, jz_id name, void** out);
bool jz_get_enum(jz_value value, jz_id name, jz_id* member);
bool jz_get_member(jz_value value, jz_name* out);
bool jz_get_field(jz_value value, jz_id field, jz_value* out);
bool jz_get_field_at(jz_value value, size_t index, jz_name* name, jz_value* out);
bool jz_get_count(jz_value value, size_t* out);
bool jz_get_item(jz_value array, size_t index, jz_value* out);
bool jz_get_entry(jz_value dict, jz_value key, jz_value* out);
bool jz_get_entry_at(jz_value dict, size_t index, jz_value* key, jz_value* out);

jz_value jz_retain(jz_value value);
void jz_release(jz_value value);

void jz_print_leaks(void);
```

What only `jazz` needs moves to `jz_tools.h`, because it prints to `stdout`:

```c
bool jz_print_ast(const char* text);
bool jz_print_bytecode(jz_vm* vm, const char* text); /* Works without the external functions */
```

## jz.hpp

`id`, `error`, `result`, `type_of`, `as_struct`, `as_handle`, `as_enum`, `field` and `member` stay
as they are. It still needs neither exceptions nor RTTI.

```cpp
namespace jz {

struct name
{
  const char* text;
  jz::id id;
};

/* `load` gets the script now, and both get it instead of the machine */
template <class T>
struct converter
{
  static constexpr const char* type = "float"; // Optional
  static bool load(jz_script* script, jz_value from, T& out);
  static bool save(jz_script* script, const T& from, jz_value* out);
};

class value
{
public:
  static value adopt(jz_script* script, jz_value raw);
  static value retain(jz_script* script, jz_value raw);
  jz_value get() const;
  jz_script* script() const;
  jz_value release() noexcept;

  jz_kind kind() const;
  bool is_null() const;
  template <class T> std::optional<T> as() const;
  std::optional<name> type() const;
  std::optional<name> member() const;
  std::optional<id> member(id enum_name) const;
  template <class T = value> std::optional<T> field(id name) const;
  std::optional<std::pair<name, value>> field_at(size_t index) const;
  std::optional<size_t> size() const;
  template <class T = value> std::optional<T> item(size_t index) const;
  template <class T = value, class K> std::optional<T> entry(K key) const;
  std::optional<std::pair<value, value>> entry_at(size_t index) const;
};

template <class R, class... Args>
class function<R(Args...)>
{
public:
  explicit operator bool() const;
  const value& get() const;
  std::optional<R> operator()(Args... args) const; // A bool for void
};

class script
{
public:
  static script adopt(jz_script* raw);
  explicit operator bool() const;
  jz_script* get() const;

  bool run() const;
  template <class S> function<S> find(const char* name) const;
  template <class T> std::optional<value> make(T from) const;
  std::optional<name> type_arg(size_t index) const;
};

template <class F> bool bind(jz_vm* vm, const char* name, F&& function);

class vm
{
public:
  explicit operator bool() const;
  jz_vm* get() const;

  template <class F> bool bind(const char* name, F&& function);
  template <class F> bool set_loader(F&& loader);     // optional<string>(string_view path)
  template <class F> bool set_reporter(F&& reporter); // void(const jz_report&)
  template <class F> bool set_guard(uint32_t steps, F&& guard); // bool()

  script load(const char* path);
  script load(const char* file, std::string_view text);
};

} // namespace jz
```

`load`, `find` and `make` are `[[nodiscard]]`. `bind` isn't, because a missing function is reported
on load anyway.

## What changes for programs

| Before | New |
| --- | --- |
| `jz::library library;`, `jz_init()` | Remove it |
| `jz_shutdown()` | `jz_print_leaks()` |
| `vm.exec(text)` | `vm.load("main.jz", text).run()` |
| `jz_vm_exec(vm, text)` | `jz_script_load_text`, `jz_script_run`, `jz_script_release` |
| `jz_exec(text)` | The same with your own machine |
| `jz_vm_register(vm, name, fn, user)` | `jz_vm_register(vm, name, type, fn, user, release)` |
| `jz_vm_set_loader(vm, fn, user)` | `jz_vm_set_loader(vm, fn, user, release)` |
| `jz_vm*` in an `external` function | `jz_script*` |
| `jz_vm_error` | `jz_script_error` |
| `jz_type_arg`, `jz_type_arg_name` | `jz_script_type_arg` |
| `vm.type_arg(0)`, `vm.type_arg_name(0)` | `script.type_arg(0)` |
| `value.member_name()`, `jz_get_member_name` | `value.member()`, `jz_get_member` |
| `jz_get_length`, `jz_get_entry_count` | `jz_get_count` |
| `jz_get_entry(dict, index, ...)` | `jz_get_entry_at(dict, index, ...)` |
| `jz_dump_ast`, `jz_vm_dump_bytecode` | `jz_print_ast`, `jz_print_bytecode` in `jz_tools.h` |

## How it works

- **A script owns its `jz_program`**, which `jz_vm_exec` used to free, and counts references. Each
  `jz_function` points back to its script, so `jz_call` only needs the function.
- **A `jz::value` holds a reference to the script** next to the `jz_value`. In C that isn't
  possible, because an array doesn't know which script its items come from.
- **The machine has a list of its scripts**, to detach them when it is freed. It also owns all
  registered functions. One that was replaced goes away with the last script that uses it.
- **Calls use the registers after the running function**, like callbacks of `map` do. After a
  failure, only the registers of that call are cleared.
- **Arguments are checked** against the declared types. That looks at every item of an array, but
  not into structs, so keep a big state in a struct.
- **The type of the host stays a text**, and is compared with the declared type while reading it. So
  it needs no memory, and doesn't have to know the types of the script.
- **The guard is a counter** in calls and in jumps backwards.

### Native packages

[That design](native-packages.md) has to change before it is built:

- `jz_call` and `jz::bind` come from here.
- Its functions get a `jz_script*`, and pass a type and `release` to `jz_vm_register`.
- `release` covers the state of a single function. For state that several share, `jz_vm_on_end`
  has to run when a script is unloaded, not when it ends.
- The table of functions can't change after the first release, so **this API has to come first**.

## Rejected ideas

| Idea | Why not |
| --- | --- |
| Keep the variables of a script between calls | Its functions can't use them |
| Values in C that keep their script loaded | They would need more than 8 bytes, and be slower everywhere |
| A machine that stays as long as its scripts | A lambda that owns a value would leak both |
| Refuse to replace a function that a script uses | One forgotten value would block the name |
| Borrow the arguments of `jz_call`, like in `external` functions | Every change of the state would copy it |
| Check C types by hand, as today | It's easy to forget, and fails in the middle of the script |
| A list of errors instead of a reporter | A running script can report many, and somebody has to clear it |
| Separate time limit, step limit and stop functions | A guard can do all of them |
| `jz::result` for calls | The error was reported already, so there is nothing left to say |
| Keep `exec` as a shortcut | `load(...).run()` is as short, and gives the script a name in errors |

## What was tested

The prototype has all of this, except that mistakes in the syntax and in imports still go to
`stderr` instead of the reporter, and that problems with `external` functions have no line yet.

- **The tests for C and C++**, changed to the new API: all 42 pass.
- **The scripts in `tests` and `examples`**: 102 of 106 pass. The other four have functions that
  nobody registers, see [the first decision](#decisions).
- **Everything new here**: calls, state, reloading, callbacks, failures inside of calls, the guard,
  and values that outlive the script and the machine.
- **Memory**: no errors or leaks with AddressSanitizer and UndefinedBehaviorSanitizer.
- **Speed**: a call from C++ takes 38 ns with an `int`, and 120 ns with the state moved in and out,
  no matter if its array has no items or 10,000.

Windows, macOS, the playground, threads and running out of memory weren't tested.

## Steps

Each step leaves Jazz working:

1. **Done:** loaded scripts, with `jz_script_run`, `jz_script_find`, `jz_call` and `jz_get_kind`.
   Missing functions are reported on load. `exec`, `jz_init` and `jz_shutdown` are gone.
2. **Done:** the reporter, for all problems. Mistakes in the syntax look like all others now.
3. **Done:** types for registered functions, and the check on load.
4. **Done:** the guard.
5. **Done:** kinds, names and fields of values, `jz_script_has_type` and `jz::bind`.
6. **Done:** function types without a result.
7. Update the design for native packages.
