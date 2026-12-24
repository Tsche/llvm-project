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


def start(adapter, source, **launch):
    process = subprocess.Popen(
        [adapter, "--dap"], stdin=subprocess.PIPE, stdout=subprocess.PIPE
    )
    send(process, 1, "initialize", {"adapterID": "clang-constexpr"})
    assert receive(process)["command"] == "initialize"
    arguments = {"program": source, "args": ["-std=c++20"], **launch}
    send(process, 2, "launch", arguments)
    assert receive(process)["command"] == "launch"
    assert receive(process)["event"] == "initialized"
    return process


adapter, dependent_source, ordinary_source = sys.argv[1:]

process = start(
    adapter,
    dependent_source,
    stopOnEntry=False,
    skipTemplateInstantiations=True,
)
send(
    process,
    3,
    "setBreakpoints",
    {
        "source": {"path": dependent_source},
        "breakpoints": [{"line": line} for line in (3, 5, 6, 10, 12)],
    },
)
assert receive(process)["command"] == "setBreakpoints"
send(process, 4, "configurationDone", {})
assert receive(process)["command"] == "configurationDone"
while True:
    message = receive(process)
    assert message.get("event") != "stopped"
    if message.get("event") == "terminated":
        break
send(process, 5, "disconnect", {"restart": False})
assert receive(process)["command"] == "disconnect"
assert process.wait() == 0
print("template-trees=ignored")

process = start(adapter, ordinary_source, stopOnEntry=True)
send(process, 3, "configurationDone", {})
assert receive(process)["command"] == "configurationDone"
while receive(process).get("event") != "stopped":
    pass
send(process, 4, "terminate", {"restart": False})
assert receive(process)["command"] == "terminate"
while True:
    message = receive(process)
    assert message.get("event") != "stopped"
    if message.get("event") == "terminated":
        break
assert process.wait() == 0
print("terminate=single-request")

process = start(
    adapter,
    ordinary_source,
    stopOnEntry=True,
    stepGranularity="opcode",
    opcodeEvents=True,
)
send(process, 3, "configurationDone", {})
assert receive(process)["command"] == "configurationDone"
opcode = None
sequence = 4
while True:
    message = receive(process)
    if message.get("event") == "clangConstexpr/opcodes":
        body = message["body"]
        assert body["granularity"] == "opcode"
        assert len(body["opcodes"]) == 1, json.dumps(body, indent=2)
        opcode = body["opcodes"][0]
    elif message.get("event") == "stopped":
        if opcode is not None:
            break
        send(process, sequence, "stepIn", {"threadId": 1})
        sequence += 1
        response = receive(process)
        assert response["command"] == "stepIn" and response["success"], response
assert opcode is not None, "no opcode event preceded an opcode-granularity stop"
assert isinstance(opcode["evaluation"], int)
assert opcode["step"] == 0
assert not opcode["debuggerCaused"]
assert opcode["source"]["path"] == ordinary_source
assert all(isinstance(opcode[field], int) for field in (
    "line", "column", "endLine", "endColumn"
))
assert opcode["opcode"] and opcode["text"].startswith(opcode["opcode"])
assert opcode["bytes"] and all(
    len(byte) == 2 and byte != "--" for byte in opcode["bytes"].split(" ")
)
assert opcode["opcodeByteCount"] > 0
assert opcode["group"]["label"]
send(
    process,
    sequence,
    "clangConstexpr/setStepGranularity",
    {"granularity": "expression"},
)
mode = receive(process)
assert mode["success"] and mode["body"]["granularity"] == "expression"
sequence += 1

send(process, sequence, "stackTrace", {"threadId": 1})
sequence += 1
frames = receive(process)["body"]["stackFrames"]
assert frames and not frames[0]["name"].endswith("(atomic)"), frames
send(
    process,
    sequence,
    "evaluate",
    {"expression": "1 + 2", "frameId": frames[0]["id"], "context": "repl"},
)
debugger_opcodes = []
while True:
    message = receive(process)
    if message.get("event") == "clangConstexpr/opcodes":
        debugger_opcodes.extend(message["body"]["opcodes"])
    elif message.get("command") == "evaluate":
        assert message["success"] and message["body"]["result"] == "3"
        break
sequence += 1
assert debugger_opcodes
assert all(opcode["debuggerCaused"] for opcode in debugger_opcodes)
assert all(isinstance(opcode["evaluation"], int) for opcode in debugger_opcodes)
debugger_steps = [opcode["step"] for opcode in debugger_opcodes]
# Step IDs index the unfiltered VM stream. Wrapper cleanup outside the
# watch expression can leave gaps, but must never reorder or repeat an ID.
assert debugger_steps == sorted(set(debugger_steps)), debugger_opcodes
assert [op["opcode"] for op in debugger_opcodes if op["opcode"] != "Destroy"] == [
    "ConstSint32", "ConstSint32", "AddSint32", "RetSint32"
], debugger_opcodes
# The VM aligns each field separately. The displayed bytes must omit both
# opcode and operand padding, even when the host uses 8-byte alignment.
constants = [op for op in debugger_opcodes if op["opcode"] == "ConstSint32"]
for value, op in enumerate(constants, start=1):
    raw = bytes.fromhex(op["bytes"])
    assert raw[op["opcodeByteCount"]:] == value.to_bytes(4, sys.byteorder), op
    assert op["text"] == f"ConstSint32 {value}", op
assert len({opcode["evaluation"] for opcode in debugger_opcodes}) == 1
assert all("source" not in opcode for opcode in debugger_opcodes)
assert len(debugger_opcodes) < 100

send(process, sequence, "terminate", {"restart": False})
assert receive(process)["command"] == "terminate"
while receive(process).get("event") != "terminated":
    pass
assert process.wait() == 0
print("opcode-stream=grouped-with-debugger-evaluations")
