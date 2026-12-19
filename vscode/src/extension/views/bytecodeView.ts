import { selectedFrame } from "../debug/types.js";
import type { ClientSession } from "../debug/types.js";
import type { StopInfo } from "../../protocol/types.js";

import * as vscode from "vscode";
import { debuggerClient } from "../debug/client.js";

// Immutable compiled-code documents. They never contain execution stacks or VM values.
class FunctionBytecodeView {
  private readonly stops = new Map<string, { session: ClientSession; stop: StopInfo }>();
  private readonly documents = new Map<string, string>();
  private readonly disposables: vscode.Disposable[];
  constructor() {
    this.disposables = [vscode.workspace.registerTextDocumentContentProvider("constexpr-bytecode", this),
      vscode.commands.registerCommand("clang-constexpr.showFunctionBytecode", () => this.show())];
  }
  dispose() { this.stops.clear(); this.documents.clear(); for (const disposable of this.disposables) disposable.dispose(); }
  stopped(session: ClientSession, stop: StopInfo) { this.stops.set(session.id, { session, stop }); }
  continued(session: ClientSession) { this.stops.delete(session.id); }
  provideTextDocumentContent(uri: vscode.Uri) { return this.documents.get(uri.toString()) ?? "// This compiled listing is no longer cached."; }

  async show() {
    const active = vscode.debug.activeDebugSession;
    const entry = active && this.stops.get(active.id);
    if (!active || !entry?.stop?.clangConstexprStopId) {
      void vscode.window.showInformationMessage("Pause inside the function to inspect its compiled bytecode.");
      return;
    }
    try {
      const { session, stop } = entry;
      const selected = selectedFrame(vscode.debug, session.id);
      const frameId = selected ?? await debuggerClient(session).topFrame(stop.threadId);
      if (frameId === undefined || this.stops.get(session.id) !== entry) return;
      const body = await debuggerClient(session).bytecode(entry.stop.clangConstexprStopId, frameId);
      if (this.stops.get(session.id) !== entry || vscode.debug.activeDebugSession?.id !== session.id || selectedFrame(vscode.debug, session.id) !== selected) return;
      if (!body.instructions.length) {
        void vscode.window.showInformationMessage("This frame has no bytecode body. Step into a compiled constexpr function to inspect its instructions.");
        return;
      }
      const lines = [`// Compiled function: ${body.function}`, `// Translation unit: ${session.configuration.program}`,
        `// Compiler run: ${stop.clangConstexprRunId ?? "unreported by adapter"}`, "// Includes unexecuted branches. This document contains compiled code, not live execution state.", ""];
      for (const instruction of body.instructions) {
        const at = instruction.location;
        if (at?.source?.path) lines.push(`// ${at.source.path}:${at.line}:${at.column}`);
        lines.push(`${instruction.offset.toString(16).padStart(8, "0")}  ${instruction.text}`);
      }
      if (body.truncated) lines.push("", "// Instruction limit reached; listing is partial.");
      const uri = vscode.Uri.from({ scheme: "constexpr-bytecode", path: `/${body.function.replace(/[^a-zA-Z0-9_.-]/g, "_")}.bytecode`,
        query: `${session.id}:${stop.clangConstexprRunId ?? "unreported"}:${stop.clangConstexprStopId}:${frameId}` });
      this.documents.set(uri.toString(), lines.join("\n"));
      while (this.documents.size > 32) {
        const first = this.documents.keys().next();
        if (first.done) break;
        this.documents.delete(first.value);
      }
      const document = await vscode.workspace.openTextDocument(uri);
      await vscode.window.showTextDocument(document, { viewColumn: vscode.ViewColumn.Beside, preserveFocus: true });
    } catch (error) {
      if (this.stops.get(active.id) !== entry || vscode.debug.activeDebugSession?.id !== active.id) return;
      void vscode.window.showErrorMessage(`Could not inspect compiled bytecode: ${String(error)}`);
    }
  }
}
export { FunctionBytecodeView };
