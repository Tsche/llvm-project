import { test } from 'node:test';
import * as assert from 'node:assert/strict';
import type * as vscode from 'vscode';
import type { ClientSession } from '../../src/extension/debug/types.js';
import type { StopInfo } from '../../src/protocol/types.js';
import { sourceDigest } from '../../src/platform/digest.js';
import { object } from '../../src/protocol/inspection.js';
import { deferred, disposable, loadHost, Emitter, document, range, uri } from './host.js';

function source(text: string, file = '/extension') {
  let contents = text;
  const value = { ...document(text), uri: { ...uri, path: file, fsPath: file, with: uri.with, toJSON: uri.toJSON, toString: () => `file://${file}` } };
  value.getText = () => contents;
  value.lineAt = (line: number | vscode.Position) => document(contents).lineAt(typeof line === "number" ? line : line.line);
  return { document: value, save(changed: string) { contents = changed; ++value.version; value.isDirty = false; } };
}
function stop(file: string, text: string): StopInfo {
  return { clangConstexprStopId: '8', clangConstexprRunId: 'run', clangConstexprLocation: {
    source: { path: file }, line: 1, column: 1, endLine: 1, endColumn: text.length + 1, digest: sourceDigest(text),
  } };
}
const scopes = { scopes: [{ name: 'Locals', variablesReference: 1002 }] };
const variables = { variables: [{ name: 'n', value: '17' }] };
type Request = (command: string, args: unknown) => Promise<unknown>;

function fixture(documents: readonly vscode.TextDocument[], info: StopInfo, request: Request = async (command) => command === 'scopes' ? scopes : variables) {
  const requests: [string, unknown][] = [], errors: string[] = [];
  const session: ClientSession = { id: 's', type: 'clang-constexpr', configuration: { type: 'clang-constexpr', name: 'Test', request: 'launch' },
    customRequest: async (command, args) => { requests.push([command, args]); return request(command, args); } };
  const debug: { activeDebugSession: ClientSession | undefined; activeStackItem?: unknown } = { activeDebugSession: session };
  const loaded = loadHost('../../src/extension/editor/liveValues.js', { debug, workspace: { textDocuments: documents }, EventEmitter: Emitter,
    languages: { registerInlineValuesProvider: () => disposable },
    InlineValueText: class { constructor(readonly range: vscode.Range, readonly text: string) {} } });
  assert.ok(object(loaded) && typeof loaded.LiveValues === 'function');
  // The checked constructor assertion is isolated to the CJS runtime mock.
  const Constructor = loaded.LiveValues as typeof import('../../src/extension/editor/liveValues.js').LiveValues;
  const view = new Constructor({ error: (message) => errors.push(message) });
  view.started(session, 'run'); view.stopped(session, info);
  const token = { isCancellationRequested: false, onCancellationRequested: () => disposable };
  return { view, session, debug, requests, errors, token,
    provide(document: vscode.TextDocument, frameId = 4097) {
      return view.provide(document, range(), { frameId, stoppedLocation: range() }, token);
    } };
}

