#!/usr/bin/env python3
"""Ambiguous live names must not select an arbitrary variable for a write."""

import sys
from dap_client import DAPClient

adapter, source = sys.argv[1:]
with DAPClient(adapter) as client:
    client.launch(source, stopOnEntry=False,
                  inspection={"version": 1, "runId": "ambiguous-write"})
    client.request("setBreakpoints", {"source": {"path": source},
                                      "breakpoints": [{"line": 5}]})
    client.request("configurationDone", {})
    stopped = client.event("stopped")["body"]
    frames = client.request("stackTrace", {"threadId": 1})["stackFrames"]
    assert frames[0]["name"] == "shadowed", frames
    scopes = client.request("scopes", {"frameId": frames[0]["id"]})["scopes"]
    reference = next(scope["variablesReference"] for scope in scopes
                     if scope["name"] == "Locals")
    variables = client.request("variables", {"variablesReference": reference})["variables"]
    assert sorted(variable["value"] for variable in variables
                  if variable["name"] == "value") == ["1", "2"], variables
    client.request("setVariable", {"variablesReference": reference,
                                    "name": "value", "value": "7"}, success=False)
    client.request("evaluate", {"frameId": frames[0]["id"],
                                 "expression": "value = 7", "context": "repl"}, success=False)
    client.request("clangConstexpr/memory",
                   {"version": 1, "stopId": stopped["clangConstexprStopId"]})
    client.request("setBreakpoints", {"source": {"path": source}, "breakpoints": []})
    client.request("continue", {"threadId": 1})
    client.event("terminated")
    assert not any(message.get("event") == "clangConstexpr/run"
                   and message["body"]["phase"] == "modified" for message in client.messages)
    exits = [message["body"]["exitCode"] for message in client.messages
             if message.get("event") == "exited"]
    assert exits == [0], exits
    client.finish()
print("ambiguous names: rejected writes preserve the original VM and run state")
