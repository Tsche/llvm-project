import { test } from 'node:test';
import * as assert from 'node:assert/strict';
import type * as vscode from 'vscode';
import { loadHost, document } from './host.js';
import { object, sourceRange } from '../../src/protocol/inspection.js';
import { sourceDigest } from '../../src/platform/digest.js';
import { SourceRevisions } from '../../src/core/sourceRevisions.js';
import { analyzeTrace } from '../../src/core/trace.js';

const disposable = { dispose() {} };
function editor(text: string, dirty = false): Pick<vscode.TextEditor, 'document' | 'setDecorations'> & { marks: readonly unknown[] } {
  const marks: readonly unknown[] = [];
  const result = { document: { ...document(text), isDirty: dirty }, marks,
    setDecorations(_decoration: unknown, marks: readonly unknown[]) { this.marks = marks; } };
  return result;
}
test('native source digests survive validation and saved edits suppress root marks', () => {
  const loaded = loadHost('../../src/extension/editor/decorations.js', { Range: class {} });
  assert.ok(object(loaded) && typeof loaded.applyEvaluationRootDecorations === 'function');
  const apply = loaded.applyEvaluationRootDecorations;
  const root = sourceRange({ source: { path: '/extension' }, line: 1, column: 1, endLine: 1, endColumn: 2, digest: sourceDigest('n') });
  assert.ok(root); assert.equal(root.digest, sourceDigest('n'));
  const roots = new Map([['session', root]]), original = editor('n'), edited = editor('changed');
  apply([original], roots, {}, "session"); assert.equal(original.marks.length, 1);
  const dirty = editor("n", true); apply([dirty], roots, {}, "session"); assert.equal(dirty.marks.length, 0);
  apply([edited], roots, {}, "session"); assert.equal(edited.marks.length, 0);
});
test('focus selection cannot mix another session evaluation root', () => {
  const loaded = loadHost('../../src/extension/editor/decorations.js', { Range: class {} });
  assert.ok(object(loaded) && typeof loaded.applyEvaluationRootDecorations === 'function');
  const a = sourceRange({ source: { path: '/extension' }, line: 1, column: 1, endLine: 1, endColumn: 2, digest: sourceDigest('n') });
  const b = sourceRange({ source: { path: '/other' }, line: 1, column: 1, endLine: 1, endColumn: 2, digest: sourceDigest('n') });
  assert.ok(a && b);
  const roots = new Map([['a', a], ['b', b]]), source = editor('n');
  loaded.applyEvaluationRootDecorations([source], roots, {}, "a"); assert.equal(source.marks.length, 1);
  loaded.applyEvaluationRootDecorations([source], roots, {}, "b"); assert.equal(source.marks.length, 0);
});
test('saving an edited buffer does not restore old imported trace colors', () => {
  const loaded = loadHost('../../src/extension/views/traceView.js', { Range: class {}, MarkdownString: class {
    appendText() { return this; } appendMarkdown() { return this; }
  }, workspace: { getWorkspaceFolder: () => undefined, getConfiguration: () => ({ get: (_name: string, fallback: unknown) => fallback }) } });
  assert.ok(object(loaded) && typeof loaded.applyTraceDecorations === 'function');
  const state = { constexprAnalysis: analyzeTrace(JSON.stringify({ traceEvents: [{ ph: 'X', cat: 'constexpr.evaluation', dur: 2,
    args: { file: '/extension', line: 1, column: 1, endLine: 1, endColumn: 2 } }] })), ftimeAnalysis: undefined,
    constexprRevisions: new SourceRevisions(), ftimeRevisions: new SourceRevisions() };
  const original = editor('n'); loaded.applyTraceDecorations([original], state, {}); assert.equal(original.marks.length, 1);
  const dirty = editor('changed', true); loaded.applyTraceDecorations([dirty], state, {}); assert.equal(dirty.marks.length, 0);
  const saved = editor('changed'); loaded.applyTraceDecorations([saved], state, {}); assert.equal(saved.marks.length, 0);
});
