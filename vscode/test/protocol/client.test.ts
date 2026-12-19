
import { test } from "node:test";
import * as assert from "node:assert/strict";
import { DebuggerClient } from "../../src/protocol/client.js";

test("inspection requests preserve version, frame and stop identity", async () => {
  const calls: [string, unknown][] = [];
  const response = { version: 1, runId: "run", stopId: "stop-7", evaluation: 1, frames: [], objects: [] };
  const client = new DebuggerClient(async (command, args) => { calls.push([command, args]); return command === "clangConstexpr/bytecode" ? { version: 1, function: "f", instructions: [], truncated: false } : response; });
  assert.equal((await client.memory("stop-7", true)).stopId, response.stopId);
  assert.equal((await client.bytecode("stop-7", 3)).function, "f");
  await client.setStackValue("stop-7", 2, "n + 1");
  await client.setStepGranularity("opcode");
  assert.deepEqual(calls, [
    ["clangConstexpr/memory", { version: 1, stopId: "stop-7", includeBytes: true }],
    ["clangConstexpr/bytecode", { version: 1, stopId: "stop-7", frameId: 3 }],
    ["clangConstexpr/setStackValue", { index: 2, value: "n + 1", stopId: "stop-7" }],
    ["clangConstexpr/setStepGranularity", { granularity: "opcode" }],
  ]);
});

test("frame variables use selected-frame scopes without evaluating expressions", async () => {
  const calls: [string, unknown][] = [];
  const client = new DebuggerClient(async (command, args) => {
    calls.push([command, args]);
    if (command === "scopes") return { scopes: [
      { name: "Locals", variablesReference: 1003 },
      { name: "Arguments", variablesReference: 2003 },
      { name: "Evaluation", variablesReference: 3003 },
    ] };
    return "variablesReference" in args && args.variablesReference === 1003 ? { variables: [
      { name: "n", value: "local" }, { name: "unavailable" },
    ] } : { variables: [{ name: "n", value: "argument" }, { name: "m", value: "17" }] };
  });
  assert.deepEqual([...await client.frameVariables(3)], [["n", "local"], ["m", "17"]]);
  assert.deepEqual(calls, [
    ["scopes", { frameId: 3 }],
    ["variables", { variablesReference: 1003 }],
    ["variables", { variablesReference: 2003 }],
  ]);
});

test("request failures reach the host's lifecycle handling", async () => {
  const failure = new Error("stop expired");
  const client = new DebuggerClient(async () => { throw failure; });
  await assert.rejects(client.memory("old"), (error) => error === failure);
  await assert.rejects(client.frameVariables(2), (error) => error === failure);
});

test('malformed external replies fail before reaching controllers', async () => {
  for (const reply of [null, [], 'not a response', { version: 1 }, { version: 99, objects: [], frames: [] }]) {
    const client = new DebuggerClient(async () => reply);
    await assert.rejects(client.memory('stop'), /Unsupported/);
    await assert.rejects(client.bytecode('stop', 4001), /Unsupported/);
    await assert.rejects(client.frameVariables(4001), /Invalid DAP/);
  }
  const client = new DebuggerClient(async () => ({ version: 1, function: 'f', instructions: [{ offset: -1, text: 'bad' }] }));
  await assert.rejects(client.bytecode('stop', 4001), /Invalid bytecode/);
});

test('top frame is an opaque adapter handle rather than a VM index', async () => {
  const calls: [string, unknown][] = [];
  const client = new DebuggerClient(async (command, args) => {
    calls.push([command, args]); return { stackFrames: [{ id: 4097 }] };
  });
  assert.equal(await client.topFrame(7), 4097);
  assert.deepEqual(calls, [['stackTrace', { threadId: 7, startFrame: 0, levels: 1 }]]);
});

test('inline locals win over arguments, while ambiguous shadowed locals are omitted', async () => {
  const client = new DebuggerClient(async (command, args) => {
    if (command === 'scopes') return { scopes: [{ name: 'Arguments', variablesReference: 2 }, { name: 'Locals', variablesReference: 1 }] };
    return 'variablesReference' in args && args.variablesReference === 1
      ? { variables: [{ name: 'n', value: 'inner' }, { name: 'ambiguous', value: 'outer' }, { name: 'ambiguous', value: 'inner' }] }
      : { variables: [{ name: 'n', value: 'argument' }, { name: 'ambiguous', value: 'argument' }, { name: 'm', value: '17' }] };
  });
  assert.deepEqual([...await client.frameVariables(4097)], [['n', 'inner'], ['m', '17']]);
});
