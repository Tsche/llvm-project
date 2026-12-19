import { test } from 'node:test';
import * as path from 'node:path';
import * as assert from 'node:assert/strict';
import type * as vscode from 'vscode';
import { object } from '../../src/protocol/inspection.js';
import { memoryStateMessage } from '../../src/protocol/webview.js';
import { deferred, disposable, loadHost, Emitter, uri } from './host.js';
import type { ClientSession } from '../../src/extension/debug/types.js';
import type { MemoryStateMessage } from '../../src/protocol/webview.js';

const snapshot = { version: 1, runId: 'run', stopId: '1', evaluation: 1, frames: [], objects: [] };
const stop = { clangConstexprStopId: '1' };
const logger = { error() {}, info() {}, show() {} };
function session(request: (command: string, args: unknown) => Promise<unknown>): ClientSession {
  return { id: 's', type: 'clang-constexpr', configuration: { type: 'clang-constexpr', name: 'Test', request: 'launch' }, customRequest: request };
}

// The loader substitutes only the runtime editor API; constructors and methods
// stay typed using their actual declarations rather than untyped require values.
function memory() {
  const loaded = loadHost('../../src/extension/views/memoryView.js', { debug: { onDidChangeActiveDebugSession: () => disposable } });
  assert.ok(object(loaded) && typeof loaded.ConstexprMemoryView === 'function');
  // This is the single constructor boundary for the runtime CJS module mock.
  const Constructor = loaded.ConstexprMemoryView as typeof import('../../src/extension/views/memoryView.js').ConstexprMemoryView;
  const view = new Constructor(uri, logger);
  return view;
}
function state(view: ReturnType<typeof memory>, id = 's') {
  const value = view.states.get(id); assert.ok(value); return value;
}

test('live memory disappears on continue and termination', async () => {
  const view = memory(), active = session(async () => snapshot);
  view.reset(active); view.capabilities(active, { memoryVersion: 1 });
  await view.refresh(active, stop);
  const paused = state(view); assert.equal(paused.phase, 'paused');
  assert.ok(paused.phase === 'paused'); assert.equal(paused.model?.stopId, '1');
  view.continued(active); assert.deepEqual(state(view), { phase: 'running', session: active });
  await view.refresh(active, stop);
  view.ended(active); assert.deepEqual(state(view), { phase: 'ended' });
  view.dispose();
});

test('a delayed memory response cannot resurrect an expired stop', async () => {
  const view = memory(), response = deferred<unknown>(), active = session(() => response.promise);
  view.reset(active); view.capabilities(active, { memoryVersion: 1 });
  const pending = view.refresh(active, stop);
  view.continued(active); response.resolve(snapshot); await pending;
  assert.equal(state(view).phase, 'running');
  view.dispose();
});

test('a previous request cannot replace a newer paused stop', async () => {
  const view = memory(), response = deferred<unknown>();
  const active = session(async (_command, args) => object(args) && args.stopId === '1' ? response.promise : { ...snapshot, stopId: '2' });
  view.reset(active); view.capabilities(active, { memoryVersion: 1 });
  const pending = view.refresh(active, stop);
  await view.refresh(active, { clangConstexprStopId: '2' });
  response.resolve(snapshot); await pending;
  const current = state(view); assert.ok(current.phase === 'paused'); assert.equal(current.model?.stopId, '2');
  view.dispose();
});

test('memory rejects snapshots with another stop or run identity', async () => {
  const view = memory(), active = session(async () => snapshot);
  view.reset(active); view.capabilities(active, { memoryVersion: 1 });
  await view.refresh(active, { clangConstexprStopId: '2' });
  let current = state(view); assert.ok(current.phase === 'paused'); assert.equal(current.model, undefined); assert.match(current.error ?? '', /another stop/);
  await view.refresh(active, { ...stop, clangConstexprRunId: 'other' });
  current = state(view); assert.ok(current.phase === 'paused'); assert.equal(current.model, undefined); assert.match(current.error ?? '', /another run/);
  view.dispose();
});



test('memory browser messages never restore live memory while running', () => {
  const message: MemoryStateMessage = { type: 'state', model: undefined, stopped: false, ended: false, includeBytes: false, error: undefined };
  assert.equal(memoryStateMessage({ ...message, model: snapshot })?.model, undefined);
});

