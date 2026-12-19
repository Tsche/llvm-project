import { test } from 'node:test';
import * as assert from 'node:assert/strict';
import { LiveValueFrames, inlineValueText } from '../../src/core/liveValueFrames.js';
import { deferred } from '../extension/host.js';

const info = { clangConstexprStopId: '8' };
test('frame requests share one pending reply within a pause', async () => {
  const frames = new LiveValueFrames(), reply = deferred<ReadonlyMap<string, string>>();
  frames.stopped('session', info);
  const stop = frames.current('session'); assert.ok(stop);
  let requests = 0;
  const load = () => { ++requests; return reply.promise; };
  const first = stop.frame(4097, load), second = stop.frame(4097, load);
  reply.resolve(new Map([['n', '17']]));
  assert.deepEqual([...await first], [['n', '17']]); assert.equal(await first, await second);
  assert.equal(requests, 1);
});
test('resuming clears frame requests and repeated wire IDs create new pauses', async () => {
  const frames = new LiveValueFrames(); frames.stopped('session', info);
  const before = frames.current('session'); assert.ok(before);
  let requests = 0;
  const load = async () => new Map([['n', String(++requests)]]);
  await before.frame(4097, load); frames.continued('session'); assert.equal(frames.current('session'), undefined);
  frames.stopped('session', info);
  const after = frames.current('session'); assert.ok(after); assert.notEqual(before, after);
  assert.equal((await after.frame(4097, load)).get('n'), '2');
  frames.clear(); assert.equal(frames.current('session'), undefined);
});
test('a failed frame read can retry without discarding another frame', async () => {
  const frames = new LiveValueFrames(); frames.stopped('session', info);
  const stop = frames.current('session'); assert.ok(stop);
  const caller = await stop.frame(4100, async () => new Map([['caller', '1']]));
  await assert.rejects(stop.frame(4097, async () => { throw new Error('read failed'); }), /read failed/);
  assert.equal((await stop.frame(4097, async () => new Map([['callee', '2']]))).get('callee'), '2');
  assert.equal(await stop.frame(4100, async () => { throw new Error('unexpected reread'); }), caller);
});
test('an obsolete failed request cannot evict a fresh request', async () => {
  const frames = new LiveValueFrames(); frames.stopped('session', info);
  const stop = frames.current('session'); assert.ok(stop);
  let reject: ((error: Error) => void) | undefined;
  const old = stop.frame(4097, () => new Promise((_, fail) => { reject = fail; }));
  const rejected = assert.rejects(old, /old/);
  stop.clear(); const fresh = await stop.frame(4097, async () => new Map([['n', 'new']]));
  assert.ok(reject); reject(new Error('old')); await rejected;
  assert.equal(await stop.frame(4097, async () => { throw new Error('unexpected reread'); }), fresh);
});
test('inline presentation uses known identifiers and bounded values', () => {
  const variables = new Map([['n', '17\n  18'], ['unused', '9'], ['large', 'x'.repeat(100)]]);
  assert.equal(inlineValueText(variables, new Set(['n', 'large'])), `n = 17 18  ·  large = ${'x'.repeat(80)}`);
});

test('run fingerprints survive pause changes and clear at explicit run/session boundaries', () => {
  const frames = new LiveValueFrames();
  frames.started('s', [{ file: '/caller.cpp', digest: 'original', dirty: false }], 'run');
  frames.stopped('s', { clangConstexprRunId: 'run' });
  assert.equal(frames.matchesSource('s', '/caller.cpp', 'original'), true);
  frames.continued('s'); assert.equal(frames.matchesSource('s', '/caller.cpp', 'original'), false);
  frames.stopped('s', { clangConstexprRunId: 'run' });
  assert.equal(frames.matchesSource('s', '/caller.cpp', 'changed'), false);
  assert.equal(frames.matchesSource('s', '/caller.cpp', 'original'), true);
  frames.stopped('s', { clangConstexprRunId: 'missed-new-run' });
  assert.equal(frames.matchesSource('s', '/caller.cpp', 'original'), false);
  frames.started('s', [{ file: '/caller.cpp', digest: 'changed', dirty: false }], 'new');
  frames.stopped('s', { clangConstexprRunId: 'new' });
  assert.equal(frames.matchesSource('s', '/caller.cpp', 'changed'), true);
  frames.ended('s'); frames.stopped('s', { clangConstexprRunId: 'new' });
  assert.equal(frames.matchesSource('s', '/caller.cpp', 'changed'), false);
});
test('native digests verify only their own files and may supersede editor launch snapshots', () => {
  const frames = new LiveValueFrames((file) => file.toLowerCase());
  frames.started('s', [{ file: '/CALLER.cpp', digest: 'caller', dirty: false }, { file: '/CALLEE.cpp', digest: 'old', dirty: true }], 'run');
  frames.stopped('s', { clangConstexprRunId: 'run', clangConstexprLocation: {
    source: { path: '/callee.cpp' }, line: 1, column: 1, endLine: 1, endColumn: 2, digest: 'compiled',
  } });
  assert.equal(frames.matchesSource('s', '/callee.cpp', 'compiled'), true);
  assert.equal(frames.matchesSource('s', '/caller.cpp', 'caller'), true);
  assert.equal(frames.matchesSource('s', '/caller.cpp', 'compiled'), false);
  assert.equal(frames.matchesSource('s', '/new.cpp', 'compiled'), false);
});
test('dirty launch buffers and conflicting native source digests are unverifiable', () => {
  const frames = new LiveValueFrames();
  frames.started('s', [{ file: '/dirty.cpp', digest: 'unsaved', dirty: true }], 'run');
  frames.stopped('s', { clangConstexprRunId: 'run', clangConstexprLocation: {
    source: { path: '/a.cpp' }, line: 1, column: 1, endLine: 1, endColumn: 2, digest: 'one',
  }, clangConstexprEvaluationRoot: {
    source: { path: '/a.cpp' }, line: 1, column: 1, endLine: 1, endColumn: 2, digest: 'two',
  } });
  assert.equal(frames.matchesSource('s', '/dirty.cpp', 'unsaved'), false);
  assert.equal(frames.matchesSource('s', '/a.cpp', 'one'), false);
  assert.equal(frames.matchesSource('s', '/a.cpp', 'two'), false);
});
