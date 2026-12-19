import { spawn } from 'node:child_process';

// Compile host and browser independently; neither watcher invokes native tools.
const children = ['tsconfig.json', 'tsconfig.webview.json'].map((config) =>
  spawn(process.execPath, [require.resolve('typescript/bin/tsc'), '-p', config, '--watch', '--preserveWatchOutput'], { stdio: 'inherit' }));
function stop(): void { for (const child of children) child.kill(); }
for (const signal of ['SIGINT', 'SIGTERM'] as const) process.once(signal, () => { stop(); process.exit(0); });
for (const child of children) {
  child.once('error', (error) => { console.error(error.message); stop(); process.exitCode = 1; });
  child.once('exit', (code) => { if (code) { stop(); process.exitCode = code; } });
}