test('webview templates resolve packaged ESM modules and static styles', () => {
  const loaded = loadHost('../../src/extension/views/webview.js', { Uri: { joinPath: (base: { fsPath: string }, ...parts: string[]) =>
    ({ fsPath: [base.fsPath, ...parts].join('/') }) } });
  assert.ok(object(loaded) && typeof loaded.configureWebview === 'function');
  const root = path.resolve(__dirname, '../../..');
  for (const name of ['memory', 'disassembly', 'evaluations']) {
    const webview = { options: {}, html: '', cspSource: 'mock-webview:', asWebviewUri: (value: { fsPath: string }) => value.fsPath };
    loaded.configureWebview(webview, { fsPath: root }, name);
    assert.ok(!webview.html.includes('{{'));
    assert.ok(webview.html.includes(`${root}/dist/browser/webview/${name}/main.js`));
    assert.ok(webview.html.includes(`${root}/webview/${name}/styles.css`));
    assert.match(webview.html, /<script type="module" nonce="[a-f0-9]{32}"/);
    assert.ok(object(webview.options) && Array.isArray(webview.options.localResourceRoots));
  }
});

test('an edit dialog cannot issue a request after its stop expires', async () => {
  const input = deferred<string | undefined>(), commands: string[] = [];
  const loaded = loadHost('../../src/extension/views/memoryView.js', { debug: { onDidChangeActiveDebugSession: () => disposable },
    window: { showInputBox: () => input.promise } });
  assert.ok(object(loaded) && typeof loaded.ConstexprMemoryView === 'function');
  const Constructor = loaded.ConstexprMemoryView as typeof import('../../src/extension/views/memoryView.js').ConstexprMemoryView;
  const view = new Constructor(uri, logger), active = session(async (command) => {
    commands.push(command); return { ...snapshot, objects: [{ id: 'operand', kind: 'operand', index: 0, name: '#0', type: 'int', value: '3', storageBytes: 4, writable: true }] };
  });
  view.reset(active); view.capabilities(active, { memoryVersion: 1 }); await view.refresh(active, stop);
  const edit = view.message({ command: 'editStack', id: 'operand', stopId: '1' });
  view.continued(active); input.resolve('9'); await edit;
  assert.deepEqual(commands, ['clangConstexpr/memory']); view.dispose();
});

test('compiled bytecode replies are discarded after resume', async () => {
  const reply = deferred<unknown>(), calls: [string, unknown][] = [], opened: unknown[] = [];
  const active = session(async (command, args) => {
    calls.push([command, args]); return command === 'stackTrace' ? { stackFrames: [{ id: 4097 }] } : reply.promise;
  });
  const loaded = loadHost('../../src/extension/views/bytecodeView.js', { debug: { activeDebugSession: active },
    commands: { registerCommand: () => disposable },
    workspace: { registerTextDocumentContentProvider: () => disposable, openTextDocument: (uri: unknown) => { opened.push(uri); } } });
  assert.ok(object(loaded) && typeof loaded.FunctionBytecodeView === 'function');
  const Constructor = loaded.FunctionBytecodeView as typeof import('../../src/extension/views/bytecodeView.js').FunctionBytecodeView;
  const view = new Constructor(); view.stopped(active, stop);
  const pending = view.show();
  // Let stackTrace resolve so the custom bytecode request is actually pending.
  while (!calls.some(([command]) => command === 'clangConstexpr/bytecode')) await new Promise<void>((resolve) => setImmediate(resolve));
  view.continued(active); reply.resolve({ version: 1, function: 'f', instructions: [{ offset: 0, text: 'Ret' }] }); await pending;
  assert.deepEqual(opened, []); assert.deepEqual(calls[1], ['clangConstexpr/bytecode', { version: 1, stopId: '1', frameId: 4097 }]); view.dispose();
});

test('clearing history while an archive loads cannot restore deleted runs', async () => {
  const reply = deferred<Uint8Array>(), commands = new Map<string, () => Promise<void>>();
  const loaded = loadHost('../../src/extension/editor/evaluationExplorer.js', {
    EventEmitter: Emitter, ThemeColor: class {}, DecorationRangeBehavior: { ClosedClosed: 0 },
    Uri: { joinPath: () => uri },
    window: { visibleTextEditors: [], createTextEditorDecorationType: () => disposable, createTreeView: () => disposable,
      onDidChangeVisibleTextEditors: () => disposable, registerWebviewViewProvider: () => disposable },
    languages: { registerHoverProvider: () => disposable, registerInlayHintsProvider: () => disposable },
    commands: { executeCommand: async () => {}, registerCommand: (name: string, handler: () => Promise<void>) => { commands.set(name, handler); return disposable; } },
    workspace: { textDocuments: [], onDidChangeTextDocument: () => disposable, fs: { readFile: () => reply.promise, createDirectory: async () => {}, writeFile: async () => {} } },
  });
  assert.ok(object(loaded) && typeof loaded.EvaluationExplorer === 'function');
  const Constructor = loaded.EvaluationExplorer as typeof import('../../src/extension/editor/evaluationExplorer.js').EvaluationExplorer;
  const view = new Constructor({ storageUri: uri, extensionUri: uri }, logger);
  const clear = commands.get('clang-constexpr.clearEvaluations'); assert.ok(clear); await clear();
  reply.resolve(Buffer.from(JSON.stringify({ version: 1, runs: [{ id: 'old', translationUnit: '/a.cpp', phase: 'completed', records: [{ id: 'root', kind: 'evaluation', name: 'old()', status: 'completed', location: { source: { path: '/extension' }, line: 1, column: 1, endLine: 1, endColumn: 2, digest: 'a'.repeat(64) } }] }] })));
  await reply.promise; await Promise.resolve(); await view.inspect('/extension', 1, 1); assert.equal(view.snapshot().focus, undefined); view.dispose();
});


