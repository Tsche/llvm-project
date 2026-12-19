import { test } from 'node:test';
import * as assert from 'node:assert/strict';
import * as fs from 'node:fs';
import * as os from 'node:os';
import * as path from 'node:path';
import type * as vscode from 'vscode';
import { object } from '../../src/protocol/inspection.js';
import { sourceDigest } from '../../src/platform/digest.js';
import { disposable, Emitter, loadHost, document, range, uri } from './host.js';

function fileUri(file: string): vscode.Uri {
  return { scheme: 'file', path: file, fsPath: file, authority: '', fragment: '', query: '', with() { return this; },
    toString() { return `file://${file}`; }, toJSON() { return {}; } };
}
function fixture(t: { after(callback: () => void): void }, code = 'return n + 1;') {
  const directory = fs.mkdtempSync(path.join(os.tmpdir(), 'constexpr-graph-test-'));
  t.after(() => fs.rmSync(directory, { recursive: true, force: true }));
  const file = path.join(directory, 'input.cpp'); fs.writeFileSync(file, code);
  const source = { ...document(code), uri: fileUri(file) };
  const selection = { ...range(), active: range().start, anchor: range().start, isReversed: false };
  const previews: unknown[][] = [], navigation: unknown[] = [];
  let previewKind: unknown;
  const decorations: unknown[][] = [], copied: string[] = [], launches: unknown[] = [], messages: unknown[] = [], notices: string[] = [];
  const editor = { document: source, viewColumn: 1, selection, setDecorations: (kind: unknown, values: unknown[]) => { if (kind === previewKind) previews.push(values); else decorations.push(values); }, revealRange() {} };
  const visibleEditors = [editor];
  let onVisibility: (() => void) | undefined, onEditors: (() => void) | undefined, viewVisible = true;
  let onPanelState: (() => void) | undefined, panelVisible = true;
  let onSelection: ((event: { textEditor: typeof editor }) => void) | undefined;
  const configuration = { type: 'clang-constexpr', name: 'Original launch', request: 'launch', program: file, args: ['-std=c++20'] };
  const session: vscode.DebugSession = { id: 's', name: 'S', type: 'clang-constexpr', workspaceFolder: undefined, configuration,
    customRequest: async () => ({}), getDebugProtocolBreakpoint: async () => undefined };
  class MockRange {
    readonly start; readonly end;
    constructor(startLine: number, startColumn: number, endLine: number, endColumn: number) {
      this.start = { ...range(startLine).start, character: startColumn }; this.end = { ...range(endLine).end, character: endColumn };
    }
  }
  class MockSelection {
    readonly active; readonly anchor; readonly start; readonly end;
    constructor(start: vscode.Position, end: vscode.Position) { this.active = end; this.anchor = start; this.start = start; this.end = end; }
  }
  const loaded = loadHost('../../src/extension/editor/evaluationExplorer.js', {
    EventEmitter: Emitter, ThemeColor: class {}, Range: MockRange, Selection: MockSelection, DecorationRangeBehavior: { ClosedClosed: 0 },
    TextEditorRevealType: { InCenterIfOutsideViewport: 0 }, ViewColumn: { Beside: 2, One: 1 },
    Uri: { file: fileUri, joinPath: (base: vscode.Uri, ...parts: string[]) => fileUri(path.join(base.fsPath, ...parts)) },
    env: { clipboard: { writeText: async (text: string) => { copied.push(text); } } },
    commands: { registerCommand: () => disposable, executeCommand: async () => {} },
    debug: { startDebugging: async (_folder: unknown, config: unknown) => { launches.push(config); return true; } },
    languages: { registerHoverProvider: () => disposable, registerInlayHintsProvider: () => disposable },
    window: { activeTextEditor: editor, visibleTextEditors: visibleEditors, createTextEditorDecorationType: (options: { isWholeLine?: boolean }) => { const kind = { dispose() {} }; if (options.isWholeLine) previewKind = kind; return kind; },
      registerWebviewViewProvider: () => disposable, onDidChangeVisibleTextEditors: (callback: () => void) => { onEditors = callback; return disposable; },
      onDidChangeTextEditorSelection: (handler: (event: { textEditor: typeof editor }) => void) => { onSelection = handler; return disposable; },
      createWebviewPanel: () => ({ webview, get visible() { return panelVisible; }, onDidDispose: () => disposable,
        onDidChangeViewState: (callback: () => void) => { onPanelState = callback; return disposable; }, dispose() {}, reveal() {} }),
      showQuickPick: () => { throw new Error('Evaluation inspection must not open a flat picker'); },
      showTextDocument: async (_document: unknown, options: unknown) => { navigation.push(options); return editor; }, showInformationMessage: async (text: string) => { notices.push(text); } },
    workspace: { textDocuments: [source], onDidChangeTextDocument: () => disposable,
      getWorkspaceFolder: () => undefined, openTextDocument: async () => source },
  });
  assert.ok(object(loaded) && typeof loaded.EvaluationExplorer === 'function');
  const Constructor = loaded.EvaluationExplorer as typeof import('../../src/extension/editor/evaluationExplorer.js').EvaluationExplorer;
  const explorer = new Constructor({ storageUri: undefined, extensionUri: fileUri(path.resolve(__dirname, '../../..')) }, { error: () => {} });
  t.after(() => explorer.dispose());
  const at = { source: { path: file }, line: 1, column: 1, endLine: 1, endColumn: (code.split('\n')[0]?.length ?? 0) + 1, digest: sourceDigest(code) };
  explorer.event({ session, event: 'clangConstexpr/run', body: { version: 1, runId: 'run', phase: 'begin', translationUnit: file } });
  const root = { id: 'root', kind: 'evaluation', name: 'compute<int>()', status: 'completed', location: at,
    evaluationKind: 'templateInstantiation', templateContext: [{ name: 'compute<int>', location: at }] };
  const value = { id: 'value', kind: 'expression', parent: 'root', name: 'n + 1', value: '5', status: 'observed', location: at,
    replay: { evaluation: 1, instruction: 3, group: 'group', location: 'fingerprint' } };
  explorer.event({ session, event: 'clangConstexpr/observations', body: { version: 1, runId: 'run', records: [root, value] } });
  const webview: vscode.Webview = { options: {}, html: '', cspSource: 'mock-webview:', onDidReceiveMessage: () => disposable,
    postMessage: async (message: unknown) => { messages.push(message); return true; }, asWebviewUri: (uri) => uri };
  const view: vscode.WebviewView = { viewType: 'clang-constexpr.evaluations', webview, get visible() { return viewVisible; },
    onDidDispose: () => disposable, onDidChangeVisibility: (callback: () => void) => { onVisibility = callback; return disposable; }, show() {} };
  explorer.resolveWebviewView(view);
  return { explorer, session, file, source, configuration, copied, launches, messages, notices, decorations, previews, navigation, editor, root, value, webview,
    follow() { assert.ok(onSelection); onSelection({ textEditor: editor }); },
    hideGraph() { viewVisible = false; assert.ok(onVisibility); onVisibility(); },
    showGraph() { viewVisible = true; assert.ok(onVisibility); onVisibility(); },
    panelFocus() { assert.ok(onPanelState); onPanelState(); },
    hidePanel() { panelVisible = false; assert.ok(onPanelState); onPanelState(); },
    hideSource() { visibleEditors.length = 0; assert.ok(onEditors); onEditors(); } };
}

