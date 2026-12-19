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


def read_message(process):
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

observations = []


def receive(process):
    while True:
        message = read_message(process)
        if message.get("event") == "clangConstexpr/observations":
            observations.extend(message["body"]["records"])
            continue
        if message.get("event") == "clangConstexpr/run":
            continue
        return message


def has_provenance(name):
    return any((record["kind"] == "templateInstantiation"
                and record["name"].startswith(name))
               or any(frame["name"].startswith(name)
                      for frame in record.get("templateContext", []))
               for record in observations)



def receive_stopped(process, inline_results=None):
    while True:
        message = receive(process)
        if message.get("event") == "clangConstexpr/inlineResult":
            if inline_results is not None:
                inline_results.append(message["body"])
            continue
        if message.get("event") == "output":
            continue
        if message.get("event") == "clangConstexpr/clearInlineResults":
            continue
        assert message["event"] == "stopped", message
        return message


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
    {"program": source, "args": ["-std=c++20"], "stopOnEntry": True, "inspection": {"version": 1, "runId": "dap_breakpoints.py"}},
)
assert receive(process)["command"] == "launch"
assert receive(process)["event"] == "initialized"
send(
    process,
    3,
    "setBreakpoints",
    {
        "source": {"path": source},
        "breakpoints": [{"line": 1}],
    },
)
assert receive(process)["command"] == "setBreakpoints"
send(process, 4, "configurationDone", {})
assert receive(process)["command"] == "configurationDone"

sequence = 5


def stopped_frame(inline_results=None):
    global sequence
    stopped = receive_stopped(process, inline_results)
    assert stopped["body"]["reason"] == "breakpoint"
    send(process, sequence, "stackTrace", {"threadId": 1})
    sequence += 1
    return receive(process)["body"]["stackFrames"]


frames = stopped_frame()
assert frames[0]["name"] == "twice", frames
assert frames[0]["line"] in (1, 2)
print("function-header=twice")

# Replace the function-header breakpoint with one on a template instantiation
# which performs no constant evaluation.
send(
    process,
    sequence,
    "setBreakpoints",
    {
        "source": {"path": source},
        "breakpoints": [{"line": 8}],
    },
)
sequence += 1
updated = receive(process)
assert updated["command"] == "setBreakpoints" and updated["success"]
print("removed-function-header-breakpoint")

send(process, sequence, "continue", {"threadId": 1})
sequence += 1
assert receive(process)["command"] == "continue"
frames = stopped_frame()
assert len(frames) == 1
assert frames[0]["name"].endswith("(atomic)")
assert has_provenance("plain"), observations
assert frames[0]["line"] == 8
print("template-instantiation-breakpoint=8")

send(
    process,
    sequence,
    "setBreakpoints",
    {"source": {"path": source}, "breakpoints": [{"line": 10}]},
)
sequence += 1
assert receive(process)["command"] == "setBreakpoints"
send(process, sequence, "continue", {"threadId": 1})
sequence += 1
assert receive(process)["command"] == "continue"
default_argument_results = []
frames = stopped_frame(default_argument_results)
assert len(frames) == 1 and frames[0]["name"].endswith("(atomic)"), frames
assert frames[0]["line"] == 10, frames
assert has_provenance("defaulted"), observations
print("template-use-breakpoint=10")

send(
    process,
    sequence,
    "setBreakpoints",
    {"source": {"path": source}, "breakpoints": []},
)
sequence += 1
assert receive(process)["command"] == "setBreakpoints"
send(process, sequence, "continue", {"threadId": 1})
sequence += 1
assert receive(process)["command"] == "continue"
while True:
    message = receive(process)
    if message.get("event") == "clangConstexpr/inlineResult":
        result = message["body"]
        default_argument_results.append(result)
        if result["expression"] == "twice(3)":
            assert result["transient"] is True
    elif message.get("event") == "terminated":
        break
assert any(
    result["kind"] == "call"
    and result["expression"] == "twice(3)"
    and result["value"] == "6"
    and result["transient"] is True
    for result in default_argument_results
), default_argument_results
print("default-argument-call=transient")
send(process, sequence, "disconnect", {"restart": False})
assert receive(process)["command"] == "disconnect"
assert process.wait() == 0
