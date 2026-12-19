#!/usr/bin/env python3
"""Read-only debugging preserves assertions with repeated immediate calls."""

import sys
from dap_client import DAPClient

adapter, source = sys.argv[1:]
with DAPClient(adapter) as client:
    client.launch(source, stopOnEntry=False,
                  inspection={"version": 1, "runId": "cache-order"})
    client.request("configurationDone", {})
    assert client.event("exited")["body"]["exitCode"] == 0
    client.event("terminated")
    client.evaluation_records()
    client.finish()
