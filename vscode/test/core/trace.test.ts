import { test } from 'node:test';
import * as assert from 'node:assert/strict';
import { analyzeTrace, analyzeFtimeTrace, detectTraceKind } from '../../src/core/trace.js';

const args = { file: '/project/a.cpp', line: 1, column: 1, endLine: 1, endColumn: 8, id: 1, depth: 1 };
test('trace validation rejects malformed JSON and ignores partial events', () => {
  assert.throws(() => analyzeTrace('{'), /Invalid JSON/);
  assert.throws(() => analyzeTrace('null'), /traceEvents/);
  const analysis = analyzeTrace(JSON.stringify({ traceEvents: [null, false, { ph: 'X', cat: 'constexpr.evaluation', dur: 3, args }] }));
  assert.equal(analysis.evaluationCount, 1); assert.equal(analysis.files.get(args.file)?.get(1)?.costSteps, 3);
  assert.equal(detectTraceKind('null'), undefined);
});
test('trace roots and operations preserve inclusive costs and cached recalls', () => {
  const analysis = analyzeTrace(JSON.stringify({ traceEvents: [
    { ph: 'X', cat: 'constexpr.fold', name: 'compute()', ts: 0, dur: 5, args },
    { ph: 'X', cat: 'constexpr.operation', ts: 0, dur: 1, args: { ...args, evaluation: 1, action: 'recall' } },
    { ph: 'X', cat: 'constexpr.call', name: 'compute()', ts: 0, dur: 5, args },
  ] }));
  const line = analysis.files.get(args.file)?.get(1); assert.ok(line);
  assert.equal(line.expressions.length, 1); assert.equal(line.costSteps, 5); assert.equal(line.replayedCostSteps, 10);
  assert.equal(line.expressions[0]?.recallCount, 1);
});
test('compiler traces correlate source ranges and nested include trees', () => {
  const analysis = analyzeFtimeTrace(JSON.stringify({ traceEvents: [
    { name: 'ExecuteCompiler', ph: 'X', dur: 20 },
    { name: 'EvaluateAsRValue', ph: 'X', dur: 7, args: { detail: 'a.cpp:2:4' } },
    { name: 'Source', ph: 'b', id: 1, ts: 0, args: { detail: 'include/a.h' } },
    { name: 'Source', ph: 'b', id: 2, ts: 1, args: { detail: 'include/b.h' } },
    { name: 'Source', ph: 'e', id: 2, ts: 8 },
    { name: 'Source', ph: 'e', id: 1, ts: 10 },
  ] }), '/project');
  assert.equal(analysis.files.get('/project/a.cpp')?.get(2)?.compileTimeUs, 7);
  assert.equal(analysis.directIncludes.length, 1);
  assert.deepEqual([...(analysis.directIncludes[0]?.descendantFiles ?? [])], ['/project/include/a.h', '/project/include/b.h']);
});
