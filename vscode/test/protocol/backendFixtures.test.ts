import { test } from 'node:test';
import * as assert from 'node:assert/strict';
import * as fs from 'node:fs';
import * as path from 'node:path';
import { createHash } from 'node:crypto';
import { EvaluationStore } from '../../src/core/evaluationStore.js';
import { normalizeMemory } from '../../src/core/memoryModel.js';
import { replaySources } from '../../src/core/observationInsight.js';
import { DebuggerClient } from '../../src/protocol/client.js';
import { object, capabilities, stopInfo, record } from '../../src/protocol/inspection.js';
import { bytecodeListing, opcode, opcodeResult } from '../../src/protocol/responses.js';

// Backend owns these source-derived examples. They are read-only consumer
// compatibility checks, not native runtime captures or VM layout assertions.
const directory = path.resolve(__dirname, '../../../../constexpr-todos/contracts/backend');
function fixture(name: string): unknown { return JSON.parse(fs.readFileSync(path.join(directory, `${name}.json`), 'utf8')); }
function store() {
  const value = new EvaluationStore(); assert.equal(value.begin(fixture('run-begin')), true); return value;
}
const runId = 'fixture-launch:1';

test('backend fixture negotiation and restored stops use inspection v1', () => {
  const initialize = fixture('initialize'); assert.ok(object(initialize));
  assert.deepEqual(capabilities(initialize.clangConstexpr), { version: 1, observations: true, replay: 'reexecute', memoryVersion: 1, bytecode: true });
  assert.equal(stopInfo(fixture('stopped')).clangConstexprStopId, '8');
  assert.equal(stopInfo(fixture('restored-stopped')).clangConstexprRunId?.startsWith('fixture-launch:'), true);
});
test('backend observation upserts retain values, roles and source provenance', () => {
  const value = store(); value.append(fixture('observations')); value.finish(fixture('run-completed'));
  const run = value.runs.get(runId); assert.ok(run);
  assert.equal(run.records.size, 4); assert.equal(run.records.get('r:12')?.value, 'true');
  assert.equal(run.records.get('p:12:20')?.valueRole, 'returned');
  assert.equal(run.records.get('p:12:21')?.reuse, 'constantExprResult');
  assert.equal(run.records.get('r:12')?.templateContext[0]?.name, 'sum');
  assert.deepEqual(value.traces.trace(runId, 'r:12')?.sequence.map((point) => point.item.depth), [1, 1, 1]);
  const digest = createHash('sha256').update(fs.readFileSync(path.join(directory, 'inspection.cpp'))).digest('hex');
  assert.equal(replaySources(run, (file) => file).get('/project/inspection.cpp'), digest);
  assert.equal(value.at('/project/inspection.cpp', 3, 16).length, 2);
});
test('legacy and unavailable-location fixtures remain compatible', () => {
  const value = store(); assert.equal(value.append(fixture('observations-legacy')), true);
  assert.deepEqual(value.runs.get(runId)?.limits, {});
  const unavailable = fixture('observations-unavailable-location'); assert.ok(object(unavailable) && Array.isArray(unavailable.records));
  assert.equal(record(unavailable.records[0]), undefined);
  assert.equal(value.append(unavailable), true);
  value.append(fixture('observations')); assert.equal(value.runs.get(runId)?.records.size, 4);
});
test('all backend truncation reasons persist through drains and final events', () => {
  for (const reason of ['records', 'updates', 'instructionAssociations', 'roots'] as const) {
    const value = store(); value.append(fixture(`observations-truncated-${reason}`));
    assert.equal(value.runs.get(runId)?.truncation[reason], true);
    value.append(fixture('observations-after-drain')); value.finish(fixture('run-partial'));
    assert.equal(value.runs.get(runId)?.truncation[reason], true);
    assert.equal(value.runs.get(runId)?.truncated, true);
    assert.equal(value.runs.get(runId)?.limits[reason], reason === 'updates' ? 400000 : 50000);
  }
});
test('backend memory uses opaque DAP frame handles and stop-local pointer links', async () => {
  const client = new DebuggerClient(async (command) => command === 'stackTrace' ? fixture('stack-trace') : fixture('memory'));
  const frame = await client.topFrame(); assert.equal(frame, 4097);
  const snapshot = await client.memory('8'), model = normalizeMemory(snapshot);
  assert.equal(model.frames[0]?.id, frame); assert.equal(model.objects.find((item) => item.name === 'n')?.frameId, frame);
  assert.equal(model.objects.find((item) => item.name === 'values')?.pointer?.targetId, 'object:5');
  const uninitialized = model.objects.find((item) => item.name === 'total'); assert.ok(uninitialized);
  assert.equal(uninitialized.alive, true); assert.equal(uninitialized.initialized, false);
  const preview = normalizeMemory(fixture('memory-with-bytes-and-deleted'));
  assert.deepEqual(preview.objects.find((item) => item.kind === 'operand')?.bytes, ['02', '00', '00', '00']);
  assert.deepEqual(preview.objects.find((item) => !item.alive)?.bytes, []);
});
test('backend bytecode has a stop identity and no runId requirement', async () => {
  const raw = fixture('bytecode'); assert.ok(object(raw)); assert.equal(raw.runId, undefined);
  const listing = bytecodeListing(raw); assert.equal(listing.instructions.length, 2); assert.equal(listing.instructions[1]?.location, undefined);
  const client = new DebuggerClient(async () => raw);
  assert.equal((await client.bytecode('8', 4097)).function, 'sum');
  await assert.rejects(client.bytecode('7', 4097), /another stop/);
});
test('backend atomic and expired-handle failures reach lifecycle handling', async () => {
  for (const name of ['atomic-bytecode-response', 'expired-bytecode-response', 'expired-variables-response']) {
    const pair = fixture(name); assert.ok(object(pair) && object(pair.response) && typeof pair.response.message === 'string');
    const failure = new Error(pair.response.message);
    const client = new DebuggerClient(async (command) => {
      if (command === 'scopes') return fixture('scopes');
      throw failure;
    });
    if (name === 'expired-variables-response') await assert.rejects(client.frameVariables(4097), (error) => error === failure);
    else await assert.rejects(client.bytecode('8', name.startsWith('atomic') ? 4100 : 4097), (error) => error === failure);
  }
  const client = new DebuggerClient(async (command) => command === 'scopes' ? fixture('atomic-scopes') : { variables: [] });
  assert.deepEqual([...await client.frameVariables(4100)], []);
});
test('backend opcode display IDs stay separate from observation/root IDs', () => {
  const batch = fixture('opcodes'); assert.ok(object(batch) && Array.isArray(batch.opcodes) && Array.isArray(batch.results));
  const row = opcode(batch.opcodes[0]), result = opcodeResult(batch.results[0]); assert.ok(row && result);
  assert.equal(row.evaluation, 4); assert.equal(result.evaluation, 4);
  assert.equal(row.depth, 1);
  assert.equal(normalizeMemory(fixture('memory')).evaluation, 12);
});

