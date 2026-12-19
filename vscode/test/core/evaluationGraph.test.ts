import { test } from 'node:test';
import * as assert from 'node:assert/strict';
import { EvaluationStore } from '../../src/core/evaluationStore.js';
import { EvaluationGraph } from '../../src/core/evaluationGraph.js';
import { evaluationRequirement } from '../../src/core/observationInsight.js';
import { evaluationGraphState, evaluationGraphCommand } from '../../src/protocol/evaluationGraph.js';

const at = { source: { path: '/shared.h' }, line: 1, column: 1, endLine: 1, endColumn: 12, digest: 'a'.repeat(64) };
const root = { id: 'root', kind: 'evaluation', name: 'compute<4>()', status: 'completed', location: { ...at, line: 4, endLine: 4 },
  evaluationKind: 'templateInstantiation', templateContext: [{ name: 'outer<int>', location: at }, { name: 'compute<4>', location: at }] };
const expression = { id: 'value', parent: 'root', kind: 'expression', name: 'n + 1', value: '5', status: 'observed', location: at };
function fixture(records: unknown[] = [root, expression]) {
  const store = new EvaluationStore();
  store.begin({ version: 1, runId: 'a', translationUnit: '/a.cpp' }, { type: 'clang-constexpr', request: 'launch', name: 'A' });
  store.append({ version: 1, runId: 'a', records });
  return { store, graph: new EvaluationGraph(store) };
}
test('the selected expression has its result, requesting root and named template context', () => {
  const { store, graph } = fixture(); graph.select(store.at('/shared.h', 1, 3));
  const state = graph.snapshot(1);
  assert.equal(state.focus, 'record:value'); assert.equal(state.nodes.find((node) => node.key === state.focus)?.value, '5');
  assert.match(state.reason, /Instantiating compute<4> requested/);
  assert.deepEqual(state.nodes.filter((node) => node.role === 'context').map((node) => node.label), ['outer<int>', 'compute<4>']);
  assert.ok(state.edges.some((edge) => edge.from === 'record:root' && edge.to === 'record:value'));
  assert.deepEqual(evaluationGraphState(state), state);
});
test('twenty occurrences retain the full evaluation graph and compact occurrence navigation', () => {
  const records = [root, ...Array.from({ length: 20 }, (_, index) => ({ ...expression, id: `p:${index}`, value: String(index % 2) }))];
  const { store, graph } = fixture(records); graph.select(store.at('/shared.h', 1, 3));
  const state = graph.snapshot(1);
  assert.equal(state.recordings, 20); assert.equal(state.outcomes, 2); assert.equal(state.recording, 1);
  assert.equal(state.nodes.filter((node) => node.kind === 'Expression').length, 20); assert.equal(state.nodes.filter((node) => node.role === 'focus').length, 1);
  const first = graph.entry()?.item.id; graph.move(1); assert.notEqual(graph.entry()?.item.id, first);
  graph.move(-1); assert.equal(graph.entry()?.item.id, first);
  graph.root(); const rootState = graph.snapshot(2), child = rootState.nodes.find((node) => node.role === 'child');
  assert.equal(rootState.nodes.find((node) => node.key === rootState.focus)?.children, 20); assert.ok(child);
  assert.equal(store.runs.get('a')?.records.size, 21);
  assert.ok(child); const target = graph.target(child.key); assert.ok(target); graph.focus(target.entry);
  assert.equal(graph.snapshot(3).recordings, 20);
});
test('recordings retain separate TU/run parent graphs and original replay targets', () => {
  const { store, graph } = fixture();
  const a = store.runs.get('a'); assert.ok(a); a.startedAt = 1;
  store.begin({ version: 1, runId: 'b', translationUnit: '/b.cpp' });
  const b = store.runs.get('b'); assert.ok(b); b.startedAt = 2;
  store.append({ version: 1, runId: 'b', records: [{ ...root, name: 'different root' }, { ...expression, value: '9' }] });
  graph.select(store.at('/shared.h', 1, 3));
  assert.equal(graph.entry()?.run.id, 'b'); assert.equal(graph.snapshot(1).nodes.find((node) => node.key === 'record:root')?.label, 'different root');
  graph.move(1); assert.equal(graph.entry()?.run.id, 'a'); assert.equal(graph.snapshot(2).nodes.find((node) => node.key === 'record:root')?.label, 'compute<4>()');
});
test('grouped neighbors preserve distinct source revisions and ranges', () => {
  const { store, graph } = fixture([root, expression, { ...expression, id: 'changed', location: { ...at, digest: 'b'.repeat(64) } },
    { ...expression, id: 'other-range', location: { ...at, column: 2 } }]);
  const selected = store.get('a', 'root'); assert.ok(selected); graph.focus(selected);
  const state = graph.snapshot(1); assert.equal(state.nodes.find((node) => node.key === state.focus)?.children, 3);
});
test('related work expands in place in bounded increments and supports back/root navigation', () => {
  const { store, graph } = fixture([root, expression, ...Array.from({ length: 25 }, (_, index) => ({ ...expression, id: `child:${index}`, parent: 'value', name: `child ${index}` }))]);
  const selected = store.get('a', 'value'); assert.ok(selected); graph.focus(selected);
  let state = graph.snapshot(1); assert.equal(state.nodes.find((node) => node.key === state.focus)?.children, 25);
  assert.equal(state.nodes.find((node) => node.key === state.focus)?.hiddenChildren, 19);
  assert.equal(state.nodes.filter((node) => node.role === 'child').length, 6);
  graph.expand('record:value', true); state = graph.snapshot(2); assert.equal(state.nodes.filter((node) => node.role === 'child').length, 12);
  assert.equal(state.nodes.find((node) => node.key === state.focus)?.hiddenChildren, 13);
  const target = graph.target('record:child:6'); assert.ok(target); graph.selectNode('record:child:6');
  assert.equal(graph.snapshot(3).hasBack, true); graph.back(); assert.equal(graph.entry()?.item.id, 'value');
  graph.root(); assert.equal(graph.entry()?.item.id, 'root');
});
test('expanding and selecting a branch preserve its siblings and the canvas anchor', () => {
  const { store, graph } = fixture([root, expression, { ...expression, id: 'sibling', name: 'other' },
    { ...expression, id: 'nested', parent: 'value', name: 'nested' }]);
  const selected = store.get('a', 'root'); assert.ok(selected); graph.focus(selected);
  const initial = graph.snapshot(1); assert.ok(initial.nodes.some((node) => node.key === 'record:sibling'));
  graph.expand('record:value'); const expanded = graph.snapshot(2);
  assert.ok(expanded.nodes.some((node) => node.key === 'record:nested'));
  graph.search('nested'); assert.ok(!graph.snapshot(20).nodes.some((node) => node.key === 'record:sibling'));
  graph.search(''); const restored = graph.snapshot(21);
  assert.ok(restored.nodes.some((node) => node.key === 'record:nested')); assert.ok(restored.nodes.some((node) => node.key === 'record:sibling'));
  graph.selectNode('record:nested'); const focused = graph.snapshot(3);
  assert.equal(focused.anchor, initial.anchor); assert.ok(focused.nodes.some((node) => node.key === 'record:sibling'));
  graph.expand('record:value'); const collapsed = graph.snapshot(4);
  assert.equal(collapsed.focus, 'record:value'); assert.ok(!collapsed.nodes.some((node) => node.key === 'record:nested'));
  assert.ok(collapsed.nodes.some((node) => node.key === 'record:sibling'));
  const entry = graph.entry(); assert.ok(entry); graph.focus(entry, false); assert.notEqual(graph.snapshot(5).anchor, collapsed.anchor);
});
test('overview and full-run search retain request paths and disclose view limits', () => {
  const { store, graph } = fixture([root, expression,
    ...Array.from({ length: 110 }, (_, index) => ({ ...expression, id: `extra:${index}`, name: `extra ${index}`, parent: index ? `extra:${index - 1}` : 'root' }))]);
  const selected = store.get('a', 'root'); assert.ok(selected); graph.focus(selected); graph.overview();
  const overview = graph.snapshot(1); assert.ok(overview.overview); assert.ok(overview.nodes.length <= 96); assert.ok(overview.limited);
  assert.match(overview.notes.join(' '), /96-node/);
  graph.search('extra 10'); const filtered = graph.snapshot(2); assert.equal(filtered.matches, 11);
  assert.ok(filtered.nodes.some((node) => node.key === 'record:extra:10' && node.matches));
  assert.ok(filtered.edges.some((edge) => edge.to === 'record:extra:10'));
  assert.deepEqual(evaluationGraphState(filtered), filtered);
});
test('all recorded template contexts are discoverable and searchable within the view bound', () => {
  const templateContext = Array.from({ length: 12 }, (_, index) => ({ name: `requester<${index}>`, location: at }));
  const { store, graph } = fixture([{ ...root, templateContext }, expression]);
  const selected = store.get('a', 'value'); assert.ok(selected); graph.focus(selected);
  assert.equal(graph.snapshot(1).nodes.filter((node) => node.role === 'context').length, 12);
  graph.search('requester<3>'); const state = graph.snapshot(2);
  assert.equal(state.matches, 1); assert.ok(state.nodes.some((node) => node.role === 'context' && node.label === 'requester<3>' && node.matches));
});
test('nested roots share identical provenance prefixes while retaining their actual request edges', () => {
  const { store, graph } = fixture([root, expression, { ...root, id: 'nested', parent: 'value', name: 'nested root',
    templateContext: [...root.templateContext, { name: 'inside<3>', location: at }] }]);
  const selected = store.get('a', 'root'); assert.ok(selected); graph.focus(selected); graph.overview();
  const state = graph.snapshot(1), contexts = state.nodes.filter((node) => node.role === 'context');
  assert.equal(contexts.length, 3); const inner = contexts.find((node) => node.label === 'inside<3>'); assert.ok(inner);
  assert.ok(state.edges.some((edge) => edge.from === inner.key && edge.to === 'record:nested'));
  assert.ok(state.edges.some((edge) => edge.from === 'record:value' && edge.to === 'record:nested'));
  assert.deepEqual(evaluationGraphState(state), state);
});
test('partial/cyclic records and evicted runs cannot produce unbounded or stale graphs', () => {
  const { store, graph } = fixture([{ ...root, parent: 'value' }, expression]);
  graph.select(store.at('/shared.h', 1, 3));
  const state = graph.snapshot(1); assert.match(state.notes.join(' '), /cyclic/); assert.ok(state.nodes.length < 16);
  assert.ok(!state.edges.some((edge) => edge.from === edge.to));
  store.clear(); assert.equal(graph.snapshot(2).focus, undefined); assert.equal(graph.target('record:value'), undefined);
});
test('generic requirement locations never manufacture a semantic reason', () => {
  const { store } = fixture([{ ...root, evaluationKind: 'expression', templateContext: [] }, expression]);
  const selected = store.get('a', 'value'); assert.ok(selected);
  assert.match(evaluationRequirement(selected.item, store.lineage('a', 'value')).summary, /not recorded/);
  const initializer = { ...selected.item, kind: 'evaluation' as const, evaluationKind: 'initializer', name: 'answer = f()' };
  assert.match(evaluationRequirement(initializer, [initializer]).summary, /constant initializer: answer = f\(\)/);
  assert.match(evaluationRequirement({ ...initializer, mode: 'fold', evaluationKind: 'expression' }, []).summary, /preparatory constant folding/);
});
test('a template instantiation never explains itself as its own cause', () => {
  const { store } = fixture([{ ...root, kind: 'templateInstantiation', name: 'compute<4>' }]);
  const selected = store.get('a', 'root'); assert.ok(selected);
  assert.equal(evaluationRequirement(selected.item, [selected.item]).summary, 'Clang instantiated compute<4> while instantiating outer<int>.');
  assert.equal(evaluationRequirement({ ...selected.item, templateContext: [] }, []).summary, 'Clang instantiated compute<4>.');
});
test('graph messages reject malformed nodes, forged endpoints and stale/invalid action shapes', () => {
  const { store, graph } = fixture(); graph.select(store.at('/shared.h', 1, 3));
  const state = graph.snapshot(1);
  assert.equal(evaluationGraphState({ ...state, edges: [{ from: 'missing', to: 'record:value', label: 'fake' }] }), undefined);
  assert.equal(evaluationGraphState({ ...state, nodes: [{ key: 'x' }] }), undefined);
  assert.equal(evaluationGraphState({ ...state, nodes: [...state.nodes, state.nodes[0]] }), undefined);
  assert.equal(evaluationGraphState({ ...state, matches: -1 }), undefined);
  assert.equal(evaluationGraphCommand({ command: 'replay', key: 'record:value' }), undefined);
  assert.equal(evaluationGraphCommand({ command: 'select', revision: -1, key: 'x' }), undefined);
  assert.equal(evaluationGraphCommand({ command: 'executeCommand', revision: 1, key: 'x' }), undefined);
  assert.equal(evaluationGraphCommand({ command: 'search', revision: 1, query: 'a'.repeat(257) }), undefined);
  assert.equal(evaluationGraphCommand({ command: 'preview', revision: 1, key: 10 }), undefined);
  assert.deepEqual(evaluationGraphCommand({ command: 'preview', revision: 1 }), { command: 'preview', revision: 1, key: undefined });
  assert.deepEqual(evaluationGraphCommand({ command: 'select', revision: 2, key: 'record:root' }), { command: 'select', revision: 2, key: 'record:root' });
});
