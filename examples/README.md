# Learning Jazz

**Each example covers one topic**, and takes a minute or two. If you're new, go through them in order.
The **last three groups are whole programs** that put it all together.

The best place for that is the **[playground](https://vladbelousoff.github.io/jazz/)**, where you can
change and run them.

- **`// =>` shows what a line prints.** The tests check this, so you can trust it.
- **`// Wrong` comes before a line with a mistake.** Remove the `//` in front of that line, and see
  how Jazz explains it.

| Example | What you'll see |
| --- | --- |
| **The basics** | |
| [hello.jz](hello.jz) | Printing, and how these examples work |
| [variables.jz](variables.jz) | `let`, types, and new values |
| [blocks.jz](blocks.jz) | Where a variable ends |
| [numbers.jz](numbers.jz) | Math, `cast`, and the limits of 32 bits |
| [comparisons.jz](comparisons.jz) | `==`, `<`, `&&`, `\|\|` and `!` |
| [strings.jz](strings.jz) | Joining, characters, and escapes like `\n` |
| [formatting.jz](formatting.jz) | Values in a text, with `format` |
| [text.jz](text.jz) | Searching, splitting and replacing, and numbers from text |
| [conditions.jz](conditions.jz) | `if`, and `match` for several values |
| [loops.jz](loops.jz) | `for`, `while`, `break` and `continue` |
| [functions.jz](functions.jz) | Parameters, results and named arguments |
| [recursion.jz](recursion.jz) | Functions that call themselves |
| **Functions as values** | |
| [callbacks.jz](callbacks.jz) | Passing a function to another one |
| [closures.jz](closures.jz) | Functions that remember a variable |
| **Working with data** | |
| [arrays.jz](arrays.jz) | Items, and copies with a few changes |
| [array_methods.jz](array_methods.jz) | `map`, `filter`, `find` and others, instead of loops |
| [sorting.jz](sorting.jz) | `sort`, and your own order with `sortBy` |
| [dictionaries.jz](dictionaries.jz) | Finding a value by its key |
| [structs.jz](structs.jz) | Fields, defaults, and copies with a few changes |
| [methods.jz](methods.jz) | Functions that belong to a struct |
| [enums.jz](enums.jz) | One of several members, and `match` |
| [events.jz](events.jz) | Members that carry values |
| [optionals.jz](optionals.jz) | `?T`, `null` and `??` |
| [null_checks.jz](null_checks.jz) | What a check does to a type |
| [errors.jz](errors.jz) | Failing without exceptions, with `Result` |
| **Reusing code** | |
| [generics.jz](generics.jz) | One function for many types |
| [generic_enums.jz](generic_enums.jz) | One enum for many types |
| [traits.jz](traits.jz) | What a generic function can expect from a type |
| [imports.jz](imports.jz) | A script in several files, with [game.jz](game.jz) and the package [geometry](packages/geometry) |
| **Using the library** | |
| [output.jz](output.jz) | Printing without a new line, or to `stderr` |
| [input.jz](input.jz) | Questions with `prompt`, and lines with `input` |
| [arguments.jz](arguments.jz) | The arguments of a script |
| [json.jz](json.jz) | Values to JSON and back |
| [files.jz](files.jz) | Reading and writing text files |
| [directories.jz](directories.jz) | Listing and removing files, and paths on every system |
| [math.jz](math.jz) | `sqrt`, `min`, `sin` and the like, and functions for both `int` and `float` |
| [parsing.jz](parsing.jz) | Tokens and trees of Jazz code |
| **Talking to C and C++** | |
| [externals.jz](externals.jz) | Functions and types that come from your program |
| [dice.jz](dice.jz) | A package with a library, in [packages/random](packages/random). Not in the playground |
| **Games** | |
| [battle.jz](battle.jz) | Ada against a dragon, with a bit of everything |
| [adventure.jz](adventure.jz) | A text adventure that reads your commands |
| [save_game.jz](save_game.jz) | Saving as JSON, and loading what an older version has saved |
| **Algorithms** | |
| [life.jz](life.jz) | Conway's Game of Life |
| [mandelbrot.jz](mandelbrot.jz) | A fractal made of characters |
| [queens.jz](queens.jz) | Eight queens on a chess board, with a search that goes back |
| [maze.jz](maze.jz) | The shortest way through a maze |
| [routes.jz](routes.jz) | The shortest route between cities, with a generic heap |
| **Tools** | |
| [words.jz](words.jz) | Counting words, and a chart |
| [undo.jz](undo.jz) | A text editor with undo and redo |
| [calculator.jz](calculator.jz) | Formulas that Jazz reads and the script calculates |
| [robot.jz](robot.jz) | A tiny language with its own parser, which draws pictures |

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
