#!/usr/bin/env python3

import json
import pathlib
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
        if line == b"\r\n":
            break
        if not line:
            raise RuntimeError("debug adapter closed its output")
        if line.lower().startswith(b"content-length:"):
            length = int(line.split(b":", 1)[1])
    return json.loads(process.stdout.read(length))


def receive_stopped(process):
    while True:
        message = receive(process)
        if message.get("event") == "clangConstexpr/inlineResult":
            continue
        assert message.get("event") == "stopped"
        return message


adapter, source = sys.argv[1:]
source = pathlib.Path(source).resolve()
system_header = source.with_name("dap-skip-stdlib.h")
process = subprocess.Popen(
    [adapter, "--dap"], stdin=subprocess.PIPE, stdout=subprocess.PIPE
)

send(process, 1, "initialize", {"adapterID": "clang-constexpr"})
assert receive(process)["command"] == "initialize"
send(
    process,
    2,
    "launch",
    {
        "program": str(source),
        "args": ["-std=c++20", "-isystem", str(source.parent)],
        "stopOnEntry": True,
        "skipStandardLibrary": True,
    },
)
assert receive(process)["command"] == "launch"
assert receive(process)["event"] == "initialized"
send(process, 3, "configurationDone", {})
assert receive(process)["command"] == "configurationDone"
receive_stopped(process)

sequence = 4
saw_user_wrapper = False
for _ in range(20):
    send(process, sequence, "stackTrace", {"threadId": 1})
    sequence += 1
    frames = receive(process)["body"]["stackFrames"]
    paths = [pathlib.Path(frame["source"]["path"]).resolve() for frame in frames]
    assert system_header not in paths
    saw_user_wrapper |= any(frame["name"] == "user_wrapper" for frame in frames)
    if saw_user_wrapper:
        break
    send(process, sequence, "stepIn", {"threadId": 1})
    sequence += 1
    assert receive(process)["command"] == "stepIn"
    receive_stopped(process)

assert saw_user_wrapper
send(process, sequence, "stepIn", {"threadId": 1})
sequence += 1
assert receive(process)["command"] == "stepIn"
receive_stopped(process)
send(process, sequence, "stackTrace", {"threadId": 1})
sequence += 1
frames = receive(process)["body"]["stackFrames"]
paths = [pathlib.Path(frame["source"]["path"]).resolve() for frame in frames]
assert system_header not in paths
print("skipped-system-header")
send(process, sequence, "continue", {"threadId": 1})
sequence += 1
assert receive(process)["command"] == "continue"
while receive(process).get("event") != "terminated":
    pass
send(process, sequence, "disconnect", {"restart": False})
assert receive(process)["command"] == "disconnect"
assert process.wait() == 0
