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
    # Require an actual nested semantic evaluation in this regression source.
    nested = next(record for record in roots.values() if record["parent"] in roots
                  and roots[record["parent"]].get("location")
                  and roots[record["parent"]].get("replay"))
    selected = roots[nested["parent"]]
    descendants = {selected["id"]}
    while True:
        expanded = descendants | {record["id"] for record in roots.values()
                                  if record["parent"] in descendants}
        if expanded == descendants:
            break
        descendants = expanded
    descendants.remove(selected["id"])
    assert descendants
    descendant_evaluations = {roots[identity]["evaluation"] for identity in descendants}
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
            assert memory["evaluation"] not in descendant_evaluations, (command, memory)
            client.request("continue", {"threadId": 1})
            client.event("terminated")
        client.finish()
print("root stepping: next/out do not stop in a semantic child's smaller VM depth")
