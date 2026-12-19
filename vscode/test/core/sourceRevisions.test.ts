import { test } from 'node:test';
import * as assert from 'node:assert/strict';
import { SourceRevisions } from '../../src/core/sourceRevisions.js';

test('saving an edited document cannot restore old cost-trace positions', () => {
  const revisions = new SourceRevisions();
  assert.equal(revisions.allows('/a.cpp', 'original', false), true);
  revisions.changed('/a.cpp'); assert.equal(revisions.allows('/a.cpp', 'edited', true), false);
  assert.equal(revisions.allows('/a.cpp', 'edited', false), false);
  assert.equal(revisions.allows('/a.cpp', 'original', false), true);
  revisions.clear(); assert.equal(revisions.allows('/a.cpp', 'edited', false), true);
});
test('edits before first trace display remain unverified until reload', () => {
  const revisions = new SourceRevisions(); revisions.changed('/a.cpp');
  assert.equal(revisions.allows('/a.cpp', 'edited', false), false);
  assert.equal(revisions.allows('/other.cpp', 'other', false), true);
});
