import { memorySnapshot } from "../../src/protocol/responses.js";
import { test } from "node:test";
import * as assert from "node:assert/strict";
import { EvaluationStore } from "../../src/core/evaluationStore.js";
import { record, contains, location } from "../../src/protocol/inspection.js";
import { normalizeMemory } from "../../src/core/memoryModel.js";
const digest = "a".repeat(64);
const at = (path = "/include/shared.h", line = 4) => ({ source: { path }, line, column: 3, endLine: line, endColumn: 12, digest });
const root = (id = "r:1", value = "3") => ({ id, kind: "evaluation", name: "compute<int>()", status: "completed", parent: "", location: at(), value });
const start = (store: EvaluationStore, runId: string, tu = "/project/a.cpp") => store.begin({ version: 1, runId, translationUnit: tu, arguments: ["-std=c++20"] }, { type: "clang-constexpr", program: tu });
const append = (store: EvaluationStore, runId: string, records: unknown[]) => store.append({ version: 1, runId, records });

test("same header location retains separate TU runs and repeated occurrences", () => {
  const store = new EvaluationStore();
  start(store, "a"); start(store, "b", "/project/b.cpp");
  append(store, "a", [root(), root("r:2", "8")]); append(store, "b", [root("r:1", "13")]);
  assert.deepEqual(store.at("/include/shared.h", 4, 5).map(({ item }) => item.value), ["3", "8", "13"]);
  append(store, "a", [{ ...root(), value: "5" }]);
  assert.equal(store.inFile("/include/shared.h").length, 3);
  assert.equal(store.get("a", "r:1")?.item.value, "5");
});

test("run eviction removes obsolete source entries", () => {
  const store = new EvaluationStore({ maxRuns: 1 });
  start(store, "old"); append(store, "old", [root()]);
  start(store, "new");
  assert.equal(store.inFile("/include/shared.h").length, 0);
  assert.equal(store.runs.has("old"), false);
});

test("bounds are half open and malformed ranges are rejected", () => {
  assert.equal(contains(at(), 4, 3), true); assert.equal(contains(at(), 4, 12), false);
  assert.equal(contains(at(), 5, 3), false);
  assert.equal(location({ ...at(), endColumn: 1 }), undefined);
  assert.equal(record({ ...root(), location: { ...at(), digest: "invalid" } }), undefined);
  assert.equal(record({ ...root(), kind: "executeCommand" }), undefined);
});

test("protocol versions and record limits are explicit", () => {
  const store = new EvaluationStore({ maxRecords: 1 });
  assert.equal(store.begin({ version: 99, runId: "a", translationUnit: "/a" }), false);
  start(store, "a"); append(store, "a", [root(), root("r:2")]);
  assert.equal(store.runs.get("a")?.records.size, 1);
  assert.equal(store.runs.get("a")?.truncated, true);
  append(store, "a", [{ ...root(), value: "updated" }]);
  assert.equal(store.get("a", "r:1")?.item.value, "updated");
});

test("archives round trip without live AST or session handles", () => {
  const store = new EvaluationStore(); start(store, "a"); append(store, "a", [root()]);
  store.finish({ version: 1, runId: "a", phase: "completed", sources: [{ path: "/include/shared.h", digest }] });
  const restored = new EvaluationStore(); restored.restore(JSON.parse(JSON.stringify(store.snapshot())));
  assert.equal(restored.get("a", "r:1")?.item.value, "3");
  assert.deepEqual(restored.runs.get("a")?.sources, [{ path: "/include/shared.h", digest }]);
  assert.equal(restored.runs.get("a")?.launch?.program, "/project/a.cpp");
});

test("provenance traversal terminates for malformed cycles and incomplete parents", () => {
  const store = new EvaluationStore(); start(store, "a");
  append(store, "a", [{ ...root(), parent: "r:2" }, { ...root("r:2"), parent: "r:1" }]);
  assert.equal(store.lineage("a", "r:1").length, 2);
  assert.deepEqual(store.lineage("a", "absent"), []);
});

