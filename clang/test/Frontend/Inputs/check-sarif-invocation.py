import datetime
import json
import os
from pathlib import Path
import re
import sys

with open(sys.argv[1]) as output:
    document, _ = json.JSONDecoder().raw_decode(output.read().lstrip())
assert len(document["runs"]) == 1
invocations = document["runs"][0]["invocations"]
assert len(invocations) == 1
invocation = invocations[0]
assert invocation["executionSuccessful"] == (sys.argv[3] == "true")
arguments = invocation["arguments"]
assert "-cc1" in arguments
# The driver can render joined -D options as two cc1 arguments.
assert "-DVALUE=a b" in arguments or any(
    arguments[i : i + 2] == ["-D", "VALUE=a b"]
    for i in range(len(arguments) - 1)
)
assert sys.argv[2] in arguments

assert arguments[0]
expected_directory = Path(sys.argv[4] if len(sys.argv) > 4 else os.getcwd())
assert invocation["workingDirectory"]["uri"] == expected_directory.resolve().as_uri()
for key in ("startTimeUtc", "endTimeUtc"):
    assert re.fullmatch(r"\d{4}-\d{2}-\d{2}T\d{2}:\d{2}:\d{2}Z", invocation[key])
    datetime.datetime.strptime(invocation[key], "%Y-%m-%dT%H:%M:%SZ")
assert invocation["startTimeUtc"] <= invocation["endTimeUtc"]
