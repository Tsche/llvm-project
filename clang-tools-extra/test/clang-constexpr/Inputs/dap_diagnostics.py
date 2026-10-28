#!/usr/bin/env python3

import json
import subprocess
import sys


def send(process, seq, command, arguments=None):
    message = {"seq": seq, "type": "request", "command": command}
    if arguments is not None:
        message["arguments"] = arguments
    payload = json.dumps(message).encode()
    process.stdin.write(f"Content-Length: {len(payload)}\r\n\r\n".encode() + payload)
    process.stdin.flush()


def receive(process):
    length = None
    while True:
        line = process.stdout.readline()
        if not line:
            raise RuntimeError("debug adapter closed its output")
        if line == b"\r\n":
            break
        if line.lower().startswith(b"content-length:"):
            length = int(line.split(b":", 1)[1])
    if length is None:
        raise RuntimeError("missing Content-Length")
    return json.loads(process.stdout.read(length))


adapter, source = sys.argv[1:]
process = subprocess.Popen(
    [adapter, "--dap"], stdin=subprocess.PIPE, stdout=subprocess.PIPE
)

send(process, 1, "initialize", {"adapterID": "clang-constexpr"})
assert receive(process)["command"] == "initialize"
send(
    process,
    2,
    "launch",
    {"program": source, "args": ["-std=c++17"], "stopOnEntry": False},
)
assert receive(process)["command"] == "launch"
assert receive(process)["event"] == "initialized"
send(process, 3, "configurationDone", {})
assert receive(process)["command"] == "configurationDone"

diagnostics = ""
exit_code = None
while True:
    message = receive(process)
    if message.get("event") == "output":
        diagnostics += message.get("body", {}).get("output", "")
    elif message.get("event") == "exited":
        exit_code = message["body"]["exitCode"]
    elif message.get("event") == "terminated":
        break

assert "consteval" in diagnostics
print("diagnostic-output")
print(f"exit-code={exit_code}")

send(process, 4, "threads", {})
threads = receive(process)["body"]["threads"]
print(f"threads-after-exit={len(threads)}")

send(process, 5, "disconnect", {"restart": False})
assert receive(process)["command"] == "disconnect"
print("disconnect-response")
assert process.wait() == 0
