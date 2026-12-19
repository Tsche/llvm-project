import { test } from 'node:test';
import * as assert from 'node:assert/strict';
import { EvaluationStore } from '../../src/core/evaluationStore.js';
import { EvaluationGraph } from '../../src/core/evaluationGraph.js';
import { evaluationGraphState } from '../../src/protocol/evaluationGraph.js';
const file = '/main.cpp', digest = 'a'.repeat(64);
const location = (line: number) => ({ source: { path: file }, line, column: 1, endLine: line, endColumn: 20, digest });
const root = (evaluation: number, status = 'running') => ({ id: `root:${evaluation}`, evaluation, kind: 'evaluation', name: 'compute<4>()', status,
  mode: 'constantExpression', evaluationKind: 'expression', location: location(1) });
const point = (evaluation: number, instruction: number, depth: number, value = String(instruction)) => ({ id: `point:${evaluation}:${instruction}`,
  evaluation, instruction, depth, parent: `root:${evaluation}`, kind: 'expression', name: `work(${instruction})`, status: 'observed', value,
  location: location(instruction + 10), replay: { evaluation, instruction, location: `point:${instruction}`, group: `group:${instruction}` } });
const launch = { type: 'clang-constexpr', request: 'launch', name: 'Compile', args: ['-std=c++20'] };
function begin(store: EvaluationStore, runId: string, evaluation: number, status = 'running'): void {
  assert.ok(store.begin({ version: 1, runId, translationUnit: file, arguments: ['-std=c++20'] }, launch));
  store.append({ version: 1, runId, records: [root(evaluation, status)] });
}
function append(store: EvaluationStore, runId: string, records: unknown[]): void { assert.ok(store.append({ version: 1, runId, records })); }
function previous() {
  const store = new EvaluationStore(); begin(store, 'old', 7);
  append(store, 'old', [point(7, 0, 1), point(7, 1, 2), point(7, 2, 2), point(7, 3, 1), point(7, 4, 2), root(7, 'completed')]);
  store.finish({ version: 1, runId: 'old', phase: 'completed' });
  const graph = new EvaluationGraph(store); begin(store, 'new', 99); graph.beginExecution('new');
  return { store, graph };
}
test('trace topology appends VM-depth nesting and updates values without replacing nodes', () => {
  const { store } = previous(), trace = store.traces.trace('old', 'root:7'); assert.ok(trace);
  assert.equal(trace.points.size, 6);
  assert.equal(trace.points.get('point:7:1')?.parent, 'point:7:0');
  assert.equal(trace.points.get('point:7:2')?.parent, 'point:7:0');
  assert.equal(trace.points.get('point:7:3')?.parent, 'root:7');
  assert.equal(trace.points.get('point:7:4')?.parent, 'point:7:3');
  const before = trace.points.get('point:7:4'); append(store, 'old', [point(7, 4, 2, 'updated')]);
  assert.equal(trace.points.get('point:7:4'), before); assert.equal(before?.item.value, 'updated');
  assert.equal(trace.sequence.length, 5); assert.equal(store.traces.descendants(trace).length, 6);
});
test('running evaluation recalls the complete prior graph and confirms nodes incrementally', () => {
  const { store, graph } = previous();
  let state = graph.snapshot(1); assert.equal(state.nodes.filter((node) => node.origin === 'recalled').length, 5);
  assert.match(state.trace, /0 observed.*5 from previous/);
  const future = state.nodes.find((node) => node.label === 'work(3)'); assert.ok(future);
  assert.equal(graph.target(future.key)?.entry.run.id, 'old');
  append(store, 'new', [point(99, 0, 1), point(99, 1, 2), point(99, 2, 2)]); graph.updateExecution();
  graph.stopped('new', location(1), location(12), 2, 2); state = graph.snapshot(2);
  assert.equal(state.nodes.filter((node) => node.origin === 'recalled').length, 2);
  assert.equal(state.nodes.find((node) => node.current)?.stackDepth, 2);
  assert.equal(graph.target(state.current ?? '')?.entry.item.id, 'point:99:2');
  assert.match(state.trace, /Paused.*3 observed.*2 from previous.*stack depth 2/);
  graph.continued('new'); append(store, 'new', [point(99, 3, 1)]); graph.updateExecution(); state = graph.snapshot(3);
  assert.equal(state.current, undefined); assert.ok(state.nodes.every((node) => !node.current));
  assert.equal(state.nodes.find((node) => node.key === future.key)?.origin, 'observed');
  assert.equal(graph.target(future.key)?.entry.run.id, 'new'); assert.equal(graph.target(future.key)?.entry.item.replay?.evaluation, 99);
  assert.deepEqual(evaluationGraphState(state), state);
});
test('a mismatched prefix folds earlier work, drops the old future and grows the actual continuation', () => {
  const { store, graph } = previous(); graph.snapshot(1);
  append(store, 'new', [point(99, 0, 1), point(99, 1, 2, 'different'), point(99, 2, 2)]);
  graph.stopped('new', location(1), location(12), 2, 2); let state = graph.snapshot(2);
  assert.match(state.trace, /previous evaluation differs/); assert.ok(!state.nodes.some((node) => node.origin === 'recalled'));
  const folded = state.nodes.find((node) => node.origin === 'folded'); assert.ok(folded); assert.equal(folded.folded, 1);
  assert.ok(state.nodes.some((node) => node.current));
  graph.continued('new'); append(store, 'new', [point(99, 3, 1, 'fresh continuation')]); graph.updateExecution(); state = graph.snapshot(3);
  assert.ok(state.nodes.some((node) => node.value === 'fresh continuation' && node.origin === 'observed'));
  graph.expand(folded.key); state = graph.snapshot(4);
  assert.ok(state.nodes.some((node) => node.value === 'different')); assert.ok(!state.nodes.some((node) => node.origin === 'folded'));
});
test('archive restoration recalls full graphs beyond the old neighborhood and preserves depth', () => {
  const store = new EvaluationStore(); begin(store, 'old', 7);
  append(store, 'old', [...Array.from({ length: 160 }, (_, n) => point(7, n, n % 2 + 1)), root(7, 'completed')]);
  store.finish({ version: 1, runId: 'old', phase: 'completed' });
  const restored = new EvaluationStore(); restored.restore(JSON.parse(JSON.stringify(store.snapshot())));
  const trace = restored.traces.trace('old', 'root:7'); assert.ok(trace); assert.equal(restored.traces.descendants(trace).length, 161);
  const graph = new EvaluationGraph(restored), entry = restored.get('old', 'root:7'); assert.ok(entry); graph.open(entry);
  let state = graph.snapshot(1); assert.equal(state.nodes.length, 161); assert.ok(!state.limited);
  begin(restored, 'new', 99); graph.beginExecution('new'); state = graph.snapshot(2);
  assert.equal(state.nodes.filter((node) => node.origin === 'recalled').length, 160);
  assert.ok(state.nodes.some((node) => node.stackDepth === 2));
});
test('out-of-order parents, reordered instructions and retention do not lose or resurrect trace nodes', () => {
  const store = new EvaluationStore({ maxRuns: 2 });
  store.begin({ version: 1, runId: 'a', translationUnit: file });
  append(store, 'a', [point(1, 2, 2), point(1, 0, 1), root(1), point(1, 1, 2)]);
  const trace = store.traces.trace('a', 'root:1'); assert.ok(trace);
  assert.deepEqual(trace.sequence.map((point) => point.item.instruction), [0, 1, 2]);
  assert.equal(trace.points.get('point:1:2')?.parent, 'point:1:0');
  begin(store, 'b', 2); begin(store, 'c', 3); assert.equal(store.traces.trace('a', 'root:1'), undefined);
  store.clear(); assert.equal(store.traces.trace('c', 'root:3'), undefined);
});
test('large retained graphs are explicitly folded and remain reachable without clipping the history', () => {
  const store = new EvaluationStore(); begin(store, 'a', 1);
  append(store, 'a', [...Array.from({ length: 700 }, (_, n) => point(1, n, 1)), root(1, 'completed')]);
  const graph = new EvaluationGraph(store), entry = store.get('a', 'root:1'); assert.ok(entry); graph.open(entry);
  let state = graph.snapshot(1); const tail = state.nodes.find((node) => node.origin === 'folded'); assert.ok(tail);
  assert.ok(state.nodes.length <= 512);
  graph.search('work(699)'); state = graph.snapshot(2);
  assert.equal(state.matches, 1); assert.ok(state.nodes.some((node) => node.label === 'work(699)' && node.matches));
  graph.search(''); state = graph.snapshot(3);
  const restoredTail = state.nodes.find((node) => node.origin === 'folded'); assert.ok(restoredTail);
  graph.expand(restoredTail.key); state = graph.snapshot(4);
  assert.ok(state.nodes.some((node) => node.label === 'work(699)'));
  const trace = store.traces.trace('a', 'root:1'); assert.ok(trace); assert.equal(trace.sequence.length, 700);
});

