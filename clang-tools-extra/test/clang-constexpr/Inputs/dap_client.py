"""Synchronous DAP client for native constexpr integration regressions."""

from collections import deque
import json
import subprocess
import threading


class DAPClient:
    def __init__(self, adapter):
        self.process = subprocess.Popen(
            [adapter, "--dap"], stdin=subprocess.PIPE, stdout=subprocess.PIPE
        )
        self.sequence = 0
        self.messages = []
        self.pending = deque()
        self.timer = threading.Timer(45, self.process.kill)
        self.timer.start()

    def __enter__(self):
        return self

    def __exit__(self, *unused):
        self.timer.cancel()
        if self.process.poll() is None:
            self.process.kill()
        self.process.wait()

    def receive(self):
        length = None
        while True:
            line = self.process.stdout.readline()
            assert line, "adapter closed unexpectedly"
            if line in (b"\r\n", b"\n"):
                break
            if line.lower().startswith(b"content-length:"):
                length = int(line.split(b":", 1)[1])
        assert length is not None
        payload = self.process.stdout.read(length)
        assert len(payload) == length, "truncated DAP response"
        message = json.loads(payload)
        self.messages.append(message)
        return message

    def request(self, command, arguments=None, success=True):
        self.sequence += 1
        message = {"seq": self.sequence, "type": "request", "command": command}
        if arguments is not None:
            message["arguments"] = arguments
        payload = json.dumps(message).encode()
        self.process.stdin.write(
            f"Content-Length: {len(payload)}\r\n\r\n".encode() + payload
        )
        self.process.stdin.flush()
        while True:
            response = self.receive()
            if response.get("request_seq") == self.sequence:
                assert response["success"] is success, response
                return response.get("body", {})
            assert response.get("type") == "event", response
            self.pending.append(response)

    def event(self, *names):
        while True:
            event = self.pending.popleft() if self.pending else self.receive()
            assert event.get("type") == "event", event
            if event.get("event") in names:
                return event
            assert event.get("event") != "terminated", event

    def launch(self, source, **options):
        capabilities = self.request("initialize", {"adapterID": "inspection-test"})
        self.request("launch", {"program": source, "args": ["-std=c++20"], **options})
        self.event("initialized")
        return capabilities

    def finish(self):
        self.request("disconnect", {})
        assert self.process.wait() == 0

    def evaluation_records(self):
        records = [record for message in self.messages
                   if message.get("event") == "clangConstexpr/observations"
                   for record in message["body"]["records"]]
        # Check the ordered updates before collapsing them by record ID.
        active = []
        previous = 0
        for record in records:
            if record["kind"] != "evaluation":
                continue
            if record["status"] == "running":
                assert record["evaluation"] > previous, record
                previous = record["evaluation"]
                assert record["parent"] == (active[-1] if active else ""), record
                active.append(record["id"])
            else:
                assert active.pop() == record["id"], record
        assert previous and not active
        return records
