# Learn Jazz by example

Each file is short and covers one topic. **New to Jazz? Read them from top to
bottom.** Most only show syntax and print nothing, so open them in an editor.

## 1. The basics

| Example | What you learn |
| --- | --- |
| [hello.jz](hello.jz) | Printing text |
| [variables.jz](variables.jz) | `let`, and changing a variable |
| [operators.jz](operators.jz) | Math, comparisons and `cast` |
| [strings.jz](strings.jz) | Joining, `format`, single characters, and special ones like `\n` |
| [control_flow.jz](control_flow.jz) | `if`, `for` and `while` |
| [functions.jz](functions.jz) | Functions, named arguments and closures |

## 2. Your data

| Example | What you learn |
| --- | --- |
| [structs.jz](structs.jz) | Fields, methods, and copies with changes |
| [enums.jz](enums.jz) | Members with values, and `match` |
| [collections.jz](collections.jz) | Arrays and dictionaries |
| [builtins.jz](builtins.jz) | `filter`, `map`, `range` and more, and `import json;` |
| [optionals.jz](optionals.jz) | `?T`, `null`, `??` and null checks |

## 3. Reusable code

| Example | What you learn |
| --- | --- |
| [generics.jz](generics.jz) | One function for many types |
| [traits.jz](traits.jz) | Shared behavior, and limits for generic types |
| [imports.jz](imports.jz) | Splitting a script into files and packages, here [game.jz](game.jz) and [game/math.jz](game/math.jz) |

## 4. Tools

| Example | What you learn |
| --- | --- |
| [files.jz](files.jz) | Reading and writing files, and listing directories, with `import files;` |
| [arguments.jz](arguments.jz) | What follows the script on the command line, and `stderr`, with `import process;` |
| [parsing.jz](parsing.jz) | Tokens and syntax trees of Jazz code, with `import syntax;` |

## 5. Working with the game

| Example | What you learn |
| --- | --- |
| [externals.jz](externals.jz) | Using functions and types of the game |
| [expressions.jz](expressions.jz) | Everything combined. **Needs a game** that implements `loadPlayer` |

## Running imports.jz and parsing.jz

Paths start in the **directory you run `jazz` from**, so go there first:

```sh
cd examples
../build/jazz imports.jz
```

Each file runs **only once**, even if many files import it.

## Packages

Start a file with `package game;` to put **its names into a namespace**. Several
files can share one.

**Only names with `export` can be used in other files.** Everything else is private to
its file, so two files can both have a `helper`.

```
export let maxHp = 100;
export struct Player { hp: int }
export isAlive(player: Player) -> bool { return check(player.hp); }

check(hp: int) -> bool { return hp > 0; } // Private
```

| You write | You get |
| --- | --- |
| `Player` | The one of **your own file or package**, or else of a package you import |
| `game.Player` | Always the one of `game` |

- **Every file imports what it uses**, also the library, like `json`. The imports of other
  files don't count.
- **Two imports with the same name?** Jazz asks you to write the package.
- **Builtins like `map` are always there**, so nothing else can use their names.
- **No `package` line?** Those files share one namespace without a name.

**Next:** [embed Jazz in your game](../docs/embedding.md).