test("host-injected path canonicalization leaves model editor-independent", () => {
  const store = new EvaluationStore({ fileKey: (value) => value.toLowerCase() });
  start(store, "a"); append(store, "a", [root()]);
  assert.equal(store.at("/INCLUDE/SHARED.H", 4, 5).length, 1);
});

const snapshot = (evaluation = 1, value = "3") => memorySnapshot({ version: 1, runId: "run", stopId: "1", evaluation,
  frames: [{ id: 1, name: "compute" }], objects: [{ id: "a", kind: "local", name: "n", type: "int", value,
    storageBytes: 16, frameId: 1, alive: true }, { id: "b", kind: "allocation", name: "new[]", type: "int", value: "[1, 2]",
    storageBytes: 64, alive: true }] });

test("memory comparisons do not cross evaluation or TU lifetimes", () => {
  const before = normalizeMemory(snapshot());
  const changed = normalizeMemory(snapshot(1, "4"), before);
  assert.equal(changed.changedCount, 1);
  const reset = normalizeMemory(snapshot(2, "4"), before);
  assert.equal(reset.changedCount, 0); assert.equal(reset.evaluationChanged, true);
  const otherRun = normalizeMemory({ ...snapshot(1, "4"), runId: "other" }, before);
  assert.equal(otherRun.changedCount, 0);
});

test("raw host address reuse is never treated as persistent heap identity", () => {
  const before = normalizeMemory(snapshot());
  const after = snapshot(); const allocation = after.objects[1]; assert.ok(allocation); allocation.value = "[9, 9]";
  assert.equal(normalizeMemory(after, before).objects[1]?.changed, false);
});

test("memory decoder bounds byte payloads and resolves only valid stop-local links", () => {
  const raw = snapshot(); const first = raw.objects[0]; assert.ok(first); first.pointer = { targetId: "missing", kind: "object" };
  first.data = "A".repeat(100000);
  const model = normalizeMemory(raw);
  assert.deepEqual(model.objects[0]?.bytes, []);
  assert.equal(model.objects[0]?.pointer?.targetId, undefined);
  assert.throws(() => normalizeMemory({ version: 0 }), /Unsupported/);
});


test("a use site in another file cannot match the same line number in a header", () => {
  const store = new EvaluationStore(); start(store, "a");
  append(store, "a", [{ ...root(), requiredAt: at("/project/a.cpp", 12) }]);
  assert.equal(store.at("/include/shared.h", 12, 5).length, 0);
  assert.equal(store.at("/project/a.cpp", 12, 5).length, 1);
});


test("workspace retention has a total record budget across runs", () => {
  const store = new EvaluationStore({ maxRecords: 2, maxTotalRecords: 3 });
  start(store, "a"); append(store, "a", [root(), root("r:2")]);
  start(store, "b"); append(store, "b", [root(), root("r:2")]);
  assert.equal(store.runs.has("a"), false);
  assert.equal(store.inFile("/include/shared.h").length, 2);
});

test('upserts replace both source indexes when locations move or disappear', () => {
  const store = new EvaluationStore(); start(store, 'a');
  append(store, 'a', [{ ...root(), requiredAt: at('/project/a.cpp', 12) }]);
  append(store, 'a', [{ ...root(), location: at('/include/other.h', 8) }]);
  assert.equal(store.inFile('/include/shared.h').length, 0);
  assert.equal(store.inFile('/project/a.cpp').length, 0);
  assert.equal(store.at('/include/other.h', 8, 4).length, 1);
  append(store, 'a', [{ ...root(), location: undefined, requiredAt: at('/project/b.cpp', 20) }]);
  assert.equal(store.inFile('/include/other.h').length, 0);
  assert.equal(store.at('/project/b.cpp', 20, 4).length, 1);
});

