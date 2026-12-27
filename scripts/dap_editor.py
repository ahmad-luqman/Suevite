#!/usr/bin/env python3
"""Connect a debugger client to the script debugger of a running SueviteEditor.

As it is, this is a Debug Adapter Protocol adapter on stdin and stdout, for editors that start one as a program
(Neovim, Emacs, Helix, ...); it adds the editor's access token to the `attach` request.

With --lines it is for shells and agents: it attaches by itself, takes one JSON object per line and prints every message
of the editor as a line. A line is a request, {"command": "...", "arguments": {...}}, answered before the next line is
read, or {"wait": "stopped", "timeout": 30}, which reads no further until that event has come (one that came since the last
wait counts). Paths are the project's. At the end of the input it detaches, and a stopped script goes on:

    (echo '{"command": "setBreakpoints", "arguments": {"source": {"path": "Assets/Scripts/Player.lua"}, "breakpoints": [{"line": 12}]}}'
     echo '{"command": "configurationDone"}'
     echo '{"wait": "stopped"}'
     echo '{"command": "stackTrace", "arguments": {"threadId": 1}}'
     echo '{"command": "evaluate", "arguments": {"frameId": 1, "expression": "self.Speed"}}') | python3 scripts/dap_editor.py --lines

It exits with 1 when a request failed, a wait timed out or the connection was lost.
"""
import argparse
import json
import os
import queue
import socket
import sys
import threading
import time

from mcp_editor import user_data_directory


def read_token(port):
    file = user_data_directory() / "SueviteEditor" / "Automation" / f"{port}.token"
    try:
        return file.read_text(encoding="utf-8").strip()
    except OSError as error:
        raise OSError(f"cannot read the access token of an editor's script debugger: {error}. Is the editor running (its Help menu shows the port), as this user?") from error


def read_message(stream):
    """The next message of a stream, or None at its end."""
    length = None
    while line := stream.readline():
        name, _, value = line.decode("ascii", "replace").partition(":")
        if name.lower() == "content-length":
            length = int(value)
        elif not line.strip():
            if length is None:
                raise ValueError("a message has no Content-Length")
            data = stream.read(length)
            return json.loads(data) if len(data) == length else None
    return None


def write_message(stream, message):
    data = json.dumps(message).encode()
    stream.write(b"Content-Length: %d\r\n\r\n%s" % (len(data), data))
    stream.flush()


def bridge(connection, stream, port):
    def send():
        try:
            while (message := read_message(sys.stdin.buffer)) is not None:
                if message.get("command") == "attach":
                    message["arguments"] = {**(message.get("arguments") or {}), "token": read_token(port)}
                write_message(stream, message)
        except (OSError, ValueError) as error:
            print(f"suevite script debugger: {error}", file=sys.stderr)
        # The client is gone, which the editor learns from the connection.
        try:
            connection.shutdown(socket.SHUT_RDWR)
        except OSError:
            pass  # The editor closed it first.

    threading.Thread(target=send, daemon=True).start()
    while (message := read_message(stream)) is not None:
        write_message(sys.stdout.buffer, message)
    # The editor closed the connection. The thread still waits for input, which an ordinary exit of Python would trip over.
    os._exit(0)


class Lines:
    """The --lines client."""

    def __init__(self, stream, port):
        self.stream = stream
        self.sequence = 0
        self.incoming = queue.Queue()
        self.events = []
        self.failed = False
        threading.Thread(target=self.receive, daemon=True).start()
        self.request("initialize", {"adapterID": "suevite", "clientID": "dap_editor"}, show=False)
        self.request("attach", {"token": read_token(port)}, show=False)
        if self.failed:
            raise OSError("cannot attach")

    def receive(self):
        try:
            while (message := read_message(self.stream)) is not None:
                self.incoming.put(message)
        except (OSError, ValueError):
            pass
        self.incoming.put(None)

    def take(self, timeout=None):
        message = self.incoming.get(timeout=timeout)
        if message is None:
            raise OSError("the editor closed the connection (it serves one debugger at a time)")
        if message["type"] == "event":
            self.events.append(message["event"])
        return message

    def show(self, message):
        print(json.dumps(message, ensure_ascii=False), flush=True)

    def request(self, command, arguments, show=True):
        self.sequence += 1
        write_message(self.stream, {"seq": self.sequence, "type": "request", "command": command, "arguments": arguments})
        while True:
            message = self.take()
            answered = message["type"] == "response" and message["request_seq"] == self.sequence
            failed = answered and not message["success"]
            if show or failed:
                self.show(message)
            if answered:
                self.failed |= failed
                return

    def wait(self, event, timeout):
        # Of the whole wait: other events must not put its end off.
        deadline = time.monotonic() + timeout
        while event not in self.events:
            try:
                remaining = deadline - time.monotonic()
                if remaining <= 0:
                    raise queue.Empty
                self.show(self.take(remaining))
            except queue.Empty:
                self.show({"error": f"no '{event}' event in {timeout} seconds"})
                self.failed = True
                return
        self.events = []

    def run(self):
        for line in sys.stdin:
            if not line.strip():
                continue
            entry = json.loads(line)
            if "wait" in entry:
                self.wait(entry["wait"], entry.get("timeout", 30))
            else:
                self.request(entry["command"], entry.get("arguments", {}))
        self.request("disconnect", {}, show=False)
        return 1 if self.failed else 0


def main():
    if hasattr(sys.stdout, "reconfigure"):
        sys.stdout.reconfigure(encoding="utf-8")
        sys.stdin.reconfigure(encoding="utf-8")
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--port", type=int, default=7421, help="the script debugger's port (default: 7421)")
    parser.add_argument("--lines", action="store_true", help="JSON lines instead of the protocol's framing, attached already")
    args = parser.parse_args()
    if not 1 <= args.port <= 65535:
        parser.error("port must be in [1, 65535]")
    try:
        with socket.create_connection(("127.0.0.1", args.port), timeout=10) as connection:
            connection.settimeout(None)
            with connection.makefile("rwb") as stream:
                return Lines(stream, args.port).run() if args.lines else bridge(connection, stream, args.port)
    except (OSError, ValueError, KeyError) as error:
        print(f"suevite script debugger: {error}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