test('source selection displays the result/instantiation graph directly without a picker', async (t) => {
  const current = fixture(t);
  current.follow(); const state = current.explorer.snapshot();
  assert.equal(state.focus, 'record:value'); assert.match(state.reason, /Instantiating compute<int>/);
  assert.equal(state.nodes.find((node) => node.key === state.focus)?.value, '5');
  assert.ok(state.edges.some((edge) => edge.from === 'record:root' && edge.to === 'record:value'));
  await current.explorer.inspect(current.file, 1, 3); assert.equal(current.explorer.snapshot().focus, 'record:value');
  assert.ok(current.webview.html.includes('/dist/browser/webview/evaluations/main.js'));
  current.explorer.decorate(); assert.ok(current.decorations.at(-1)?.length);
});
test('graph navigation, direct source/copy actions and original-launch replay retain their targets', async (t) => {
  const current = fixture(t); await current.explorer.inspect(current.file, 1, 3);
  let state = current.explorer.snapshot();
  await current.explorer.message({ command: 'copy', revision: state.revision, key: state.focus }); assert.deepEqual(current.copied, ['5']);
  state = current.explorer.snapshot();
  await current.explorer.message({ command: 'select', revision: state.revision, key: 'record:root' });
  assert.equal(current.explorer.snapshot().focus, 'record:root');
  state = current.explorer.snapshot(); await current.explorer.message({ command: 'back', revision: state.revision });
  state = current.explorer.snapshot(); assert.equal(state.focus, 'record:value');
  current.configuration.args = ['-std=c++26'];
  await current.explorer.message({ command: 'replay', revision: state.revision, key: state.focus });
  const launch = current.launches[0]; assert.ok(object(launch) && object(launch.inspection));
  assert.deepEqual(launch.args, ['-std=c++20']); assert.deepEqual(launch.inspection.replay, current.value.replay);
});
test('obsolete and forged graph messages cannot replay a different or expired selection', async (t) => {
  const current = fixture(t); await current.explorer.inspect(current.file, 1, 3);
  const stale = current.explorer.snapshot();
  await current.explorer.message({ command: 'root', revision: stale.revision });
  await current.explorer.message({ command: 'replay', revision: stale.revision, key: stale.focus });
  assert.deepEqual(current.launches, []);
  const state = current.explorer.snapshot();
  await current.explorer.message({ command: 'reveal', revision: state.revision, key: '/arbitrary/path' });
  assert.deepEqual(current.notices, []);
});
test('modified and changed-source recordings remain visibly historical', async (t) => {
  const current = fixture(t); await current.explorer.inspect(current.file, 1, 3);
  current.source.isDirty = true;
  assert.match(current.explorer.snapshot().sourceStatus, /Source changed/);
  current.explorer.event({ session: current.session, event: 'clangConstexpr/run', body: { version: 1, runId: 'run', phase: 'modified', modified: true } });
  const state = current.explorer.snapshot(); assert.equal(state.replay, false); assert.match(state.replayReason, /debugger edits/);
  assert.match(state.notice, /Contains debugger edits/);
  assert.ok(state.notes.some((note) => note.includes('debugger edits')));
});
test('explicit inspection outside recorded spans does not show an unrelated old result', async (t) => {
  const current = fixture(t); await current.explorer.inspect(current.file, 1, 3);
  assert.equal(current.explorer.snapshot().focus, 'record:value');
  await current.explorer.inspect(current.file, 30, 1);
  assert.equal(current.explorer.snapshot().focus, undefined);
});
test('hover previews a verified source line without navigation or selection changes; click navigates', async (t) => {
  const current = fixture(t); await current.explorer.inspect(current.file, 1, 3);
  const state = current.explorer.snapshot(), selection = current.editor.selection;
  await current.explorer.message({ command: 'preview', revision: state.revision, key: 'record:root' });
  assert.equal(current.previews.at(-1)?.length, 1); assert.deepEqual(current.navigation, []);
  const highlighted = current.previews.at(-1)?.[0]; assert.ok(object(highlighted) && object(highlighted.start)); assert.equal(highlighted.start.line, 0);
  assert.equal(current.editor.selection, selection); assert.equal(current.explorer.snapshot().focus, state.focus);
  assert.equal(current.explorer.snapshot().revision, state.revision);
  await current.explorer.message({ command: 'preview', revision: state.revision, key: undefined });
  assert.deepEqual(current.previews.at(-1), []);
  await current.explorer.message({ command: 'select', revision: state.revision, key: 'record:root' });
  assert.deepEqual(current.navigation, [{ viewColumn: 1, preserveFocus: false }]);
  assert.notEqual(current.editor.selection, selection); assert.equal(current.explorer.snapshot().focus, 'record:root');
  assert.equal(current.editor.selection.active.line, 0); current.follow(); assert.equal(current.explorer.snapshot().focus, 'record:root');
  assert.deepEqual(current.previews.at(-1), []);
});
test('hover rejects changed, dirty, closed, forged and obsolete source targets', async (t) => {
  const current = fixture(t); await current.explorer.inspect(current.file, 1, 3);
  let state = current.explorer.snapshot();
  for (const condition of ['dirty', 'changed', 'closed', 'forged']) {
    current.source.isDirty = condition === 'dirty'; current.source.isClosed = condition === 'closed';
    current.source.version++; current.source.getText = () => condition === 'changed' ? 'changed source' : 'return n + 1;';
    await current.explorer.message({ command: 'preview', revision: state.revision, key: condition === 'forged' ? '/arbitrary/path' : state.focus });
    assert.deepEqual(current.previews.at(-1), []);
  }
  await current.explorer.message({ command: 'preview', revision: state.revision, key: state.focus });
  assert.equal(current.previews.at(-1)?.length, 1);
  await current.explorer.message({ command: 'root', revision: state.revision });
  assert.deepEqual(current.previews.at(-1), []);
  await current.explorer.message({ command: 'preview', revision: state.revision, key: state.focus });
  assert.deepEqual(current.previews.at(-1), []);
  state = current.explorer.snapshot();
  await current.explorer.message({ command: 'preview', revision: state.revision, key: state.focus });
  assert.equal(current.previews.at(-1)?.length, 1);
  current.explorer.dispose(); assert.deepEqual(current.previews.at(-1), []);
  assert.deepEqual(current.navigation, []);
});
test('activating a visible graph keeps click revisions valid; hiding it expires pending previews', async (t) => {
  const current = fixture(t); await current.explorer.inspect(current.file, 1, 3);
  const state = current.explorer.snapshot(); current.panelFocus();
  assert.equal(current.explorer.snapshot().revision, state.revision);
  await current.explorer.message({ command: 'preview', revision: state.revision, key: state.focus });
  assert.equal(current.previews.at(-1)?.length, 1);
  current.hidePanel(); assert.deepEqual(current.previews.at(-1), []);
  await current.explorer.message({ command: 'preview', revision: state.revision, key: state.focus });
  assert.deepEqual(current.previews.at(-1), []);
});
test('template hover uses its recorded use site, and hidden graph/source clears the preview', async (t) => {
  const current = fixture(t, 'return n + 1;\ncheck();');
  const useSite = { ...current.value.location, line: 2, endLine: 2, endColumn: 8 };
  current.explorer.event({ session: current.session, event: 'clangConstexpr/observations', body: { version: 1, runId: 'run',
    records: [{ ...current.root, templateContext: [{ name: 'compute<int>', location: useSite }] }] } });
  await current.explorer.inspect(current.file, 1, 3);
  const state = current.explorer.snapshot(), context = state.nodes.find((node) => node.role === 'context'); assert.ok(context);
  await current.explorer.message({ command: 'preview', revision: state.revision, key: context.key });
  const highlighted = current.previews.at(-1)?.[0]; assert.ok(object(highlighted) && object(highlighted.start)); assert.equal(highlighted.start.line, 1);
  current.hideGraph(); assert.deepEqual(current.previews.at(-1), []);
  await current.explorer.message({ command: 'preview', revision: state.revision, key: state.focus });
  assert.deepEqual(current.previews.at(-1), []);
  current.showGraph(); const shown = current.explorer.snapshot();
  await current.explorer.message({ command: 'preview', revision: shown.revision, key: shown.focus });
  assert.equal(current.previews.at(-1)?.length, 1);
  current.hideSource(); assert.deepEqual(current.previews.at(-1), []);
  await current.explorer.message({ command: 'preview', revision: shown.revision, key: shown.focus });
  assert.deepEqual(current.previews.at(-1), []); assert.deepEqual(current.navigation, []);
});

