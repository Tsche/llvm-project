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
    {"program": source, "args": ["-std=c++20"], "stopOnEntry": False, "inspection": {"version": 1, "runId": "dap_dependent.py"}},
)
assert receive(process)["command"] == "launch"
assert receive(process)["event"] == "initialized"
send(
    process,
    3,
    "setBreakpoints",
    {
        "source": {"path": source},
        "breakpoints": [{"line": 5}, {"line": 6}, {"line": 12}],
    },
)
assert receive(process)["command"] == "setBreakpoints"
send(process, 4, "configurationDone", {})
assert receive(process)["command"] == "configurationDone"

sequence = 5
results = []
transient_clears = 0


def frames_at_stop():
    global sequence, transient_clears
    while True:
        message = receive(process)
        if message.get("event") == "clangConstexpr/inlineResult":
            results.append(message["body"])
            continue
        if message.get("event") == "clangConstexpr/clearInlineResults":
            assert message["body"]["transientOnly"] is True
            transient_clears += 1
            continue
        if message.get("event") == "output":
            continue
        assert message["event"] == "stopped", message
        break
    send(process, sequence, "stackTrace", {"threadId": 1})
    sequence += 1
    return receive(process)["body"]["stackFrames"]


frames = frames_at_stop()
assert len(frames) == 1 and frames[0]["name"].endswith("(atomic)"), frames
assert frames[0]["line"] == 5, frames
assert has_provenance("Foo"), observations
print("first-stop=instantiation-true")

for _ in range(8):
    send(process, sequence, "next", {"threadId": 1})
    sequence += 1
    response = receive(process)
    assert response["command"] == "next" and response["success"], response
    frames = frames_at_stop()
    if frames[-1]["line"] == 6:
        break
else:
    raise AssertionError("step over did not advance to Foo<false>")
assert len(frames) == 1 and frames[0]["name"].endswith("(atomic)"), frames
assert frames[0]["line"] == 6, frames
assert has_provenance("Foo"), observations
assert transient_clears >= 1
clears_after_foo = transient_clears
assert any(
    result["kind"] == "staticAssert"
    and result["value"] == "true"
    and result["transient"] is True
    and result["expression"] == "V || !V"
    for result in results
), "missing transient dependent evaluation: " + json.dumps(results, indent=2)
assert results and all(result["transient"] is True for result in results)
assert all(result["expression"] != "V" for result in results)
print("second-stop=instantiation-false")
print("dependent-results=transient")
print("dependent-results-cleared")

for _ in range(8):
    send(process, sequence, "stepIn", {"threadId": 1})
    sequence += 1
    response = receive(process)
    assert response["command"] == "stepIn" and response["success"], response
    frames = frames_at_stop()
    if frames[-1]["line"] == 12:
        break
else:
    raise AssertionError("step in did not advance to the Array instantiation")
assert len(frames) == 1 and frames[0]["name"].endswith("(atomic)"), frames
assert frames[0]["line"] == 12, frames
assert has_provenance("Array"), observations
assert transient_clears > clears_after_foo
clears_at_array = transient_clears
print("type-first-stop=instantiation")

send(process, sequence, "stepIn", {"threadId": 1})
sequence += 1
assert receive(process)["command"] == "stepIn"
saw_type_result = False
while True:
    message = receive(process)
    if message.get("event") == "clangConstexpr/inlineResult":
        body = message["body"]
        assert body["transient"] is True
        saw_type_result |= body["line"] == 10 and body["value"] == "3"
    elif message.get("event") == "clangConstexpr/clearInlineResults":
        assert message["body"]["transientOnly"] is True
        transient_clears += 1
    elif message.get("event") == "terminated":
        break
assert saw_type_result
assert transient_clears > clears_at_array
print("dependent-type-result=3")
send(process, sequence, "disconnect", {"restart": False})
assert receive(process)["command"] == "disconnect"
assert process.wait() == 0