test('deep stops retain the evaluation root, current depth and a folded path rather than clipping the root', () => {
  const store = new EvaluationStore(); begin(store, 'deep', 1);
  append(store, 'deep', Array.from({ length: 650 }, (_, n) => point(1, n, n + 1)));
  const graph = new EvaluationGraph(store); graph.beginExecution('deep'); graph.stopped('deep', location(1), location(659), 649, 650);
  const state = graph.snapshot(1);
  assert.ok(state.nodes.some((node) => node.key === 'record:root:1'));
  assert.equal(state.nodes.find((node) => node.current)?.stackDepth, 650);
  assert.ok(state.nodes.some((node) => node.origin === 'folded' && node.folded === 618));
  assert.ok(state.nodes.length < 50); assert.deepEqual(evaluationGraphState(state), state);
});

test('a stop preceding its observation is a transient marker, never a fabricated result or archived VM state', () => {
  const store = new EvaluationStore(); begin(store, 'a', 1);
  const graph = new EvaluationGraph(store); graph.beginExecution('a'); graph.stopped('a', location(1), location(50), 5, 3);
  let state = graph.snapshot(1); const pending = state.nodes.find((node) => node.current); assert.ok(pending);
  assert.equal(pending.origin, 'cursor'); assert.equal(pending.value, undefined); assert.equal(state.replay, false);
  assert.equal(store.runs.get('a')?.records.size, 1); assert.ok(!JSON.stringify(store.snapshot()).includes('Current breakpoint'));
  append(store, 'a', [{ ...point(1, 5, 3), location: location(50) }]); graph.updateExecution(); state = graph.snapshot(2);
  assert.equal(state.nodes.find((node) => node.current)?.origin, 'observed'); assert.ok(!state.nodes.some((node) => node.origin === 'cursor'));
  graph.continued('a'); assert.equal(graph.snapshot(3).current, undefined);
});

