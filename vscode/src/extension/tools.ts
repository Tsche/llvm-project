import { execFile } from "node:child_process";
import { existsSync } from "node:fs";
import { mkdtemp, rm } from "node:fs/promises";
import { tmpdir } from "node:os";
import * as path from "node:path";
import { promisify } from "node:util";
import * as vscode from "vscode";
import { activeSourceDocument, configurationFor, DEFAULT_ADAPTER, errorText,
  expandAdapterPath, offerFailureActions } from "./debug/session.js";
import type { Logger } from "./debug/types.js";

const run = promisify(execFile);

export async function runTool(mode: "coverage" | "lldb", logger: Logger) {
  try {
    if (!vscode.workspace.isTrusted) throw new Error("Trust the workspace to run compiler tools.");
    const doc = activeSourceDocument();
    if (!doc || (doc.isDirty && !await doc.save())) {
      throw new Error("Open and save a C or C++ source file first.");
    }
    const folder = vscode.workspace.getWorkspaceFolder(doc.uri);
    const settings = configurationFor(folder);
    const adapter = expandAdapterPath(settings.get("debugAdapterPath", DEFAULT_ADAPTER), folder);
    const source = doc.uri.fsPath;
    const cwd = folder?.uri.fsPath ?? path.dirname(source);
    const flags = settings.get<string[]>("defaultArguments", []);
    if (!Array.isArray(flags) || flags.some(flag => typeof flag !== "string")) {
      throw new Error("clang-constexpr.defaultArguments must be an array of strings.");
    }
    const args = flags.length ? flags : doc.languageId === "cpp" ? ["-std=c++20"] : [];
    const sibling = (name: string) => path.join(path.dirname(adapter), name);
    if (mode === "lldb") {
      const shellPath = expandAdapterPath(settings.get("lldbPath", "lldb"), folder);
      if (settings.get<string>("lldbBackend", "command") === "process") {
        // LLDB performs backtick substitution even inside quoted arguments.
        if ([source, ...args].some(arg => /[\x00-\x1f`]/.test(arg))) {
          throw new Error("Unsupported control character or backtick in LLDB arguments.");
        }
        const shellArgs: string[] = [];
        if (args.length) {
          const flags = args.map(arg => JSON.stringify(arg)).join(" ");
          shellArgs.push("-o", "settings set -- target.run-args " + flags);
        }
        shellArgs.push("-o", "process connect -p constexpr " + JSON.stringify(source));
        vscode.window.createTerminal({ name: "constexpr LLDB", cwd, shellPath, shellArgs }).show();
        return;
      }
      const configured = settings.get("lldbPluginPath", "");
      const plugin = configured ? expandAdapterPath(configured, folder)
        : path.isAbsolute(adapter) ? sibling("clang-constexpr-lldb.so")
        : (process.env.PATH ?? "").split(path.delimiter)
          .filter(dir => path.isAbsolute(dir))
          .map(dir => path.join(dir, "clang-constexpr-lldb.so")).find(existsSync);
      if (!plugin || !path.isAbsolute(plugin) || !existsSync(plugin)) {
        throw new Error("Set clang-constexpr.lldbPluginPath to the installed clang-constexpr-lldb.so file.");
      }
      if (/[\r\n`]/.test(plugin)) throw new Error("Unsupported character in LLDB plugin path.");
      vscode.window.createTerminal({
        name: "constexpr LLDB", cwd,
        shellPath,
        shellArgs: ["-o", "plugin load " + JSON.stringify(plugin),
                    "-o", "constexpr launch --from-editor"],
        env: { CLANG_CONSTEXPR_LAUNCH: JSON.stringify([source, "--", ...args]) },
      }).show();
      return;
    }
    const dir = await mkdtemp(path.join(tmpdir(), "constexpr-"));
    try {
      const prefix = path.join(dir, "coverage");
      const opts = { cwd, maxBuffer: 32 * 1024 * 1024 };
      await run(sibling("clang-constexpr-cov"),
        ["--format=llvm", "--output=" + prefix, source, "--", ...args], opts);
      const { stdout } = await run(sibling("llvm-cov"),
        ["show", prefix + ".o", "-instr-profile=" + prefix + ".profdata", "-use-color=false"], opts);
      await vscode.window.showTextDocument(await vscode.workspace.openTextDocument({
        language: "plaintext", content: stdout,
      }), vscode.ViewColumn.Beside);
    } finally {
      await rm(dir, { recursive: true, force: true });
    }
  } catch (error) {
    await offerFailureActions(errorText(error), logger);
  }
}
