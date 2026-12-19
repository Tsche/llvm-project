import { test } from 'node:test';
import * as assert from 'node:assert/strict';
import { EvaluationStore } from '../../src/core/evaluationStore.js';
import { evaluationPurpose, observationInsight, replaySources } from '../../src/core/observationInsight.js';
const at = { source: { path: '/a.cpp' }, line: 1, column: 1, endLine: 1, endColumn: 2, digest: 'a'.repeat(64) };
function entry() {
  const store = new EvaluationStore(); store.begin({ version: 1, runId: 'a', translationUnit: '/a.cpp' });
  store.append({ version: 1, runId: 'a', records: [
    { id: 'root', kind: 'evaluation', name: 'initialize()', status: 'completed', location: at, evaluationKind: 'initializer', value: '7' },
    { id: 'expression', parent: 'root', kind: 'expression', name: 'compute()', status: 'observed', location: at, valueRole: 'returned', value: '7' },
  ] });
  const selected = store.get('a', 'expression'); assert.ok(selected); return { store, selected };
}
test('selected results explain compiler purpose and containing root', () => {
  const { store, selected } = entry();
  const insight = observationInsight(selected, store.lineage('a', 'expression'));
  assert.match(insight, /returned a value/); assert.match(insight, /Recorded result: 7/); assert.match(insight, /initialize/); assert.match(insight, /initializer/);
  assert.match(evaluationPurpose({ ...selected.item, reuse: 'constantExprResult' }), /stored ConstantExpr/);
});
test('replay source manifests cannot silently overwrite conflicting observations', () => {
  const { store, selected } = entry();
  assert.equal(replaySources(selected.run, (path) => path).get('/a.cpp'), at.digest);
  store.finish({ version: 1, runId: 'a', phase: 'completed', sources: [{ path: '/a.cpp', digest: 'b'.repeat(64) }] });
  assert.throws(() => replaySources(selected.run, (path) => path), /Conflicting/);
});

test('byte budget omissions explain retained and pending partial observations', () => {
  const { store, selected } = entry();
  store.append({ version: 1, runId: 'a', records: [], truncation: { retainedBytes: true, batchBytes: true }, truncated: true });
  const insight = observationInsight(selected, store.lineage('a', 'expression'));
  assert.match(insight, /retained result byte limit/); assert.match(insight, /pending result batch byte limit/);
});
