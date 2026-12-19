import { test } from 'node:test';
import * as assert from 'node:assert/strict';
import type * as vscode from 'vscode';
import { object } from '../../src/protocol/inspection.js';
import type { StopInfo } from '../../src/protocol/types.js';
import { loadHost } from './host.js';

const logger = { info() {}, error() {}, show() {}, dap() {}, adapterOutput() {} };
function tracker() {
  const loaded = loadHost('../../src/extension/debug/session.js', {});
  assert.ok(object(loaded) && typeof loaded.ConstexprDebugAdapterTrackerFactory === 'function');
  const Constructor = loaded.ConstexprDebugAdapterTrackerFactory as typeof import('../../src/extension/debug/session.js').ConstexprDebugAdapterTrackerFactory;
  const stops: StopInfo[] = [], transitions: string[] = [];
  const factory = new Constructor(logger, (_session, root) => { if (root) transitions.push('root'); },
    (_session, stop) => { stops.push(stop); transitions.push(`stop:${stop.clangConstexprStopId}`); }, () => transitions.push('continued'), () => {});
  const session: vscode.DebugSession = { id: 'session', name: 'Test', type: 'clang-constexpr', workspaceFolder: undefined,
    configuration: { type: 'clang-constexpr', request: 'launch', name: 'Test' }, customRequest: async () => ({}), getDebugProtocolBreakpoint: async () => undefined };
  const result = factory.createDebugAdapterTracker(session);
  assert.ok(result.onWillReceiveMessage && result.onDidSendMessage);
  return { transitions, stops, receive: result.onWillReceiveMessage, send: result.onDidSendMessage, tracker: result };
}

test('failed stepping requests restore their still-paused stop', () => {
  for (const command of ['continue', 'next', 'stepIn', 'stepOut', 'stepBack', 'reverseContinue', 'restart']) {
    const view = tracker();
    view.send({ type: 'event', event: 'stopped', body: { clangConstexprStopId: '8' } });
    view.receive({ type: 'request', command, seq: 42 });
    assert.equal(view.transitions.at(-1), 'continued');
    view.send({ type: 'response', command, request_seq: 42, success: false });
    assert.equal(view.transitions.at(-1), 'stop:8'); assert.equal(view.stops.length, 2);
  }
});
test('late step failures cannot resurrect continued or newer stops', () => {
  for (const event of ['continued', 'exited', 'terminated', 'stopped']) {
    const view = tracker();
    view.send({ type: 'event', event: 'stopped', body: { clangConstexprStopId: '8' } });
    view.receive({ type: 'request', command: 'stepBack', seq: 42 });
    view.send({ type: 'event', event, body: event === 'stopped' ? { clangConstexprStopId: '9' } : {} });
    view.send({ type: 'response', command: 'stepBack', request_seq: 42, success: false });
    assert.equal(view.stops.length, event === 'stopped' ? 2 : 1);
    assert.equal(view.stops.at(-1)?.clangConstexprStopId, event === 'stopped' ? '9' : '8');
  }
});
test('an older failed resume cannot replace a newer request or transport exit', () => {
  const view = tracker();
  view.send({ type: 'event', event: 'stopped', body: { clangConstexprStopId: '8' } });
  view.receive({ type: 'request', command: 'next', seq: 40 });
  view.receive({ type: 'request', command: 'stepBack', seq: 42 });
  view.send({ type: 'response', command: 'next', request_seq: 40, success: false }); assert.equal(view.stops.length, 1);
  view.tracker.onExit?.(1, undefined);
  view.send({ type: 'response', command: 'stepBack', request_seq: 42, success: false }); assert.equal(view.stops.length, 1);
});
function provider(settings: Record<string, unknown> = {}) {
  const errors: string[] = [];
  const loaded = loadHost('../../src/extension/debug/session.js', { workspace: { getConfiguration: () => ({ get: (name: string, fallback: unknown) => settings[name] ?? fallback }) },
    window: { showErrorMessage: (value: string) => { errors.push(value); return Promise.resolve(undefined); } } });
  assert.ok(object(loaded) && typeof loaded.ConstexprDebugConfigurationProvider === 'function');
  const Constructor = loaded.ConstexprDebugConfigurationProvider as typeof import('../../src/extension/debug/session.js').ConstexprDebugConfigurationProvider;
  return { value: new Constructor(logger), errors };
}
const launch = { type: 'clang-constexpr', request: 'launch', name: 'Test', program: '${file}' };
test('malformed custom launch fields fail before path operations', () => {
  for (const invalid of [{ program: 17 }, { program: null }, { cwd: 17 }, { args: 'bad' }, { args: [17] }, { stopOnEntry: 'true' }]) {
    const { value, errors } = provider();
    assert.equal(value.resolveDebugConfiguration(undefined, { ...launch, ...invalid }), undefined);
    assert.equal(errors.length, 1);
  }
});
test('malformed default settings fail through normal configuration errors', () => {
  for (const settings of [{ defaultArguments: 'bad' }, { defaultArguments: [17] }, { defaultStopOnEntry: 'true' }, { defaultStepGranularity: 'bad' }]) {
    const { value, errors } = provider(settings);
    assert.equal(value.resolveDebugConfiguration(undefined, launch), undefined); assert.equal(errors.length, 1);
  }
});
test('valid launch substitution and settings survive the narrow boundary', () => {
  const { value, errors } = provider({ defaultArguments: ['-std=c++23'] });
  const resolved = value.resolveDebugConfiguration(undefined, launch); assert.ok(resolved);
  assert.equal(resolved.program, '${file}'); assert.deepEqual(resolved.args, ['-std=c++23']);
  const substituted = value.resolveDebugConfigurationWithSubstitutedVariables(undefined, { ...resolved, program: '/project/a.cpp' });
  assert.equal(substituted?.program, '/project/a.cpp'); assert.deepEqual(errors, []);
});