test('changed compilation inputs and known source manifests disable prior-graph seeding', () => {
  for (const change of ['arguments', 'manifest', 'requirement']) {
    const { store, graph } = previous(); const old = store.runs.get('old'), current = store.runs.get('new'); assert.ok(old && current);
    if (change === 'arguments') current.arguments = ['-std=c++23'];
    if (change === 'manifest') {
      old.sources = [{ path: '/header.h', digest: 'a'.repeat(64) }]; current.sources = [{ path: '/header.h', digest: 'b'.repeat(64) }];
    }
    if (change === 'requirement') append(store, 'new', [{ ...root(99), requiredAt: location(8) }]);
    assert.ok(!graph.snapshot(1).nodes.some((node) => node.origin === 'recalled'), change);
    assert.equal(store.traces.trace('old', 'root:7')?.sequence.length, 5);
  }
});
test('turning off follow retains the inspected evaluation while stop markers and later roots remain accurate', () => {
  const { store, graph } = previous(); append(store, 'new', [point(99, 0, 1)]); graph.updateExecution();
  graph.followExecution(); graph.stopped('new', location(1), location(10), 0, 1);
  let state = graph.snapshot(1); assert.equal(state.following, false); assert.ok(state.current);
  graph.continued('new'); append(store, 'new', [root(99, 'completed'), { ...root(100), name: 'next evaluation', location: location(2) }]); graph.updateExecution();
  state = graph.snapshot(2); assert.ok(state.nodes.some((node) => node.key === 'record:root:99')); assert.equal(state.current, undefined);
  assert.ok(!state.nodes.some((node) => node.key === 'record:root:100'));
  graph.followExecution(); state = graph.snapshot(3);
  assert.equal(state.following, true); assert.ok(state.nodes.some((node) => node.key === 'record:root:100'));
});

test('standalone template instantiations retain their graph and distinguish use site from atomic stop location', () => {
  const store = new EvaluationStore(); store.begin({ version: 1, runId: 't', translationUnit: file });
  append(store, 't', [{ id: 'template:1', kind: 'templateInstantiation', name: 'Box<4>', status: 'completed', location: location(2), requiredAt: location(5) }]);
  const graph = new EvaluationGraph(store); graph.beginExecution('t'); graph.stopped('t', location(2), location(2));
  const state = graph.snapshot(1), stopped = state.nodes.find((node) => node.current); assert.ok(stopped);
  assert.equal(stopped.kind, 'Current stop'); assert.equal(stopped.source, 'main.cpp:2'); assert.equal(stopped.stackDepth, undefined);
  assert.equal(state.nodes.find((node) => node.key === 'record:template:1')?.source, 'main.cpp:5');
  const restored = new EvaluationStore(); restored.restore(JSON.parse(JSON.stringify(store.snapshot())));
  assert.ok(restored.traces.trace('t', 'template:1')); assert.equal(restored.runs.get('t')?.records.size, 1);
});
