# Learn Jazz by example

Each file is short and covers one topic. **New to Jazz? Read them from top to
bottom.** Most only show syntax and print nothing, so open them in an editor.

## 1. The basics

| Example | What you learn |
| --- | --- |
| [hello.jz](hello.jz) | Printing text |
| [variables.jz](variables.jz) | `let`, and changing a variable |
| [operators.jz](operators.jz) | Math, strings, comparisons and `cast` |
| [control_flow.jz](control_flow.jz) | `if`, `for` and `while` |
| [functions.jz](functions.jz) | Functions, named arguments and closures |

## 2. Your data

| Example | What you learn |
| --- | --- |
| [structs.jz](structs.jz) | Fields, methods, and copies with changes |
| [enums.jz](enums.jz) | Members with values, and `match` |
| [collections.jz](collections.jz) | Arrays and dictionaries |
| [optionals.jz](optionals.jz) | `?T`, `null`, `??` and null checks |

## 3. Reusable code

| Example | What you learn |
| --- | --- |
| [generics.jz](generics.jz) | One function for many types |
| [traits.jz](traits.jz) | Shared behavior, and limits for generic types |
| [imports.jz](imports.jz) | Splitting a script into files, here [game.jz](game.jz) and [game/math.jz](game/math.jz) |

## 4. Working with the game

| Example | What you learn |
| --- | --- |
| [externals.jz](externals.jz) | Using functions and types of the game |
| [expressions.jz](expressions.jz) | Everything combined. **Needs a game** that implements `loadPlayer` |

## Running imports.jz

Import paths start in the **directory you run `jazz` from**, so go there first:

```sh
cd examples
../build/jazz imports.jz
```

All imported files share **one namespace**, and each file runs **only once**.

**Next:** [embed Jazz in your game](../docs/embedding.md).