test('stops follow the current evaluation using source identity and recorded depth, not opcode display IDs', async (t) => {
  const current = fixture(t);
  current.explorer.event({ session: current.session, event: 'clangConstexpr/observations', body: { version: 1, runId: 'run', records: [
    { ...current.root, status: 'running', evaluation: 12 }, { ...current.value, evaluation: 12, instruction: 5, depth: 3 }] } });
  current.explorer.opcodes(current.session, { version: 1, runId: 'run', opcodes: [{ ...current.value.location, evaluation: 4, step: 5, depth: 3, text: 'AddSint32' }] });
  current.explorer.stopped(current.session, { clangConstexprRunId: 'run', clangConstexprStopId: '8',
    clangConstexprEvaluationRoot: current.root.location, clangConstexprLocation: current.value.location });
  let state = current.explorer.snapshot(); assert.equal(state.current, 'record:value');
  assert.equal(state.nodes.find((node) => node.current)?.stackDepth, 3); assert.match(state.trace, /Paused.*stack depth 3/);
  current.explorer.opcodes(current.session, { version: 1, runId: 'expired', opcodes: [{ ...current.value.location, evaluation: 4, step: 99, depth: 99, text: 'old' }] });
  current.explorer.stopped(current.session, { clangConstexprRunId: 'expired', clangConstexprEvaluationRoot: current.root.location, clangConstexprLocation: current.value.location });
  assert.equal(current.explorer.snapshot().current, 'record:value');
  current.explorer.continued(current.session); state = current.explorer.snapshot();
  assert.equal(state.current, undefined); assert.ok(state.nodes.every((node) => !node.current));
  current.explorer.ended(current.session); state = current.explorer.snapshot();
  assert.equal(state.current, undefined); assert.match(state.notice, /Partial recording/);
});
