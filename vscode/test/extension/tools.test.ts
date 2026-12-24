import { test } from "node:test";
import * as assert from "node:assert/strict";
import * as path from "node:path";
import type * as vscode from "vscode";
import { document, loadHost } from "./host.js";

test("LLDB launch uses the selected backend and preserves source and flags", async () => {
  const source = "/tmp/a file with 'quotes'.cpp";
  const flags = ["-std=c++23", "-DMSG=hello world"];
  const settings: Record<string, unknown> = {
    debugAdapterPath: path.resolve("bin/clang-constexpr-debug"),
    lldbPluginPath: __filename,
    defaultArguments: flags,
  };
  const doc = document("");
  const terminals: vscode.TerminalOptions[] = [];
  const host = {
    window: {
      activeTextEditor: { document: { ...doc, uri: { ...doc.uri, fsPath: source } } },
      createTerminal(options: vscode.TerminalOptions) {
        terminals.push(options);
        return { show() {} };
      },
    },
    workspace: {
      isTrusted: true, getWorkspaceFolder: () => undefined,
      getConfiguration: () => ({ get: (name: string, fallback: unknown) => settings[name] ?? fallback }),
    },
  };
  const tools = loadHost("../../src/extension/tools.js", host) as typeof import("../../src/extension/tools.js");
  await tools.runTool("lldb", { info() {}, error() {}, show() {} });
  assert.equal(terminals.length, 1);
  const terminal = terminals[0]!;
  assert.equal(terminal.env?.CLANG_CONSTEXPR_LAUNCH, JSON.stringify([source, "--", ...flags]));
  assert.equal(terminal.env?.CLANG_CONSTEXPR_DEBUG, undefined);
  assert.deepEqual(terminal.shellArgs, ["-o", "plugin load " + JSON.stringify(__filename),
    "-o", "constexpr launch --from-editor"]);
  settings.lldbBackend = "process";
  delete settings.lldbPluginPath;
  await tools.runTool("lldb", { info() {}, error() {}, show() {} });
  assert.equal(terminals.length, 2);
  assert.deepEqual(terminals[1]!.shellArgs, [
    "-o", 'settings set -- target.run-args "-std=c++23" "-DMSG=hello world"',
    "-o", "process connect -p constexpr " + JSON.stringify(source),
  ]);
});
