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


def receive_stopped(process):
    while True:
        message = receive(process)
        if message.get("event") == "clangConstexpr/inlineResult":
            continue
        assert message["event"] == "stopped"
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
    {"program": source, "args": ["-std=c++20"], "stopOnEntry": False},
)
assert receive(process)["command"] == "launch"
assert receive(process)["event"] == "initialized"
send(
    process,
    3,
    "setBreakpoints",
    {"source": {"path": source}, "breakpoints": [{"line": 1}]},
)
assert receive(process)["command"] == "setBreakpoints"
send(process, 4, "configurationDone", {})
assert receive(process)["command"] == "configurationDone"

stopped = receive_stopped(process)
assert stopped["body"]["reason"] == "breakpoint"
print("zoinks-entry-once")

sequence = 5
send(process, sequence, "stackTrace", {"threadId": 1})
sequence += 1
frames = receive(process)["body"]["stackFrames"]
assert frames[0]["name"] == "zoinks"

send(process, sequence, "scopes", {"frameId": frames[0]["id"]})
sequence += 1
scopes = receive(process)["body"]["scopes"]
local_reference = next(
    scope["variablesReference"] for scope in scopes if scope["name"] == "Locals"
)
send(process, sequence, "variables", {"variablesReference": local_reference})
sequence += 1
locals_at_entry = {
    variable["name"]: variable["value"]
    for variable in receive(process)["body"]["variables"]
}
assert locals_at_entry == {}, locals_at_entry
print("entry-locals=empty")

for _ in range(8):
    send(process, sequence, "stepIn", {"threadId": 1})
    sequence += 1
    response = receive(process)
    assert response["command"] == "stepIn" and response["success"], response
    receive_stopped(process)

    send(process, sequence, "stackTrace", {"threadId": 1})
    sequence += 1
    frames = receive(process)["body"]["stackFrames"]
    assert frames[0]["name"] == "zoinks", frames
    send(process, sequence, "scopes", {"frameId": frames[0]["id"]})
    sequence += 1
    scopes = receive(process)["body"]["scopes"]
    local_reference = next(
        scope["variablesReference"]
        for scope in scopes
        if scope["name"] == "Locals"
    )
    send(process, sequence, "variables", {"variablesReference": local_reference})
    sequence += 1
    locals_after_step = {
        variable["name"]: variable["value"]
        for variable in receive(process)["body"]["variables"]
    }
    if locals_after_step == {"var": "3"}:
        break
else:
    raise AssertionError("var was not initialized while stepping through zoinks")
print("live-local=var=3")

send(
    process,
    sequence,
    "setVariable",
    {
        "variablesReference": local_reference,
        "name": "var",
        "value": "var + 2 - 2",
    },
)
sequence += 1
changed = receive(process)
assert changed["success"] and changed["body"]["value"] == "3"
print("changed-local=var=3")

send(process, sequence, "continue", {"threadId": 1})
sequence += 1
assert receive(process)["command"] == "continue"

saw_result = False
saw_diagnostic = False
saw_true_decoration = False
saw_true_conditional = False
saw_equality_conditional = False
exit_code = None
inline_results = []
while True:
    message = receive(process)
    assert message.get("event") != "stopped", "zoinks was entered more than once"
    if message.get("event") == "output":
        output = message.get("body", {}).get("output", "")
        saw_result |= "evaluation result" in output and output.rstrip().endswith("true")
        saw_diagnostic |= "static assertion failed" in output
    elif message.get("event") == "clangConstexpr/inlineResult":
        body = message["body"]
        inline_results.append(body)
        saw_true_decoration |= (
            body["kind"] == "staticAssert"
            and body["line"] == 7
            and body["value"] == "true"
        )
        saw_true_conditional |= (
            body["kind"] == "conditional"
            and body["line"] == 3
            and body["value"] == "true"
        )
        saw_equality_conditional |= (
            body["kind"] == "conditional"
            and body["line"] == 4
            and body["value"] == "true"
        )
    elif message.get("event") == "exited":
        exit_code = message["body"]["exitCode"]
    elif message.get("event") == "terminated":
        break

assert saw_result
assert not saw_diagnostic
assert saw_true_decoration, inline_results
assert saw_true_conditional, inline_results
assert saw_equality_conditional, inline_results
assert exit_code == 0
print("assertion-result=true")
print("assertion-diagnostic=none")
print("assertion-inline=true")
print("conditional-inline=true,true")

send(process, sequence, "disconnect", {"restart": False})
assert receive(process)["command"] == "disconnect"
assert process.wait() == 0
