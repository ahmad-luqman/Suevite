# Debugging Lua scripts

The editor has a script debugger that speaks the [Debug Adapter Protocol](https://microsoft.github.io/debug-adapter-protocol/)
(DAP): breakpoints, stepping, the call stack, variables you can read and change, and a stop where a script error is raised.
VS Code uses it through a small extension, other editors through their own DAP support, and agents through
`scripts/dap_editor.py`. It works on the scripts of the game that plays in the editor. Exported games and the `suevite` CLI
have no debugger.

For errors after the fact and slow scripts, see [Errors and call stacks](ScriptingAPI.md#errors-and-call-stacks) and
[Finding slow scripts](ScriptingAPI.md#finding-slow-scripts).

## VS Code

Install the extension once. It is `Tools/suevite-lua-debugger.vsix` in a download; in the repository, build it first (needs
only Python):

```bash
python3 scripts/package_vscode.py          # writes build/suevite-lua-debugger.vsix
code --install-extension build/suevite-lua-debugger.vsix
```

Then:

1. Start the editor with your project, and open the project's folder in VS Code.
2. Click left of a line number in a `.lua` file to set a breakpoint.
3. Press F5 in that file, or use Run and Debug > **Attach to the Suevite editor**.
4. Press Play in the editor.

Attaching before or during Play both work, and the debugger stays attached from one play to the next. To keep the
configuration, or to use another port, put it into `.vscode/launch.json`:

```json
{
  "version": "0.2.0",
  "configurations": [
    { "type": "suevite", "request": "attach", "name": "Attach to the Suevite editor", "port": 7421 }
  ]
}
```

## What it does

- **Breakpoints** move to the next line with code. Right-click for a condition (`self.Health < 10`), a hit count (`5` stops the
  fifth time; `>5`, `>=5`, `<5`, `<=5` and `%5`, every fifth time, work too) or a log message (`health is {self.Health}`),
  which prints instead of stopping. A condition that fails stops and says why.
- **Script errors** stops where an error is raised that no `pcall` catches, before the call stack is gone. It is on by default
  in VS Code (Breakpoints > Script errors).
- **Stepping** over and out ends with the callback: after the last line of `OnUpdate` the game goes on. Stepping into then
  stops at the next Lua line that runs, whichever script it is in. Stepping over `Wait` stops when the coroutine goes on.
- **Pause** stops at the next Lua line, also inside a loop that never ends.
- **Variables** shows locals, upvalues and globals, and changes them. Expressions in Watch, on hover and in the Debug Console
  see the variables of the selected frame, and may assign (`self.Health = 100`) and call functions. Breakpoints do not stop in
  code that an expression runs, and an expression that never returns is ended.

While a script is stopped, the whole editor waits with it: it does not redraw or take input, its title says so, and
automation commands fail with `a script is stopped in the script debugger`. Closing the editor's window works. When the
debugger disconnects, the script goes on. Stopped time does not count for the
[instruction limit](ScriptingAPI.md#scripts-that-never-return) or the profiler, and the game's clock moves on by at most 0.1
seconds. A network session is different: the other players do not wait, and drop you after their timeout.

Scripts run slower while a debugger is attached, as it looks at every line. Nothing is slower when none is.

## Agents and shells

`scripts/dap_editor.py --lines` attaches, takes one JSON object per line and prints every message of the debugger as a line:

```bash
(echo '{"command": "setBreakpoints", "arguments": {"source": {"path": "Assets/Scripts/Player.lua"}, "breakpoints": [{"line": 12, "condition": "self.Health < 10"}]}}'
 echo '{"wait": "stopped", "timeout": 30}'
 echo '{"command": "stackTrace", "arguments": {"threadId": 1}}'
 echo '{"command": "evaluate", "arguments": {"frameId": 1, "expression": "self.Health"}}') | python3 scripts/dap_editor.py --lines
```

A request is a DAP request without `seq` and `type`. Paths may be the project's (`Assets/...`) or absolute. `wait` reads on
only when the event has come. At the end of the input the script detaches and the game goes on, so everything about one stop
goes into one run, or into a process whose input stays open. It exits with 1 when a request failed or a wait ran out. The top
frame's ID is 1 and the thread's is always 1. `{"command": "setExceptionBreakpoints", "arguments": {"filters": ["uncaught"]}}`
stops at errors.

Use a second connection for automation commands such as `play.start`. A `play.step` during which a script stops answers when
the script has gone on. Often no debugger is needed: `lua.exec` reads state between frames, and errors carry their call stack.

## Other editors

Editors that start a debug adapter as a program (Neovim's nvim-dap, Emacs, Helix) run `scripts/dap_editor.py`, which adds the
access token. For nvim-dap:

```lua
local dap = require("dap")
dap.adapters.suevite = { type = "executable", command = "python3", args = { "/path/to/scripts/dap_editor.py", "--port", "7421" } }
dap.configurations.lua = { { type = "suevite", request = "attach", name = "Attach to the Suevite editor" } }
```

A client of its own connects to the port and puts the token into the arguments of `attach`, as `token`. Supported requests:
`initialize`, `attach`, `configurationDone`, `setBreakpoints`, `breakpointLocations`, `setExceptionBreakpoints` (filter
`uncaught`), `exceptionInfo`, `threads`, `stackTrace`, `scopes`, `variables`, `setVariable`, `evaluate` (only while stopped),
`continue`, `next`, `stepIn`, `stepOut`, `pause` and `disconnect`. There is no `launch`: the editor must be running.

## Port and access

The debugger listens on `127.0.0.1`, on the automation port + 1: 7421 unless the editor runs with `--port`. `--debug-port N`
sets it, `--debug-port 0` turns it off, and so does `--no-server`. The Help menu shows the port. If another program has it, the
editor starts without a debugger and says so in the console. One client at a time is served; others are turned away.

A client that has attached runs Lua in the editor, so `attach` needs an access token, new at every start, from
`SueviteEditor/Automation/<port>.token` in your user data folder. It works as the
[automation server's](MCP.md#the-access-token), which has a token and a file of its own.