test('archive corruption is isolated and cannot replace a live run', () => {
  const store = new EvaluationStore(); start(store, 'a'); append(store, 'a', [root()]);
  store.restore({ version: 1, runs: [null, { id: 'bad' }, { id: 'a', translationUnit: '/other.cpp', records: [root('r:2')] },
    { id: 'b', translationUnit: '/b.cpp', records: [null, root()], sources: [null, { path: '/wrong', digest: false }], phase: 'running' }] });
  assert.equal(store.get('a', 'r:1')?.item.value, '3'); assert.equal(store.get('a', 'r:2'), undefined);
  assert.equal(store.runs.get('a')?.translationUnit, '/project/a.cpp');
  assert.equal(store.runs.get('b')?.phase, 'interrupted'); assert.deepEqual(store.runs.get('b')?.sources, []);
});

test('modification events keep source manifests and replay provenance', () => {
  const store = new EvaluationStore(); start(store, 'a');
  store.finish({ version: 1, runId: 'a', phase: 'completed', sources: [{ path: '/a', digest }] });
  store.finish({ version: 1, runId: 'a', phase: 'modified', modified: true });
  assert.deepEqual(store.runs.get('a')?.sources, [{ path: '/a', digest }]);
  assert.equal(store.runs.get('a')?.modified, true); assert.equal(store.runs.get('a')?.phase, 'completed');
});

test('UTF-16 source ranges remain physical half-open columns', () => {
  const store = new EvaluationStore(); start(store, 'unicode', '/project/例.cpp');
  // The astral character before the selected identifier occupies two UTF-16 units.
  const column = 'auto 🌱 = '.length + 1;
  append(store, 'unicode', [{ ...root(), location: { ...at('/project/例.cpp'), column, endColumn: column + 2 }, name: '数値' }]);
  assert.equal(store.at('/project/例.cpp', 4, column).length, 1);
  assert.equal(store.at('/project/例.cpp', 4, column + 2).length, 0);
});

test('observation metadata is cumulative, validated and optional in v1', () => {
  const store = new EvaluationStore(); start(store, 'a');
  store.append({ version: 1, runId: 'a', records: [root()], limits: { roots: 4, records: 4, updates: -1, instructionAssociations: '4' },
    truncation: { updates: true, roots: 'true' }, truncated: true });
  store.append({ version: 1, runId: 'a', records: [], truncation: { updates: false, roots: true } });
  assert.deepEqual(store.runs.get('a')?.limits, { roots: 4, records: 4 });
  assert.deepEqual(store.runs.get('a')?.truncation, { updates: true, roots: true });
  assert.equal(store.runs.get('a')?.truncated, true);
});

test('additive byte budgets validate and remain cumulative across replacement and drains', () => {
  const store = new EvaluationStore(); start(store, 'a'); append(store, 'a', [root()]);
  store.append({ version: 1, runId: 'a', records: [], limits: { retainedBytes: 16777216, batchBytes: 4194304 }, truncation: { retainedBytes: true } });
  store.append({ version: 1, runId: 'a', records: [{ ...root(), value: 'updated' }], limits: { retainedBytes: -1, batchBytes: 'bad' },
    truncation: { retainedBytes: false, batchBytes: true }, truncated: true });
  store.finish({ version: 1, runId: 'a', phase: 'incomplete', truncation: { batchBytes: false } });
  assert.deepEqual(store.runs.get('a')?.limits, { retainedBytes: 16777216, batchBytes: 4194304 });
  assert.deepEqual(store.runs.get('a')?.truncation, { retainedBytes: true, batchBytes: true });
  assert.equal(store.get('a', 'r:1')?.item.value, 'updated'); assert.equal(store.runs.get('a')?.truncated, true);
});

test('accepted observations retain complete names and values beyond display limits', () => {
  const store = new EvaluationStore(); start(store, 'a');
  const value = '7'.repeat(20000), name = 'f'.repeat(5000);
  append(store, 'a', [{ ...root(), name, value }]);
  assert.equal(store.get('a', 'r:1')?.item.value, value); assert.equal(store.get('a', 'r:1')?.item.name, name);
  const restored = new EvaluationStore(); restored.restore(store.snapshot());
  assert.equal(restored.get('a', 'r:1')?.item.value, value);
});
