# Debugging

Stop a script at any line, look at its variables, and go on step by step, **from your editor and even
from another computer**. Jazz speaks the
[Debug Adapter Protocol](https://microsoft.github.io/debug-adapter-protocol/), like Visual Studio
Code, Neovim, Zed, Emacs and many others.

**1. Start the script with a port:**

```sh
jazz --debug 25299 game.jz
```

It waits until your editor is there, so you don't miss anything.

**2. Attach your editor:**

| Editor | What to do |
| --- | --- |
| Visual Studio Code | [Install the extension](#visual-studio-code), and press F5 |
| Neovim | [Configure nvim-dap](#neovim) |
| Another one | [Connect it to the port](#other-editors) |
| Any, on another computer | [Read this first](#on-another-computer) |
| None | [Use the playground](#in-the-playground) |

## What you can do

- **Breakpoints** on any line. Without a statement there, the next one counts.
- **Steps** over, into and out of functions, also into callbacks like the one of `map`.
- **Variables** of every function that is running, and the ones of the file.
- **Expressions** like `player.items[0].name`, when you hover or watch. Nothing else is evaluated.
- **Errors stop the script** where they happen, before the variables are gone. Turn off
  "Runtime errors" in your editor if you don't want that.
- **Pause** a script that hangs. That has to wait while it reads input or runs a function of the host.

What the script prints shows up in your editor too. When you disconnect, the script just goes on.

Two things can look odd:

- **`(moved)`** is a variable whose new value is being computed right now.
- **`return f(x);` replaces the function** with `f`, so that one isn't in the call stack anymore.

## Visual Studio Code

Run "Developer: Install Extension from Location..." from the command palette, and pick
[editors/vscode](../editors/vscode). It also colors your scripts. Then add this to `.vscode/launch.json`:

```json
{
  "version": "0.2.0",
  "configurations": [
    { "type": "jazz", "request": "attach", "name": "Attach to Jazz", "port": 25299 }
  ]
}
```

## Neovim

With [nvim-dap](https://github.com/mfussenegger/nvim-dap):

```lua
vim.filetype.add({ extension = { jz = "jazz" } })

local dap = require("dap")
dap.adapters.jazz = function(callback, config)
  callback({ type = "server", host = config.host or "127.0.0.1", port = config.port })
end
dap.configurations.jazz = {
  { type = "jazz", request = "attach", name = "Attach to Jazz", port = 25299 },
}
```

## Other editors

Connect to the port over TCP, and send `attach`, not `launch`. These arguments are optional:

| Argument | What it does |
| --- | --- |
| `stopOnEntry` | Stops before the first statement |
| `localRoot` | The directory with your scripts [on your computer](#on-another-computer) |
| `remoteRoot` | The same directory where the script runs. By default, it's where you started `jazz` |

## In the playground

The [playground](https://vladbelousoff.github.io/jazz/) has a debugger too, with nothing to install.
**Click the line numbers where it should stop, and then "Debug".** Without any, it stops at the
first line.

| Key | What it does |
| --- | --- |
| `Ctrl+Shift+Enter` | Starts debugging |
| `F9` | Sets or removes a breakpoint |
| `F8` | Goes on, or pauses |
| `F10` | Runs this line |
| `F11`, `Shift+F11` | Goes into a function, or out of it |

It needs a browser with JavaScript Promise Integration, like a current Chrome or Edge. Running
scripts works in the others too.

## On another computer

**Everyone who can reach the port can read and stop your script**, because there is no password and no
encryption. That's why only your own computer can connect by default. Keep it like that, and use
SSH to get there:

```sh
ssh -L 25299:127.0.0.1:25299 server
```

Then attach as if the script ran on your computer. In a network that you trust, you can open the port
instead, and set `host` in your editor:

```sh
jazz --debug 0.0.0.0:25299 game.jz
```

**If the files are in another directory there**, tell your editor where you have them:

```json
"localRoot": "${workspaceFolder}",
"remoteRoot": "/srv/game"
```

## In your program

This works for [embedded scripts](embedding.md) too. Call it before you load them:

```cpp
jz::vm vm;
vm.debug("25299");
jz::script script = vm.load("scripts/game.jz");
vm.wait_for_debugger(); // Leave this out to attach later
```

In C, these are `jz_vm_debug` and `jz_vm_wait_for_debugger`.

- **Don't ship it turned on.** Scripts run slower, and a stop also stops the thread of your program.
- **Editors are only heard while a script runs.** One that attaches in between waits for the next call.
- **A [guard](embedding.md#endless-scripts) with a time limit** also counts the time at a breakpoint.
- **Breakpoints need the real files.** If your loader gets the text from somewhere else, pass a path to
  `jz_script_load_text` that your editor knows.
