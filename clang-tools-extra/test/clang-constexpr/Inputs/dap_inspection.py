#!/usr/bin/env python3
"""Exercise observation, memory, opaque handles and forward opcode stepping."""

import hashlib
from pathlib import Path
import sys
from dap_client import DAPClient

adapter, source = sys.argv[1:]
with DAPClient(adapter) as client:
    caps = client.launch(source, stopOnEntry=False,
                  inspection={"version": 1, "runId": "inspection-test"})
    assert not caps.get("supportsStepBack", False) and caps["clangConstexpr"]["version"] == 1
    client.request("setBreakpoints", {"source": {"path": source},
                                      "breakpoints": [{"line": 3}]})
    client.request("configurationDone", {})
    first = client.event("stopped")["body"]
    first_stop = first["clangConstexprStopId"]
    frames = client.request("stackTrace", {"threadId": 1})["stackFrames"]
    assert frames[0]["name"] == "sum", frames
    assert frames[-1]["name"].endswith("(atomic)"), frames
    frame_id = frames[0]["id"]
    atomic_id = frames[-1]["id"]
    scopes = client.request("scopes", {"frameId": frame_id})["scopes"]
    old_reference = next(scope["variablesReference"] for scope in scopes
                         if scope["name"] == "Arguments")
    arguments = client.request("variables", {"variablesReference": old_reference})
    old_memory = next(variable["memoryReference"] for variable in arguments["variables"]
                      if variable["name"] == "n")
    memory = client.request("clangConstexpr/memory", {"version": 1, "stopId": first_stop})
    assert memory["stopId"] == first_stop
    assert any(obj["kind"] == "allocation" and obj["alive"] for obj in memory["objects"])
    assert not any("data" in obj for obj in memory["objects"]), memory
    assert {frame["id"] for frame in memory["frames"]} <= {frame_id}
    assert all(obj.get("frameId", frame_id) == frame_id for obj in memory["objects"])
    listing = client.request("clangConstexpr/bytecode",
                             {"version": 1, "stopId": first_stop, "frameId": frame_id})
    assert listing["instructions"] and "stack" not in listing and "objects" not in listing
    client.request("clangConstexpr/bytecode",
                   {"version": 1, "stopId": first_stop, "frameId": atomic_id}, success=False)
    page = client.request("stackTrace", {"threadId": 1, "startFrame": 1, "levels": 1})
    assert page["totalFrames"] == len(frames) and page["stackFrames"] == frames[1:2]
    # Unsupported requests leave the current stop and its handles intact.
    for command in ("stepBack", "reverseContinue"):
        client.request(command, {"threadId": 1}, success=False)
    client.request("scopes", {"frameId": frame_id})
    # n exists only in the current sum frame, not its caller. This catches a
    # one-based/zero-based frame-index mistake in operand-expression evaluation.
    operand = next(obj for obj in memory["objects"]
                   if obj["kind"] == "operand" and obj["writable"] and obj["value"] == "2")
    client.request("clangConstexpr/setStackValue",
                   {"stopId": first_stop, "index": operand["index"], "value": "n"})
    client.request("clangConstexpr/setStepGranularity", {"granularity": "opcode"})
    client.request("stepIn", {"threadId": 1})
    second = client.event("stopped")["body"]
    stop_id = second["clangConstexprStopId"]
    assert stop_id != first_stop
    assert second["clangConstexprRunId"] == first["clangConstexprRunId"]
    client.request("scopes", {"frameId": frame_id}, success=False)
    client.request("variables", {"variablesReference": old_reference}, success=False)
    client.request("readMemory", {"memoryReference": old_memory, "count": 4}, success=False)
    client.request("clangConstexpr/memory", {"version": 1, "stopId": first_stop}, success=False)
    client.request("clangConstexpr/bytecode",
                   {"version": 1, "stopId": stop_id, "frameId": frame_id}, success=False)
    frames = client.request("stackTrace", {"threadId": 1})["stackFrames"]
    assert frames[0]["id"] > atomic_id
    memory = client.request("clangConstexpr/memory", {"version": 1, "stopId": stop_id})
    assert all(obj.get("frameId", frames[0]["id"]) == frames[0]["id"]
               for obj in memory["objects"])
    client.request("setBreakpoints", {"source": {"path": source}, "breakpoints": []})
    client.request("continue", {"threadId": 1})
    client.event("terminated")
    batches = [message["body"] for message in client.messages
               if message.get("event") == "clangConstexpr/observations"]
    assert batches and all(batch["version"] == 1 for batch in batches)
    assert all(set(batch["limits"]) == set(batch["truncation"]) ==
               {"records", "updates", "instructionAssociations", "roots", "retainedBytes", "batchBytes"}
               for batch in batches)
    records = [record for batch in batches for record in batch["records"]]
    assert any(record["kind"] == "evaluation" and record.get("value") == "true"
               for record in records)
    assert any(record["kind"] == "expression" and "replay" in record for record in records)
    completed = [message["body"] for message in client.messages
                 if message.get("event") == "clangConstexpr/run"
                 and message["body"]["phase"] in ("completed", "incomplete")]
    assert completed[-1]["modified"]
    digest = hashlib.sha256(Path(source).read_bytes()).hexdigest()
    assert {"path": str(Path(source).resolve()), "digest": digest} in completed[-1]["sources"]
    client.finish()
print("inspection: observations, memory, opaque handles and forward stepping")
