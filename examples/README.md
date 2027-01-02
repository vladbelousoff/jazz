# Learning Jazz

Each example covers one topic. If you're new, go through them in order. The best place for that
is the **[playground](https://vladbelousoff.github.io/jazz/)**, where you can change and run them.

- **`// =>` shows what a line prints.** The tests check this, so you can trust it.
- **`// Wrong` comes before a line with a mistake.** Remove the `//` in front of that line, and see
  how Jazz explains it.

| | Example | What you'll see |
| --- | --- | --- |
| | **The basics** | |
| 1 | [hello.jz](hello.jz) | Printing, and how these examples work |
| 2 | [variables.jz](variables.jz) | `let`, types, and blocks |
| 3 | [operators.jz](operators.jz) | Math, comparisons, logic and `cast` |
| 4 | [strings.jz](strings.jz) | Joining, formatting, splitting, numbers from text, escapes like `\n` |
| 5 | [control_flow.jz](control_flow.jz) | `if`, `for` and `while` |
| 6 | [functions.jz](functions.jz) | Parameters, results, named arguments and recursion |
| 7 | [closures.jz](closures.jz) | Functions as values, and functions without a name |
| | **Working with data** | |
| 8 | [collections.jz](collections.jz) | Arrays and dictionaries, and loops over both |
| 9 | [structs.jz](structs.jz) | Fields, methods, and copies with a few changes |
| 10 | [builtins.jz](builtins.jz) | `map`, `filter`, `sort` and other methods of arrays, instead of loops |
| 11 | [enums.jz](enums.jz) | `match`, and members that carry values |
| 12 | [optionals.jz](optionals.jz) | `?T`, `null`, `??`, and what a null check does to a type |
| 13 | [errors.jz](errors.jz) | Failing without exceptions, with `Result` |
| | **Reusing code** | |
| 14 | [generics.jz](generics.jz) | One function or enum for many types |
| 15 | [traits.jz](traits.jz) | What a generic function can expect from a type |
| 16 | [imports.jz](imports.jz) | A script in several files, with [game.jz](game.jz) and the package [geometry](packages/geometry) |
| | **Using the library** | |
| 17 | [output.jz](output.jz) | `print`, `stderr`, and JSON in both directions |
| 18 | [input.jz](input.jz) | Questions with `prompt`, and lines with `input` |
| 19 | [arguments.jz](arguments.jz) | The arguments of a script |
| 20 | [files.jz](files.jz) | Reading and writing files, listing directories |
| 21 | [math.jz](math.jz) | `sqrt`, `min`, `sin` and the like, and functions for both `int` and `float` |
| 22 | [parsing.jz](parsing.jz) | A calculator that lets Jazz read the formulas |
| | **Talking to C and C++** | |
| 23 | [externals.jz](externals.jz) | Functions and types that come from your program |
| 24 | [dice.jz](dice.jz) | A package with a library, in [packages/random](packages/random). Not in the playground |
| | **Putting it together** | |
| 25 | [battle.jz](battle.jz) | Ada against a dragon, with a bit of everything |
| 26 | [life.jz](life.jz) | Conway's Game of Life |

## Imports and packages

**Imports start next to the script you run**, also those in other files. So this works from
everywhere:

```sh
build/jazz examples/imports.jz
```

Only imports work like that. Paths that a script gives to `fs` or `syntax` start in the directory you
run `jazz` from.

Only what you **`export`** is visible to other files:

```
export struct Player { hp: int }
export isAlive(player: Player) -> bool { return check(player.hp); }

check(hp: int) -> bool { return hp > 0; } // Private
```

**Files next to your script share their names**, so only one of them can export a `Player`.

**A package has names of its own.** It is a directory in `packages` with a `jazz.json` that lists its
files:

```json
{
  "name": "geometry",
  "version": "1.0.0",
  "files": ["vectors.jz", "circles.jz"]
}
```

`import geometry;` gives you all of them. Then both `Vec2` and `geometry.Vec2` work. Your own names win
over those of a package. If two packages have a `Vec2`, you have to write the package. Read more in
[Native packages](../docs/native-packages.md).

Good to know:

- **Imports are at the top of a file.**
- **Import what you use**, in every file. You don't get the packages that other files import.
- **A file runs once**, no matter how many others import it.
- **Variables stay in their file.** You can't export them, and functions can't see the global
  ones. Only closures can, and they get a copy. Pass an argument instead, or export a function
  like `maxHp() -> int { return 100; }`.
- **Builtins are taken.** `print` needs no import, but you can't reuse its name.
- **Names are ASCII letters, digits and `_`**, including the files and directories you import.

Ready to use Jazz in your own program? Continue with the
[embedding guide](../docs/embedding.md).
