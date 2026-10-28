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
    {"program": source, "args": ["-std=c++20"], "stopOnEntry": False},
)
assert receive(process)["command"] == "launch"
assert receive(process)["event"] == "initialized"
send(process, 3, "configurationDone", {})
assert receive(process)["command"] == "configurationDone"

assertions = {}
while True:
    message = receive(process)
    if message.get("event") == "clangConstexpr/inlineResult":
        body = message["body"]
        if body["kind"] in ("staticAssert", "evaluation") and body["line"] in (
            9,
            10,
        ):
            assertions[body["line"]] = body
    elif message.get("event") == "terminated":
        break

assert set(assertions) == {9, 10}
for result in assertions.values():
    assert result["value"] == "true"
    assert result["expression"] == "3 == 3"
    assert result["transient"] is False, result
print("successful-static-asserts=3==3")
print("successful-static-asserts=persistent")

send(process, 4, "disconnect", {"restart": False})
assert receive(process)["command"] == "disconnect"
assert process.wait() == 0