test('live inline values use selected-frame scopes and clear on resume', async () => {
  const text = 'return n + 1;', code = source(text), current = fixture([code.document], stop('/extension', text));
  assert.equal((await current.provide(code.document))[0]?.text, 'n = 17');
  assert.deepEqual(current.requests[0], ['scopes', { frameId: 4097 }]);
  current.view.continued(current.session); assert.deepEqual(await current.provide(code.document), []);
  current.view.stopped(current.session, stop('/extension', text));
  assert.equal((await current.provide(code.document))[0]?.text, 'n = 17');
  assert.equal(current.requests.filter(([command]) => command === 'scopes').length, 2);
  current.view.dispose();
});
test('a repeated wire stop ID still invalidates earlier inline replies', async () => {
  const reply = deferred<unknown>(), code = source('n;');
  const current = fixture([code.document], stop('/extension', 'n;'), async (command) => command === 'scopes' ? scopes : reply.promise);
  const pending = current.provide(code.document);
  current.view.continued(current.session); current.view.stopped(current.session, stop('/extension', 'n;'));
  reply.resolve(variables); assert.deepEqual(await pending, []); current.view.dispose();
});
test('edit and save while scopes are pending rejects that reply and subsequent calls', async () => {
  const reply = deferred<unknown>(), code = source('return n;');
  const current = fixture([code.document], stop('/extension', 'return n;'), async (command) => command === 'scopes' ? reply.promise : variables);
  const pending = current.provide(code.document);
  code.save('return n + 100;'); reply.resolve(scopes);
  assert.deepEqual(await pending, []);
  assert.deepEqual(await current.provide(code.document), []);
  assert.equal(current.requests.filter(([command]) => command === 'scopes').length, 1);
  current.view.dispose();
});
test('edit and save while variables are pending cannot repaint new source', async () => {
  const reply = deferred<unknown>(), issued = deferred<void>(), code = source('return n;');
  const current = fixture([code.document], stop('/extension', 'return n;'), async (command) => {
    if (command === 'scopes') return scopes;
    issued.resolve(); return reply.promise;
  });
  const pending = current.provide(code.document); await issued.promise;
  code.save('return n * 2;'); reply.resolve(variables);
  assert.deepEqual(await pending, []); assert.deepEqual(await current.provide(code.document), []);
  current.view.dispose();
});
test('a saved change before the first inline call conflicts with the native digest', async () => {
  const code = source('return n + 1;');
  const current = fixture([], stop('/extension', 'return n;'));
  assert.deepEqual(await current.provide(code.document), []); assert.deepEqual(current.requests, []);
  current.view.dispose();
});
test('pinned run sources reject saved edits even without native digests', async () => {
  const code = source('return n;'), info = { clangConstexprStopId: '8', clangConstexprRunId: 'run' };
  const current = fixture([code.document], info);
  code.save('return n + 1;'); assert.deepEqual(await current.provide(code.document), []);
  current.view.continued(current.session); current.view.stopped(current.session, info);
  assert.deepEqual(await current.provide(code.document), []); assert.deepEqual(current.requests, []);
  // A fresh compilation explicitly establishes a new source revision.
  current.view.started(current.session, 'new'); current.view.stopped(current.session, { ...info, clangConstexprRunId: 'new' });
  assert.equal((await current.provide(code.document))[0]?.text, 'n = 17'); current.view.dispose();
});
test('selected caller files use their own run revision rather than the top-frame digest', async () => {
  const callee = source('other();', '/callee.cpp'), caller = source('return n;', '/caller.cpp');
  const current = fixture([callee.document, caller.document], stop('/callee.cpp', 'other();'));
  current.debug.activeStackItem = { session: current.session, frameId: 4100 };
  assert.equal((await current.provide(caller.document, 4100))[0]?.text, 'n = 17');
  assert.deepEqual(current.requests[0], ['scopes', { frameId: 4100 }]);
  caller.save('return n + 1;'); assert.deepEqual(await current.provide(caller.document, 4100), []);
  current.view.dispose();
});
test('an unpinned caller file is omitted rather than borrowing unrelated provenance', async () => {
  const callee = source('other();', '/callee.cpp'), caller = source('return n;', '/caller.cpp');
  const current = fixture([callee.document], stop('/callee.cpp', 'other();'));
  assert.deepEqual(await current.provide(caller.document, 4100), []); assert.deepEqual(current.requests, []);
  current.view.dispose();
});
test('a document revision change rejects pending values even if text is restored', async () => {
  const reply = deferred<unknown>(), code = source('return n;');
  const current = fixture([code.document], stop('/extension', 'return n;'), async (command) => command === 'scopes' ? reply.promise : variables);
  const pending = current.provide(code.document); code.save('return n;'); reply.resolve(scopes);
  assert.deepEqual(await pending, []);
  assert.equal((await current.provide(code.document))[0]?.text, 'n = 17'); current.view.dispose();
});
test('focus, selected-frame, cancellation and disposal invalidate pending values', async () => {
  for (const cause of ['focus', 'frame', 'cancel', 'dispose'] as const) {
    const reply = deferred<unknown>(), code = source('return n;');
    const current = fixture([code.document], stop('/extension', 'return n;'), async (command) => command === 'scopes' ? reply.promise : variables);
    const pending = current.provide(code.document);
    if (cause === 'focus') current.debug.activeDebugSession = undefined;
    else if (cause === 'frame') current.debug.activeStackItem = { session: current.session, frameId: 4100 };
    else if (cause === 'cancel') current.token.isCancellationRequested = true;
    else current.view.dispose();
    reply.resolve(scopes); assert.deepEqual(await pending, []);
    if (cause !== 'dispose') current.view.dispose();
  }
});

test('native root digests can verify caller files that were not open at launch', async () => {
  const caller = source('return n;', '/caller.cpp');
  const root = stop('/caller.cpp', 'return n;').clangConstexprLocation; assert.ok(root);
  const info = { ...stop('/callee.cpp', 'other();'), clangConstexprEvaluationRoot: root };
  const current = fixture([], info);
  assert.equal((await current.provide(caller.document, 4100))[0]?.text, 'n = 17');
  current.view.dispose();
});

test('accepted run mutations refresh same-stop values while stale mutations stay ignored', async () => {
  let value = '17';
  const code = source('return n;'), current = fixture([code.document], stop('/extension', 'return n;'),
    async (command) => command === 'scopes' ? scopes : { variables: [{ name: 'n', value }] });
  assert.equal((await current.provide(code.document))[0]?.text, 'n = 17');
  value = '99'; current.view.invalidated(current.session, 'old-run');
  assert.equal((await current.provide(code.document))[0]?.text, 'n = 17');
  current.view.invalidated(current.session, 'run');
  assert.equal((await current.provide(code.document))[0]?.text, 'n = 99');
  current.view.continued(current.session); current.view.invalidated(current.session, 'run');
  assert.deepEqual(await current.provide(code.document), []); current.view.dispose();
});
test('a mutation invalidates an already pending inline read at the same stop', async () => {
  const reply = deferred<unknown>(), code = source('return n;');
  const current = fixture([code.document], stop('/extension', 'return n;'), async (command) => command === 'scopes' ? reply.promise : variables);
  const pending = current.provide(code.document);
  current.view.invalidated(current.session, 'run'); reply.resolve(scopes);
  assert.deepEqual(await pending, []); current.view.dispose();
});
