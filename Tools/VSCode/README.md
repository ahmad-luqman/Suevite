# Suevite Lua Debugger

Debugs the Lua scripts of a game playing in the Suevite editor: breakpoints (with conditions, hit counts and log
messages), stepping, the call stack, variables you can change, expressions, and a stop where a script error is raised.

1. Start the Suevite editor with your project and open the project's folder in VS Code.
2. Set breakpoints in your `.lua` files.
3. Run and Debug > **Attach to the Suevite editor** (or F5 in a Lua file), then press Play in the editor.

`port` in the launch configuration is the script debugger's port, which the editor's Help menu shows (7421 unless the
editor was started with `--port` or `--debug-port`). Everything else is in `Docs/Debugging.md` of the Suevite repository.
