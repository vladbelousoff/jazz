# Learning Jazz

Each example covers one topic. If you're new, go through them in order, and **read them in an
editor**, because many don't print anything. All but the last are also in the
[playground](https://vladbelousoff.github.io/jazz/), where you can change and run them.

| | Example | What you'll see |
| --- | --- | --- |
| | **The basics** | |
| 1 | [hello.jz](hello.jz) | Printing text |
| 2 | [variables.jz](variables.jz) | Declaring variables with `let`, and changing them |
| 3 | [operators.jz](operators.jz) | Math, comparisons and `cast` |
| 4 | [strings.jz](strings.jz) | Joining, formatting, single characters, escapes like `\n` |
| 5 | [control_flow.jz](control_flow.jz) | `if`, `for` and `while` |
| 6 | [functions.jz](functions.jz) | Functions, named arguments and closures |
| | **Working with data** | |
| 7 | [structs.jz](structs.jz) | Fields, methods, and copies with a few changes |
| 8 | [enums.jz](enums.jz) | `match`, and members that carry values |
| 9 | [collections.jz](collections.jz) | Arrays and dictionaries |
| 10 | [builtins.jz](builtins.jz) | `filter`, `map`, `range` and friends, and JSON |
| 11 | [optionals.jz](optionals.jz) | `?T`, `null`, `??`, and what a null check does to a type |
| 12 | [input.jz](input.jz) | Asking questions with `prompt`, reading lines with `input` |
| | **Reusing code** | |
| 13 | [generics.jz](generics.jz) | One function for many types |
| 14 | [traits.jz](traits.jz) | Shared behavior, and limits for generic functions |
| 15 | [imports.jz](imports.jz) | A script in several files, with [game.jz](game.jz) and [game/math.jz](game/math.jz) |
| | **Using the library** | |
| 16 | [files.jz](files.jz) | Reading and writing files, listing directories |
| 17 | [arguments.jz](arguments.jz) | Script arguments, and printing to `stderr` |
| 18 | [parsing.jz](parsing.jz) | Tokens and syntax trees of Jazz code |
| | **Talking to a host program** | |
| 19 | [externals.jz](externals.jz) | Functions and types that come from your program |
| 20 | [expressions.jz](expressions.jz) | Most of the above combined. Needs a program with `loadPlayer`, so it won't run on its own |

## Imports and packages

**Imports start in the directory you run `jazz` from**, not next to the script. `imports.jz`
and `parsing.jz` load other files, so run them from here:

```sh
cd examples
../build/jazz imports.jz
```

A `package` line gives the names in a file a prefix, and several files can share one. Only
what you **`export`** is visible to other files:

```
package game;

export struct Player { hp: int }
export isAlive(player: Player) -> bool { return check(player.hp); }

check(hp: int) -> bool { return hp > 0; } // Private
```

After `import game;`, both `Player` and `game.Player` work. Your own file and package win over
imported ones. If two imported packages have a `Player`, you have to write the package.

Good to know:

- **Import what you use**, in every file. You don't get the imports of the files you import.
- **A file runs once**, no matter how many others import it.
- **Variables stay in their file.** You can't export them, and functions can't see the global
  ones. Only closures can, and they get a copy. Pass an argument instead, or export a function
  like `maxHp() -> int { return 100; }`.
- **Builtins are taken.** `map` needs no import, but you can't reuse its name.
- **Names are ASCII letters, digits and `_`**, including the files and directories you import.

Ready to use Jazz in your own program? Continue with the
[embedding guide](../docs/embedding.md).
