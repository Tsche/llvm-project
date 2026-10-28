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
        if not line:
            raise RuntimeError("debug adapter closed its output")
        if line == b"\r\n":
            break
        if line.lower().startswith(b"content-length:"):
            length = int(line.split(b":", 1)[1])
    if length is None:
        raise RuntimeError("missing Content-Length")
    return json.loads(process.stdout.read(length))


def receive_stopped(process):
    while True:
        message = receive(process)
        if message.get("event") == "clangConstexpr/inlineResult":
            continue
        assert message["event"] == "stopped"
        root = message["body"].get("clangConstexprEvaluationRoot")
        assert root and root["source"]["path"] == source
        assert all(isinstance(root[field], int) for field in (
            "line", "column", "endLine", "endColumn"
        ))
        return message


adapter, source = sys.argv[1:]
process = subprocess.Popen(
    [adapter, "--dap"], stdin=subprocess.PIPE, stdout=subprocess.PIPE
)

send(process, 1, "initialize", {"adapterID": "clang-constexpr"})
initialize = receive(process)
assert initialize["command"] == "initialize"
assert initialize["body"]["supportsSetVariable"]
assert initialize["body"]["supportsReadMemoryRequest"]
assert initialize["body"]["supportsEvaluateForHovers"]
assert initialize["body"]["supportsCompletionsRequest"]
print("initialize-response")

send(
    process,
    2,
    "launch",
    {"program": source, "args": ["-std=c++20"], "stopOnEntry": True},
)
assert receive(process)["command"] == "launch"
print("launch-response")
assert receive(process)["event"] == "initialized"
print("initialized-event")

send(process, 3, "configurationDone", {})
assert receive(process)["command"] == "configurationDone"
print("configuration-response")
receive_stopped(process)
print("stopped-event")

sequence = 4
previous_stop = None
while True:
    send(process, sequence, "stackTrace", {"threadId": 1})
    sequence += 1
    frames = receive(process)["body"]["stackFrames"]
    assert frames, "stackTrace returned no frames at a stopped event"
    current_stop = (
        frames[0]["source"]["path"],
        frames[0]["line"],
        len(frames),
    )
    assert current_stop != previous_stop
    previous_stop = current_stop
    if any(frame["name"] == "twice" for frame in frames):
        break
    send(process, sequence, "stepIn", {"threadId": 1})
    sequence += 1
    assert receive(process)["command"] == "stepIn"
    receive_stopped(process)

for _ in range(16):
    send(process, sequence, "scopes", {"frameId": frames[0]["id"]})
    sequence += 1
    scopes = receive(process)["body"]["scopes"]
    variables = []
    argument_reference = None
    local_reference = None
    for scope in scopes:
        if scope["name"] == "Arguments":
            argument_reference = scope["variablesReference"]
        elif scope["name"] == "Locals":
            local_reference = scope["variablesReference"]
        send(
            process,
            sequence,
            "variables",
            {"variablesReference": scope["variablesReference"]},
        )
        sequence += 1
        variables.extend(receive(process)["body"]["variables"])
    values = {variable["name"]: variable["value"] for variable in variables}
    if values.get("result") == "4":
        break
    send(process, sequence, "stepIn", {"threadId": 1})
    sequence += 1
    assert receive(process)["command"] == "stepIn"
    receive_stopped(process)
    send(process, sequence, "stackTrace", {"threadId": 1})
    sequence += 1
    frames = receive(process)["body"]["stackFrames"]
else:
    raise AssertionError("result was not initialized after stepping through twice")

send(process, sequence, "threads", {})
sequence += 1
threads = receive(process)["body"]["threads"]
print("threads=" + threads[0]["name"])

print("stack=" + ",".join(frame["name"] for frame in frames))
source_names = {frame["source"]["name"] for frame in frames}
assert source_names == {pathlib.Path(source).name}
print("sources=" + ",".join(source_names))
assert frames[-1]["line"] == 6
assert frames[-1]["name"].startswith("box"), frames
print(f"root={frames[-1]['name']}@{frames[-1]['line']}")