test('a new compiler pass rejects old opcode batches and resets history', () => {
  const loaded = loadHost('../../src/extension/views/disassemblyView.js', { ThemeColor: class {},
    window: { visibleTextEditors: [], createTextEditorDecorationType: () => disposable } });
  assert.ok(object(loaded) && typeof loaded.ConstexprDisassemblyView === 'function');
  const Constructor = loaded.ConstexprDisassemblyView as typeof import('../../src/extension/views/disassemblyView.js').ConstexprDisassemblyView;
  const view = new Constructor(uri, logger), active = session(async () => ({}));
  const opcode = { evaluation: 1, step: 1, text: 'Push 1', group: { id: 1, kind: 'IntegerLiteral', label: '1' } };
  view.reset(active, 'old'); view.append(active, { version: 1, runId: 'old', opcodes: [opcode] });
  assert.equal(view.displayedRows().length, 1);
  view.reset(active, 'new'); view.append(active, { version: 1, runId: 'old', opcodes: [opcode] }); assert.equal(view.displayedRows().length, 0);
  view.append(active, { version: 99, runId: 'new', opcodes: [opcode] }); assert.equal(view.displayedRows().length, 0);
  view.append(active, { version: 1, runId: 'new', opcodes: [opcode] }); assert.equal(view.displayedRows().length, 1);
  view.dispose();
});

test('background opcode streams do not replace focused session history', () => {
  const a = session(async () => ({})), b = { ...session(async () => ({})), id: 'other' };
  let changeFocus: ((session: ClientSession | undefined) => void) | undefined;
  const debug = { activeDebugSession: a, onDidChangeActiveDebugSession(handler: (session: ClientSession | undefined) => void) { changeFocus = handler; return disposable; } };
  const loaded = loadHost('../../src/extension/views/disassemblyView.js', { debug, ThemeColor: class {},
    window: { visibleTextEditors: [], createTextEditorDecorationType: () => disposable } });
  assert.ok(object(loaded) && typeof loaded.ConstexprDisassemblyView === 'function');
  const Constructor = loaded.ConstexprDisassemblyView as typeof import('../../src/extension/views/disassemblyView.js').ConstexprDisassemblyView;
  const view = new Constructor(uri, logger);
  const batch = (runId: string, name: string) => ({ version: 1, runId, opcodes: [{ evaluation: 1, step: 1, text: name, group: { id: 1, kind: 'CallExpr', label: name } }] });
  view.reset(a, 'a'); view.append(a, batch('a', 'a()'));
  view.reset(b, 'b'); view.append(b, batch('b', 'b()'));
  assert.equal(view.displayedRows()[0]?.text, 'a()');
  assert.ok(changeFocus); debug.activeDebugSession = b; changeFocus(b);
  assert.equal(view.displayedRows()[0]?.text, 'b()');
  view.append(a, batch('a', 'late a()')); assert.equal(view.displayedRows()[0]?.text, 'b()');
  debug.activeDebugSession = a; changeFocus(a); assert.equal(view.displayedRows()[0]?.text, 'a()'); view.dispose();
});

test('same-stop memory invalidation respects the run and paused lifetime', async () => {
  const view = memory(); let value = '1', reads = 0;
  const active = session(async () => { ++reads; return { ...snapshot, objects: [{ id: 'n', kind: 'local', name: 'n', type: 'int', value, storageBytes: 4 }] }; });
  view.reset(active); view.capabilities(active, { memoryVersion: 1 });
  await view.refresh(active, { ...stop, clangConstexprRunId: 'run' });
  value = '2'; await view.invalidated(active, 'previous'); assert.equal(reads, 1);
  await view.invalidated(active, 'run'); assert.equal(reads, 2);
  const paused = state(view); assert.ok(paused.phase === 'paused'); assert.equal(paused.model?.objects[0]?.value, '2');
  view.continued(active); await view.invalidated(active, 'run'); assert.equal(reads, 2);
  assert.equal(state(view).phase, 'running'); view.dispose();
});
