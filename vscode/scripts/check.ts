import * as assert from 'node:assert/strict';
import * as fs from 'node:fs';
import * as path from 'node:path';
import { spawnSync } from 'node:child_process';
import { object } from '../src/protocol/inspection.js';

const root = path.resolve(__dirname, '../..');
function files(directory: string): string[] {
  return fs.readdirSync(directory, { withFileTypes: true }).flatMap((entry) => {
    const target = path.join(directory, entry.name);
    return entry.isDirectory() ? files(target) : [target];
  });
}
function readJson(file: string): unknown { return JSON.parse(fs.readFileSync(file, 'utf8')); }
function checkSyntax(file: string, esm = false): void {
  const result = spawnSync(process.execPath, esm ? ['--input-type=module', '--check'] : ['--check', file],
    { stdio: esm ? ['pipe', 'inherit', 'inherit'] : 'inherit', ...(esm ? { input: fs.readFileSync(file) } : {}) });
  if (result.error) throw result.error;
  assert.equal(result.status, 0, `Invalid emitted JavaScript: ${file}`);
}
const manifest = readJson(path.join(root, 'package.json'));
assert.ok(object(manifest) && typeof manifest.main === 'string');
assert.equal(manifest.main, './dist/src/extension/activate.js');
require.resolve(path.resolve(root, manifest.main));
assert.ok(!fs.existsSync(path.join(root, ".vscodeignore")), "VSCE rejects combining files with .vscodeignore");
const sources = ['src', 'webview', 'test', 'scripts'].flatMap((directory) => files(path.join(root, directory)));
assert.ok(!sources.some((file) => file.endsWith('.js')), 'Authored JavaScript must be migrated');
const emitted = files(path.join(root, 'dist')).filter((file) => file.endsWith('.js'));
for (const file of emitted) {
  const browser = file.startsWith(path.join(root, 'dist/browser/'));
  checkSyntax(file, browser);
  const content = fs.readFileSync(file, 'utf8');
  const relative = path.relative(path.join(root, 'dist/src'), file).split(path.sep).join('/');
  const dependencies = browser ? /\bfrom\s*["']([^"']+)["']/g : /\brequire\(["']([^"']+)["']\)/g;
  for (const match of content.matchAll(dependencies)) {
    const dependency = match[1];
    assert.ok(dependency);
    if (browser) assert.ok(dependency.startsWith('.'), `Browser module imports a host dependency: ${dependency}`);
    if (dependency.startsWith('.')) {
      const target = require.resolve(path.resolve(path.dirname(file), dependency));
      if (!relative.startsWith('extension/') && !relative.startsWith('..'))
        assert.ok(!target.startsWith(path.join(root, 'dist/src/extension/')), `${relative} imports editor integration`);
    }
    assert.ok(dependency !== 'vscode' || relative.startsWith('extension/'), `${relative} imports the editor API`);
  }
  assert.ok(relative.startsWith('..') || !content.includes('.customRequest(') || relative === 'extension/debug/client.js', `${relative} bypasses the protocol client`);
}
for (const name of ['memory', 'disassembly', 'evaluations']) {
  const html = fs.readFileSync(path.join(root, 'webview', name, 'index.html'), 'utf8');
  assert.match(html, /<script type="module"/);
  assert.match(html, /\{\{SCRIPT_URI\}\}/);
  for (const asset of [`webview/${name}/index.html`, `webview/${name}/styles.css`, `dist/browser/webview/${name}/main.js`])
    assert.ok(fs.statSync(path.join(root, asset)).isFile(), `Missing asset: ${asset}`);
}
// npm's package file list verifies the actual manifest include rules without
// installing tooling or invoking VS Code/Clang. VSCE uses the same files list.
const pack = spawnSync(process.platform === 'win32' ? 'npm.cmd' : 'npm', ['pack', '--dry-run', '--ignore-scripts', '--json'],
  { cwd: root, encoding: 'utf8', env: { ...process.env, npm_config_cache: path.join(root, 'node_modules/.cache/npm') } });
if (pack.error) throw pack.error;
assert.equal(pack.status, 0, pack.stderr);
const output: unknown = JSON.parse(pack.stdout);
// npm 12 keys the pack result by package name. Earlier releases use an array.
const packages = Array.isArray(output) ? output : object(output) ? Object.values(output) : [];
assert.ok(Array.isArray(packages) && object(packages[0]) && Array.isArray(packages[0].files));
const packaged = new Set(packages[0].files.flatMap((item: unknown): string[] => object(item) && typeof item.path === 'string' ? [item.path] : []));
for (const file of emitted.filter((file) => file.startsWith(path.join(root, 'dist/src/')) || file.startsWith(path.join(root, 'dist/browser/'))))
  assert.ok(packaged.has(path.relative(root, file).split(path.sep).join('/')), `Emitted module missing from package: ${file}`);
for (const name of ['memory', 'disassembly', 'evaluations']) for (const file of ['index.html', 'styles.css'])
  assert.ok(packaged.has(`webview/${name}/${file}`));
assert.ok(![...packaged].some((file) => /^(?:src|test|scripts|node_modules|dist\/test|dist\/scripts)\//.test(file)), 'Package includes development sources');
console.log(`Checked ${sources.filter((file) => file.endsWith('.ts')).length} TypeScript sources, ${emitted.length} emitted modules, boundaries and ${packaged.size} package files.`);