assert values["value"] == "2"
print("variables=value=2")

send(
    process,
    sequence,
    "evaluate",
    {"expression": "value + result", "frameId": frames[0]["id"], "context": "repl"},
)
sequence += 1
evaluated = receive(process)
assert evaluated["success"] and evaluated["body"]["result"] == "6"
print("evaluate=value+result=6")

send(
    process,
    sequence,
    "evaluate",
    {"expression": "value +", "frameId": frames[0]["id"], "context": "repl"},
)
sequence += 1
invalid = receive(process)
assert not invalid["success"] and invalid.get("message")
print("invalid-expression=error")

send(
    process,
    sequence,
    "evaluate",
    {"expression": "value + result", "frameId": frames[0]["id"], "context": "repl"},
)
sequence += 1
evaluated = receive(process)
assert evaluated["success"] and evaluated["body"]["result"] == "6"
print("evaluator-survived=6")

send(
    process,
    sequence,
    "completions",
    {"text": "res", "column": 4, "frameId": frames[0]["id"]},
)
sequence += 1
targets = {target["label"] for target in receive(process)["body"]["targets"]}
assert {"value", "result"} <= targets
print("completions=value,result")

send(
    process,
    sequence,
    "setVariable",
    {
        "variablesReference": argument_reference,
        "name": "value",
        "value": "value + 1",
    },
)
sequence += 1
changed = receive(process)
assert changed["success"] and changed["body"]["value"] == "3"
print("set-variable=value=3")

send(process, sequence, "variables", {"variablesReference": argument_reference})
sequence += 1
argument_variables = receive(process)["body"]["variables"]
arguments = {
    variable["name"]: variable["value"]
    for variable in argument_variables
}
assert arguments["value"] == "3"
print("changed-variable=value=3")

value_memory = next(
    variable["memoryReference"]
    for variable in argument_variables
    if variable["name"] == "value"
)
send(process, sequence, "readMemory", {"memoryReference": value_memory, "count": 4})
sequence += 1
memory = receive(process)
assert memory["success"] and memory["body"]["data"]
print("memory=value-readable")

send(process, sequence, "clangConstexpr/memory", {})
sequence += 1
interpreter_memory = receive(process)
assert interpreter_memory["success"]
assert isinstance(interpreter_memory["body"]["locals"], list)
assert isinstance(interpreter_memory["body"]["stack"], list)
assert isinstance(interpreter_memory["body"]["heap"], list)
print("memory=interpreter-snapshot")

send(
    process,
    sequence,
    "setVariable",
    {
        "variablesReference": local_reference,
        "name": "result",
        "value": "value * 2 + 1",
    },
)
sequence += 1
changed = receive(process)
assert changed["success"] and changed["body"]["value"] == "7"
print("set-local=result=7")

send(
    process,
    sequence,
    "evaluate",
    {"expression": "result = 9", "frameId": frames[0]["id"], "context": "repl"},
)
sequence += 1
assigned = receive(process)
assert assigned["success"] and assigned["body"]["result"] == "9"
print("evaluate-assignment=result=9")

send(process, sequence, "scopes", {"frameId": frames[-1]["id"]})
sequence += 1
evaluation_scope = receive(process)["body"]["scopes"][0]
send(
    process,
    sequence,
    "variables",
    {"variablesReference": evaluation_scope["variablesReference"]},
)
sequence += 1
evaluation = {
    variable["name"]: variable["value"]
    for variable in receive(process)["body"]["variables"]
}
assert evaluation["required at"].endswith(":6")
print("evaluation-required-at=6")

send(process, sequence, "continue", {"threadId": 1})
assert receive(process)["command"] == "continue"
print("continue-response")
while True:
    message = receive(process)
    if message.get("event") == "terminated":
        print("terminated-event")
        break

sequence += 1
send(process, sequence, "disconnect", {"restart": False})
assert receive(process)["command"] == "disconnect"
print("disconnect-response")
assert process.wait() == 0
