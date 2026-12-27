"""The script debugger of a running editor through scripts/dap_editor.py, as an agent and as an editor's DAP client use it."""
import json
from pathlib import Path
import socket
import subprocess
import sys
import time

SCRIPT = """local Debugged = {}
function Debugged:OnUpdate()
	self.Count = (self.Count or 0) + 1
	Counted = self.Count
end
return Debugged
"""
PATH = "Assets/Debugged.lua"


def check_debugger(call, require, port, env):
    adapter = [sys.executable, "-B", str(Path(__file__).resolve().parents[2] / "scripts" / "dap_editor.py"), "--port", str(port + 1)]
    call("scene.new", {"empty": True})
    call("asset.write", {"path": PATH, "content": SCRIPT})
    entity = call("entity.create", {"name": "Debugged"})["id"]
    call("component.set", {"entity": entity, "component": "Script", "data": {"Script": PATH}})
    call("play.start")

    process = subprocess.Popen(adapter + ["--lines"], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, env=env)
    try:
        def send(**message):
            process.stdin.write(json.dumps(message) + "\n")
            process.stdin.flush()

        def answer(command, arguments):
            send(command=command, arguments=arguments)
            while (message := json.loads(process.stdout.readline())).get("command") != command:
                pass
            require(message["success"], f"{command}: {message}")
            return message["body"]

        placed = answer("setBreakpoints", {"source": {"path": PATH}, "breakpoints": [{"line": 4, "condition": "self.Count > 5"}]})
        require(placed["breakpoints"][0]["verified"], f"the breakpoint was not placed: {placed}")
        send(wait="stopped")
        while json.loads(process.stdout.readline()).get("event") != "stopped":
            pass
        count = answer("evaluate", {"frameId": 1, "expression": "self.Count"})["result"]
        require(int(count) > 5, f"stopped with {count}")
        # The editor waits with its script; a request says so instead of waiting too, and goes through afterwards.
        call("scene.info", error="stopped in the script debugger")
        require(answer("evaluate", {"frameId": 1, "expression": "self.Count"})["result"] == count, "the game went on during a stop")
        answer("setBreakpoints", {"source": {"path": PATH}, "breakpoints": []})
        # A wait ends on time although messages keep coming.
        answer("setBreakpoints", {"source": {"path": PATH}, "breakpoints": [{"line": 4, "logMessage": "{self.Count}"}]})
        answer("continue", {"threadId": 1})
        started = time.monotonic()
        send(wait="stopped", timeout=1)
        while "error" not in json.loads(process.stdout.readline()):
            require(time.monotonic() - started < 15, "events kept a wait from timing out")
        out, errors = process.communicate(timeout=30)
        # 1 for the wait that ran out.
        require(process.returncode == 1 and not errors, f"dap_editor.py failed: {out}{errors}")
    finally:
        process.kill()
        process.wait()
    deadline = time.monotonic() + 10
    while int(call("lua.exec", {"code": "Counted"})["result"]) <= int(count):
        require(time.monotonic() < deadline, "the game did not go on after the debugger left")
        time.sleep(0.05)
    call("play.stop")

    # As a DAP adapter on stdio, it adds the token; without one the editor lets nobody in.
    def frame(message):
        data = json.dumps(message).encode()
        return b"Content-Length: %d\r\n\r\n%s" % (len(data), data)

    requests = [{"seq": index + 1, "type": "request", "command": command, "arguments": {}} for index, command in enumerate(("initialize", "attach", "threads", "disconnect"))]
    client = subprocess.Popen(adapter, stdin=subprocess.PIPE, stdout=subprocess.PIPE, env=env)
    try:
        client.stdin.write(b"".join(map(frame, requests)))
        client.stdin.flush()
        # The editor closes after the goodbye, which ends the adapter although its input is still open.
        replies = client.stdout.read()
        require(client.wait(timeout=30) == 0 and replies.count(b'"success": true') == 4 and b'"initialized"' in replies, f"the stdio adapter failed: {replies}")
    finally:
        client.kill()
        client.wait()
    with socket.create_connection(("127.0.0.1", port + 1), timeout=30) as intruder:
        intruder.sendall(frame(requests[1]) + frame(requests[2]))
        replies = intruder.makefile("rb").read()
    require(replies.count(b"Content-Length") == 1 and b"access token" in replies, f"the script debugger answered a client without the token: {replies}")
