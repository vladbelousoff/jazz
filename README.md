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

Hosts implement `external` functions and register them before running a script.
See [jz.h](include/jz.h) for the whole interface.

```c
static bool
play_sound(jz_vm* vm, const jz_value* args, size_t arg_count,
           jz_value* result, void* user)
{
  const char* name;
  return arg_count == 1 && jz_get_string(args[0], &name, NULL);
}

jz_vm_register(vm, "playSound", play_sound, NULL);
jz_vm_exec(vm, "external playSound(name: string); playSound(\"jump\");");
```
