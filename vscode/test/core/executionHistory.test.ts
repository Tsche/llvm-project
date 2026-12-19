import { test } from 'node:test';
import * as assert from 'node:assert/strict';
import { ExecutionHistory, opcodeKey } from '../../src/core/executionHistory.js';
import type { Opcode } from '../../src/protocol/types.js';
const row = (step: number, group = step): Opcode => ({ evaluation: 1, step, text: `Push ${step}`, group: { id: group, kind: 'CallExpr', label: 'compute()' } });

test('oversized batches emit only retained execution rows and groups', () => {
  const history = new ExecutionHistory(2);
  const delta = history.append([row(1), row(2), row(3), row(4)], [{ evaluation: 1, step: 4, value: '7' }]);
  assert.deepEqual(delta.opcodes.map(opcodeKey), ['1:3', '1:4']);
  assert.deepEqual(delta.sourceRows.map((entry) => entry.groupKey), ['1:3', '1:4']);
  assert.deepEqual(history.rows('bytecode').map(opcodeKey), ['1:3', '1:4']);
  assert.equal(history.latest()?.result, '7');
});
test('late results cannot resurrect evicted opcode or group maps', () => {
  const history = new ExecutionHistory(2);
  history.append([row(1), row(2)], []); history.append([row(3), row(4)], []);
  const stale = history.append([], [{ evaluation: 1, step: 1, value: 'old' }]);
  assert.deepEqual(stale.results, []); assert.deepEqual(stale.sourceRows, []);
  const current = history.append([], [{ evaluation: 1, step: 4, value: 'new' }]);
  assert.equal(current.sourceRows[0]?.result, 'new'); assert.equal(current.results.length, 1);
});
test('logical groups retain the complete dispatched range and last result', () => {
  const history = new ExecutionHistory(3);
  history.append([row(1, 1), row(2, 1)], [{ evaluation: 1, step: 2, value: '2' }]);
  const rows = history.rows('logical'); assert.equal(rows.length, 1);
  assert.equal(rows[0]?.step, 1); assert.equal(rows[0]?.endStep, 2); assert.equal(rows[0]?.result, '2');
  history.append([row(2, 1)], []); assert.equal(history.rows('bytecode').length, 2);
  history.clear(); assert.deepEqual(history.rows('logical'), []); assert.deepEqual(history.rows('bytecode'), []);
});
