import { test } from 'node:test';
import * as assert from 'node:assert/strict';
import { sourceIdentifiers } from '../../src/core/sourceIdentifiers.js';

test('lexical live values ignore comments, quoted/raw strings and literal prefixes', () => {
  const names = sourceIdentifiers('n + "fake" + u8"fake"; // fake\n/* fake\n fake */ n;\nR"tag(fake\n fake)tag"; n;');
  assert.deepEqual([...(names.get(0) ?? [])], ['n']);
  assert.equal(names.has(1), false); assert.deepEqual([...(names.get(2) ?? [])], ['n']);
  assert.equal(names.has(3), false); assert.deepEqual([...(names.get(4) ?? [])], ['n']);
});
test('Unicode identifiers and UTF-16 lines are preserved without matching members', () => {
  const names = sourceIdentifiers('数値 + naïve + obj.field + ptr -> field + ns::field + field;\n"🌱"; 数値;');
  assert.deepEqual([...(names.get(0) ?? [])], ['数値', 'naïve', 'obj', 'ptr', 'ns', 'field']);
  assert.deepEqual([...(names.get(1) ?? [])], ['数値']);
});
test('numeric suffixes and escaped newlines do not create variable names', () => {
  const names = sourceIdentifiers("0xdeadbeef + 1.2e+3 + 42_suffix + n; // hidden \\\n still_hidden\n n;");
  assert.deepEqual([...(names.get(0) ?? [])], ['n']); assert.equal(names.has(1), false);
  assert.deepEqual([...(names.get(2) ?? [])], ['n']);
});
