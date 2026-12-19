#!/usr/bin/env python3
"""A breakpoint in a callee interrupts both next and stepOut."""

import sys
from dap_client import DAPClient

adapter, source = sys.argv[1:]
for command in ("stepOut", "next"):
    with DAPClient(adapter) as client:
        client.launch(source, stopOnEntry=False)

        def breakpoint(line):
            client.request("setBreakpoints", {
                "source": {"path": source}, "breakpoints": [{"line": line}]
            })

        def frames():
            return client.request("stackTrace", {"threadId": 1})["stackFrames"]

        breakpoint(5)
        client.request("configurationDone", {})
        assert client.event("stopped")["body"]["reason"] == "breakpoint"
        assert "outer" in frames()[0]["name"]
        breakpoint(1)
        for _ in range(32):
            client.request(command, {"threadId": 1})
            stop = client.event("stopped")["body"]
            if stop["reason"] == "breakpoint":
                break
            assert command == "next", stop
        else:
            raise AssertionError("callee breakpoint missed")
        stack = frames()
        assert "inner" in stack[0]["name"] and "outer" in stack[1]["name"], stack
        client.finish()

# Editing a live argument marks the run only on success and prevents replay.
with DAPClient(adapter) as client:
    client.launch(source, stopOnEntry=False,
                  inspection={"version": 1, "runId": "local-edit"})
    client.request("setBreakpoints", {
        "source": {"path": source}, "breakpoints": [{"line": 1}]
    })
    client.request("configurationDone", {})
    client.event("stopped")
    frame = client.request("stackTrace", {"threadId": 1})["stackFrames"][0]
    scopes = client.request("scopes", {"frameId": frame["id"]})["scopes"]
    ref = next(s["variablesReference"] for s in scopes if s["name"] == "Arguments")

    def modified():
        return any(m.get("event") == "clangConstexpr/run"
                   and m["body"]["phase"] == "modified" for m in client.messages)

    client.request("setVariable", {"variablesReference": ref, "name": "missing",
                                   "value": "4"}, success=False)
    assert not modified()
    client.request("setVariable", {"variablesReference": ref, "name": "n",
                                   "value": "4"})
    assert modified()
    args = client.request("variables", {"variablesReference": ref})["variables"]
    assert any(v["name"] == "n" and v["value"] == "4" for v in args)
    for command in ("stepBack", "reverseContinue"):
        client.request(command, {"threadId": 1}, success=False)
    client.finish()