test('backend byte budgets preserve accepted records and partial completed runs', () => {
  for (const reason of ['retainedBytes', 'batchBytes'] as const) {
    const value = store(); value.append(fixture('observations'));
    const accepted = value.get(runId, 'r:12')?.item.value;
    assert.equal(value.append(fixture(`observations-truncated-${reason}`)), true);
    assert.equal(value.runs.get(runId)?.truncation[reason], true);
    assert.equal(value.runs.get(runId)?.limits[reason], reason === 'retainedBytes' ? 16777216 : 4194304);
    assert.equal(value.get(runId, 'r:12')?.item.value, accepted);
    value.append(fixture('observations-after-byte-drain'));
    assert.equal(value.runs.get(runId)?.truncation.batchBytes, true);
    value.finish(fixture('run-completed-byte-budget'));
    assert.equal(value.runs.get(runId)?.phase, 'completed'); assert.equal(value.runs.get(runId)?.truncated, true);
    assert.equal(value.runs.get(runId)?.truncation[reason], true);
    assert.equal(value.runs.get(runId)?.records.size, 4);
  }
});

test('metadata-only backend batches expose newly partial activity before run end', () => {
  const value = store(); value.append(fixture('observations'));
  const before = value.runs.get(runId); assert.ok(before);
  const accepted = [...before.records.values()];
  assert.equal(before.phase, 'running'); assert.equal(before.truncated, false);
  assert.equal(value.append(fixture('observations-metadata-only')), true);
  const current = value.runs.get(runId); assert.ok(current);
  assert.equal(current.phase, 'running'); assert.equal(current.truncated, true);
  assert.equal(current.truncation.instructionAssociations, true);
  assert.deepEqual([...current.records.values()], accepted);
  assert.equal(value.append(fixture('observations-metadata-only')), true);
  assert.deepEqual([...current.records.values()], accepted);
  assert.equal(value.at('/project/inspection.cpp', 3, 16).length, 2);
});
