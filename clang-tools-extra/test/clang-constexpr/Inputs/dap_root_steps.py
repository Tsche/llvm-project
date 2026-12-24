#!/usr/bin/env python3
"""Check next/out at semantic roots without treating VM depths as global."""

import sys
from dap_client import DAPClient

adapter, source = sys.argv[1:]
with DAPClient(adapter) as client:
    client.launch(source, stopOnEntry=False,
                  inspection={"version": 1, "runId": "root-step-recording"})
    client.request("configurationDone", {})
    client.event("terminated")
    records = client.evaluation_records()
    roots = {record["id"]: record for record in records if record["kind"] == "evaluation"}
    # Clang can instantiate and cache the local before starting its caller.
    # Preserve this distinction when selecting a replay target.
    locals_ = [r for r in roots.values() if "int local" in r["name"]]
    callers = [r for r in roots.values()
               if "int first" in r["name"] or "int second" in r["name"]]
    assert len(locals_) == len(callers) == 2, roots
    for local, caller in zip(locals_, callers):
        if local["parent"]:
            assert local["parent"] == caller["id"], (local, caller)
        else:
            assert local["evaluation"] < caller["evaluation"], (local, caller)
    selected = callers[0]
    descendants = {selected["id"]}
    while True:
        expanded = descendants | {record["id"] for record in roots.values()
                                  if record["parent"] in descendants}
        if expanded == descendants:
            break
        descendants = expanded
    descendants.remove(selected["id"])
    # A step must never return to earlier preparatory work either.
    forbidden = {r["evaluation"] for r in roots.values()
                 if r["id"] in descendants or r["evaluation"] < selected["evaluation"]}
    assert forbidden
    client.finish()

for command in ("next", "stepOut"):
    with DAPClient(adapter) as client:
        client.launch(source, stopOnEntry=False,
                      inspection={"version": 1, "runId": "root-step-" + command,
                                  "replay": selected["replay"]})
        client.request("configurationDone", {})
        before = client.event("stopped")["body"]
        assert "re-executing" in before["description"]
        memory = client.request("clangConstexpr/memory",
                                {"version": 1, "stopId": before["clangConstexprStopId"]})
        assert memory["evaluation"] == selected["evaluation"]
        client.request(command, {"threadId": 1})
        after = client.event("stopped", "terminated")
        if after["event"] == "stopped":
            memory = client.request("clangConstexpr/memory",
                                    {"version": 1,
                                     "stopId": after["body"]["clangConstexprStopId"]})
            assert memory["evaluation"] not in forbidden, (command, memory)
            client.request("continue", {"threadId": 1})
            client.event("terminated")
        client.finish()
print("root stepping: next/out preserve evaluation order")
