# Learning Jazz

These examples are short, and each one covers a single topic. If you're new to Jazz, read
them in order. Open them in an editor rather than just running them, because many only show
syntax and don't print anything.

## The basics

1. [hello.jz](hello.jz) prints some text.
2. [variables.jz](variables.jz) declares variables with `let` and changes them.
3. [operators.jz](operators.jz) covers math, comparisons and `cast`.
4. [strings.jz](strings.jz) joins and formats strings, picks out single characters, and
   shows escapes like `\n`.
5. [control_flow.jz](control_flow.jz) has `if`, `for` and `while`.
6. [functions.jz](functions.jz) covers functions, named arguments and closures.

## Working with data

7. [structs.jz](structs.jz) shows fields, methods, and how to copy a struct with a few
   changes.
8. [enums.jz](enums.jz) covers `match`, and enum members that carry values.
9. [collections.jz](collections.jz) has arrays and dictionaries.
10. [builtins.jz](builtins.jz) uses built-in functions like `filter`, `map` and `range`, and
    prints JSON.
11. [optionals.jz](optionals.jz) explains `?T`, `null` and `??`, and what a null check does
    to a type.
12. [input.jz](input.jz) asks questions with `prompt`, and reads lines with `input` until
    there are no more.

## Reusing code

13. [generics.jz](generics.jz) writes one function for many types.
14. [traits.jz](traits.jz) shares behavior between types, and limits what a generic function
    accepts.
15. [imports.jz](imports.jz) splits a script into several files. It uses [game.jz](game.jz)
    and [game/math.jz](game/math.jz).

## Using the library

16. [files.jz](files.jz) reads and writes files, and lists directories.
17. [arguments.jz](arguments.jz) reads the arguments of a script and prints to `stderr`.
18. [parsing.jz](parsing.jz) looks at the tokens and syntax trees of Jazz code.

## Talking to the host program

19. [externals.jz](externals.jz) declares functions and types that come from the program
    Jazz is embedded in.
20. [expressions.jz](expressions.jz) combines most of the above in longer expressions. It
    won't run on its own, because it needs a program that implements `loadPlayer`.

## Imports and packages

Import paths start in the directory you run `jazz` from, not in the one the script is in.
`imports.jz` and `parsing.jz` both load other files, so run them from this directory:

```sh
cd examples
../build/jazz imports.jz
```

A file runs only once, no matter how many other files import it.

To put the names of a file into a namespace, start it with a `package` line. Several files
can share a package, and files without that line all share one that has no name.

Names can only have ASCII letters, digits and `_`. That goes for packages too, and for the
files and directories in an import.

Other files can only use what you mark with `export`. Everything else is private to its
file, so two files can each have their own `helper`.

```
export struct Player { hp: int }
export isAlive(player: Player) -> bool { return check(player.hp); }

check(hp: int) -> bool { return hp > 0; } // Private
```

After importing this, you can write `Player` or `game.Player`. The short form looks in your
own file and package first, and then in the packages you import. If two of the imported
packages have a `Player`, Jazz asks you to write the package. The long form always means the
one in `game`.

Variables can't be exported. The ones outside of functions are global variables, and only
the code of the same file that is outside of functions too can use them. That includes
blocks like `if` and `for`, and closures, which get a copy. Functions and the defaults of
fields can't use them. Pass the value as an argument instead, or write a function that
returns it:

```
export maxHp() -> int { return 100; }
```

Every file has to import what it uses, including library packages like `json`. It doesn't
get the imports of the files it imports. Builtins like `map` need no import, but that also
means you can't use their names for your own things.

Once you know your way around the language, the [embedding guide](../docs/embedding.md)
explains how to use it in your own program.
