import * as assert from 'node:assert/strict';
import Module = require('node:module');
import type * as vscode from 'vscode';
import { object } from '../../src/protocol/inspection.js';

// Node does not publish the CJS loader hook's type. Keep the test-only adapter
// narrow and restore it synchronously before any asynchronous assertion runs.
type Loader = (name: string, parent: unknown, main: boolean) => unknown;
function hasLoader(value: unknown): value is { _load: Loader } {
  return (typeof value === 'function' || object(value)) && '_load' in value && typeof value._load === 'function';
}
export function loadHost(file: string, host: Record<string, unknown>): unknown {
  const internals: unknown = Module;
  assert.ok(hasLoader(internals));
  const original = internals._load;
  internals._load = function(name, parent, main) { return name === 'vscode' ? host : original.call(this, name, parent, main); };
  try { delete require.cache[require.resolve(file)]; const loaded: unknown = require(file); return loaded; }
  finally { internals._load = original; }
}
export function deferred<T>() {
  let resolve: ((value: T) => void) | undefined;
  const promise = new Promise<T>((complete) => { resolve = complete; });
  return { promise, resolve(value: T) { assert.ok(resolve); resolve(value); } };
}

export const disposable = { dispose() {} };
export class Emitter<T> {
  readonly event: vscode.Event<T> = () => disposable;
  fire(_value?: T): void {}
  dispose(): void {}
}
export const uri: vscode.Uri = {
  scheme: 'file', authority: '', path: '/extension', fsPath: '/extension', query: '', fragment: '',
  with() { return this; }, toString() { return 'file:///extension'; }, toJSON() { return {}; },
};
export function range(startLine = 0, endLine = startLine): vscode.Range {
  const position = (line: number): vscode.Position => ({ line, character: 0,
    isBefore: (other) => line < other.line, isBeforeOrEqual: (other) => line <= other.line,
    isAfter: (other) => line > other.line, isAfterOrEqual: (other) => line >= other.line,
    isEqual: (other) => line === other.line, compareTo: (other) => line - other.line,
    translate() { return this; }, with() { return this; },
  });
  const result: vscode.Range = { start: position(startLine), end: position(endLine), isEmpty: startLine === endLine,
    isSingleLine: startLine === endLine, contains: () => true, isEqual: () => false,
    intersection() { return this; }, union() { return this; }, with() { return this; } };
  return result;
}
export function document(text: string): vscode.TextDocument {
  const lines = text.split('\n');
  const result: vscode.TextDocument = { uri, fileName: '/extension', isUntitled: false, languageId: 'cpp', version: 1,
    isDirty: false, isClosed: false, eol: 1, lineCount: lines.length, save: async () => true,
    lineAt(line: number | vscode.Position) {
      const lineNumber = typeof line === 'number' ? line : line.line;
      const text = lines[lineNumber] ?? '';
      return { lineNumber, text, range: range(lineNumber), rangeIncludingLineBreak: range(lineNumber),
        firstNonWhitespaceCharacterIndex: text.search(/\S/), isEmptyOrWhitespace: !text.trim() };
    }, offsetAt: () => 0, positionAt: () => range().start, getText: () => text,
    getWordRangeAtPosition: () => undefined, validateRange: (value) => value, validatePosition: (value) => value };
  return result;
}
