import { test } from 'node:test';
import * as assert from 'node:assert/strict';
import { evaluationLayout, NODE_WIDTH, NODE_HEIGHT } from '../../src/core/evaluationLayout.js';

test('branch layouts place every node inside the canvas without overlap in both directions', () => {
  const nodes = ['root', 'a', 'b', 'c', 'd', 'e'].map((key) => ({ key }));
  const edges = [{ from: 'root', to: 'a' }, { from: 'root', to: 'b' }, { from: 'a', to: 'c' }, { from: 'a', to: 'd' }];
  for (const horizontal of [false, true]) {
    const layout = evaluationLayout(nodes, edges, horizontal); assert.equal(layout.positions.size, nodes.length);
    const positions = [...layout.positions.values()];
    for (const at of positions) {
      assert.ok(at.x >= 0 && at.y >= 0 && at.x + NODE_WIDTH <= layout.width && at.y + NODE_HEIGHT <= layout.height);
      for (const other of positions) if (at !== other) assert.ok(Math.abs(at.x - other.x) >= NODE_WIDTH || Math.abs(at.y - other.y) >= NODE_HEIGHT);
    }
    for (const edge of edges) {
      const from = layout.positions.get(edge.from), to = layout.positions.get(edge.to); assert.ok(from && to);
      assert.ok(horizontal ? from.x < to.x : from.y < to.y);
    }
  }
});
test('shared descendants, cycles and disconnected components stay finite and unique', () => {
  const nodes = ['a', 'b', 'shared', 'cycle:1', 'cycle:2'].map((key) => ({ key }));
  const edges = [{ from: 'a', to: 'shared' }, { from: 'b', to: 'shared' }, { from: 'cycle:1', to: 'cycle:2' }, { from: 'cycle:2', to: 'cycle:1' }];
  const layout = evaluationLayout(nodes, edges); assert.equal(layout.positions.size, 5);
  assert.ok(Number.isFinite(layout.width) && Number.isFinite(layout.height));
  assert.deepEqual(evaluationLayout([], []), { positions: new Map(), width: NODE_WIDTH, height: NODE_HEIGHT });
});
test('every DAG parent constrains depth even when a shared descendant was visited first', () => {
  const nodes = ['root', 'shared', 'other'].map((key) => ({ key }));
  const edges = [{ from: 'root', to: 'shared' }, { from: 'root', to: 'other' }, { from: 'other', to: 'shared' }];
  for (const horizontal of [false, true]) {
    const layout = evaluationLayout(nodes, edges, horizontal);
    for (const edge of edges) {
      const from = layout.positions.get(edge.from), to = layout.positions.get(edge.to); assert.ok(from && to);
      assert.ok(horizontal ? from.x + NODE_WIDTH < to.x : from.y + NODE_HEIGHT < to.y);
    }
  }
});
