#!/usr/bin/env python3

import json
import sys


events = json.load(open(sys.argv[1], encoding="utf-8"))["traceEvents"]
slices = [event for event in events if event.get("ph") == "X"]

# Check the fields as one coherent fold record.  FileCheck's DAG checks are
# deliberately reserved for the broad smoke test; they cannot prove that
# fields belong to the same event.
add_folds = [
    event
    for event in slices
    if event.get("cat") == "constexpr.fold" and event.get("name") == "add"
]
assert len(add_folds) == 1, add_folds
add_fold = add_folds[0]
assert add_fold["args"]["status"] == "completed", add_fold
assert add_fold["args"]["source"] == "CallExpr", add_fold
assert add_fold["args"]["value"] == "5", add_fold


def end(event):
    return event["ts"] + event["dur"]


def contains(parent, child):
    return parent["ts"] <= child["ts"] and end(child) <= end(parent)


def children(parent, category=None, name=None):
    return [
        event
        for event in slices
        if event is not parent
        and contains(parent, event)
        and (category is None or event.get("cat") == category)
        and (name is None or event.get("name") == name)
    ]


operators = [
    event
    for event in slices
    if event.get("cat") == "constexpr.expression"
    and event.get("name") in {"+", "<", "&&"}
]
assert operators, "no structured binary-operator slices"
for operator in operators:
    operations = children(operator, "constexpr.operation")
    assert sum(event["name"] != "evaluate" for event in operations) >= 2, operator
    expected_names = {"evaluate rhs", "short-circuit"} \
        if operator["name"] == "&&" else {"evaluate"}
    assert any(
        event["name"] in expected_names
        and event.get("args", {}).get("operator") == operator["name"]
        for event in operations
    ), operator

comparison_evaluations = [
    event
    for operator in operators
    if operator["name"] == "<"
    for event in children(operator, "constexpr.operation", "evaluate")
]
assert comparison_evaluations
assert all(event.get("args", {}).get("result") in {"true", "false"}
           for event in comparison_evaluations)

loads = [
    event
    for event in slices
    if event.get("cat") == "constexpr.operation" and event.get("name") == "load"
]
assert loads and any("result" in event.get("args", {}) for event in loads)

returns = [
    event
    for event in slices
    if event.get("cat") == "constexpr.expression" and event.get("name") == "return"
]
assert returns and all(children(event, "constexpr.operation", "return") == [] for event in returns)
assert any(any(contains(ret, operator) for ret in returns) for operator in operators)

ands = [operator for operator in operators if operator["name"] == "&&"]
assert len(ands) >= 3
outer_and = max(ands, key=lambda event: event["dur"])
assert sum(
    event["name"] == "load"
    for event in children(outer_and, "constexpr.operation")
) >= 4
assert any(contains(ret, outer_and) for ret in returns)

subscripts = [
    event
    for event in slices
    if event.get("cat") == "constexpr.expression"
    and event.get("name") == "subscript"
]
assert subscripts
for subscript in subscripts:
    operations = children(subscript, "constexpr.operation")
    assert any(event["name"] == "index" for event in operations)
    assert any(event["name"] == "load" for event in operations)
    assert all(event["name"] != "evaluate" for event in operations)

conditions = [event for event in operators if event["name"] == "<"]
loops = [
    event
    for event in slices
    if event.get("cat") == "constexpr.control" and event.get("name") == "for"
]
assert conditions and loops
assert all(any(contains(loop, condition) for loop in loops) for condition in conditions)

ifs = [
    event
    for event in slices
    if event.get("cat") == "constexpr.control" and event.get("name") == "if"
]
assert ifs and all(any(contains(loop, branch) for loop in loops) for branch in ifs)

branches = [
    event
    for event in slices
    if event.get("cat") == "constexpr.operation"
    and event.get("name") in {"branch taken", "branch not taken"}
]
assert {event["args"]["branchTaken"] for event in branches} == {True, False}
assert {event.get("cname") for event in branches} == {"rail_response", "rail_idle"}

for loop in loops:
    loop_ifs = [branch for branch in ifs if contains(loop, branch)]
    loop_conditions = [
        condition
        for condition in conditions
        if contains(loop, condition)
        and not any(contains(branch, condition) for branch in loop_ifs)
    ]
    increments = children(loop, "constexpr.expression", "++")
    initializers = children(loop, "constexpr.expression", "initialize i")
    assert len(initializers) == 1
    assert len(increments) >= 2, "loop iterations were merged"
    assert len(loop_ifs) == len(increments)
    assert len(loop_conditions) == len(increments) + 1
    break
else:
    raise AssertionError("for loop has no repeated condition/increment pattern")

templates = [
    event for event in slices if event.get("cat") == "constexpr.template"
]
assert all(event.get("name") != "template instantiation" for event in templates)
outers = [event for event in templates if "outer" in event.get("name", "")]
inners = [event for event in templates if "inner" in event.get("name", "")]
assert outers and inners
assert any(contains(outer, inner) for outer in outers for inner in inners)

contexts = [
    event for event in templates if event.get("args", {}).get("contextual")
]
assert contexts, "no evaluation retained its active template context"
assert any(
    child.get("cat") in {"constexpr.evaluation", "constexpr.fold"}
    and child.get("args", {}).get("id") == context.get("args", {}).get("evaluation")
    for context in contexts
    for child in children(context)
), "template context does not enclose its constant evaluation"
