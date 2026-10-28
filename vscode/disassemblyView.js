"use strict";

const crypto = require("node:crypto");
const fs = require("node:fs");
const path = require("node:path");
const vscode = require("vscode");

function normalizedSourcePath(value) {
  const resolved = path.resolve(value);
  return process.platform === "win32" ? resolved.toLowerCase() : resolved;
}

class ConstexprDisassemblyView {
  constructor(extensionUri, logger) {
    this.extensionUri = extensionUri;
    this.logger = logger;
    this.opcodes = [];
    this.opcodeByKey = new Map();
    this.results = new Map();
    this.sourceRows = [];
    this.sourceRowByGroup = new Map();
    this.granularity = "expression";
    this.displayStyle = "logical";
    this.sourceDecoration = vscode.window.createTextEditorDecorationType({
      backgroundColor: new vscode.ThemeColor("editor.wordHighlightBackground"),
      border: "1px solid",
      borderColor: new vscode.ThemeColor("editor.wordHighlightBorder"),
    });
  }

  dispose() {
    this.clearSourceHighlight();
    this.sourceDecoration.dispose();
  }

  resolveWebviewView(view) {
    this.view = view;
    const media = vscode.Uri.joinPath(this.extensionUri, "media");
    view.webview.options = { enableScripts: true, localResourceRoots: [media] };
    view.webview.html = this.html(view.webview, media);
    view.webview.onDidReceiveMessage((message) => {
      if (message?.command === "ready") this.update();
      else if (message?.command === "setGranularity" &&
          ["expression", "opcode"].includes(message.granularity))
        void this.setGranularity(message.granularity);
      else if (message?.command === "setDisplay" &&
          ["logical", "bytecode"].includes(message.display)) {
        this.displayStyle = message.display;
        this.update();
      }
      else if (message?.command === "hoverOpcode") this.highlightSource(message.opcode);
      else if (message?.command === "clearOpcodeHover") this.clearSourceHighlight();
    });
  }

  reset(session) {
    this.session = session;
    this.opcodes = [];
    this.opcodeByKey.clear();
    this.results.clear();
    this.sourceRows = [];
    this.sourceRowByGroup.clear();
    this.clearSourceHighlight();
    this.granularity = session?.configuration?.stepGranularity === "opcode"
      ? "opcode" : "expression";
    this.update();
  }

  ended(session) {
    if (this.session?.id === session?.id) this.session = undefined;
  }

  append(session, body) {
    if (this.session?.id !== session?.id || !Array.isArray(body?.opcodes)) return;
    this.granularity = body.granularity === "opcode" ? "opcode" : "expression";
    const accepted = [];
    for (const opcode of body.opcodes) {
      if (!Number.isInteger(opcode?.evaluation) || !Number.isInteger(opcode?.step) ||
          typeof opcode?.text !== "string") continue;
      opcode.result = this.results.get(this.opcodeKey(opcode));
      this.opcodes.push(opcode);
      this.opcodeByKey.set(this.opcodeKey(opcode), opcode);
      accepted.push(opcode);
    }
    const results = Array.isArray(body.results) ? body.results.filter((result) =>
      Number.isInteger(result?.evaluation) && Number.isInteger(result?.step) &&
      typeof result?.value === "string") : [];
    for (const result of results) {
      const key = this.opcodeKey(result);
      this.results.set(key, result.value);
      const opcode = this.opcodeByKey.get(key);
      if (opcode) opcode.result = result.value;
    }
    const acceptedKeys = new Set(accepted.map((opcode) => this.opcodeKey(opcode)));
    const lateResults = results.filter((result) => !acceptedKeys.has(this.opcodeKey(result)));
    const changedSourceRows = this.mergeSourceRows(accepted, results);
    void this.view?.webview.postMessage({
      type: "append",
      opcodes: this.displayStyle === "logical" ? changedSourceRows : accepted,
      results: this.displayStyle === "logical" ? [] : lateResults,
      granularity: this.granularity, displayStyle: this.displayStyle,
    });
  }

  mergeSourceRows(opcodes, results) {
    const changed = new Map();
    for (const opcode of opcodes) {
      const groupKey = `${opcode.evaluation}:${opcode.group?.id ?? -1}`;
      let row = this.sourceRowByGroup.get(groupKey);
      if (!row) {
        row = {
          ...opcode,
          groupKey,
          sourceRow: true,
          opcode: opcode.group?.kind || "source",
          text: opcode.group?.label || "<unmapped source>",
          bytes: "",
          endStep: opcode.step,
        };
        this.sourceRows.push(row);
        this.sourceRowByGroup.set(groupKey, row);
      } else {
        row.endStep = opcode.step;
        if (opcode.result !== undefined) row.result = opcode.result;
      }
      changed.set(groupKey, row);
    }
    for (const result of results) {
      const opcode = this.opcodeByKey.get(this.opcodeKey(result));
      if (!opcode) continue;
      const groupKey = `${opcode.evaluation}:${opcode.group?.id ?? -1}`;
      const row = this.sourceRowByGroup.get(groupKey);
      if (!row) continue;
      row.result = result.value;
      changed.set(groupKey, row);
    }
    return [...changed.values()];
  }

  opcodeKey(opcode) { return `${opcode.evaluation}:${opcode.step}`; }

  clearSourceHighlight() {
    for (const editor of vscode.window.visibleTextEditors)
      editor.setDecorations(this.sourceDecoration, []);
  }

  highlightSource(opcode) {
    this.clearSourceHighlight();
    const sourcePath = opcode?.source?.path;
    if (typeof sourcePath !== "string" || !Number.isInteger(opcode?.line) ||
        !Number.isInteger(opcode?.column) || !Number.isInteger(opcode?.endLine) ||
        !Number.isInteger(opcode?.endColumn)) return;
    const editor = vscode.window.visibleTextEditors.find(
      (candidate) => normalizedSourcePath(candidate.document.uri.fsPath) ===
        normalizedSourcePath(sourcePath),
    );
    if (!editor) return;
    editor.setDecorations(this.sourceDecoration, [new vscode.Range(
      opcode.line - 1, opcode.column - 1, opcode.endLine - 1, opcode.endColumn - 1,
    )]);
  }

  async setGranularity(granularity) {
    this.granularity = granularity;
    this.update();
    const active = vscode.debug.activeDebugSession;
    const session = active?.type === "clang-constexpr" ? active : this.session;
    if (!session || session.type !== "clang-constexpr") return;
    try {
      await session.customRequest("clangConstexpr/setStepGranularity", { granularity });
    } catch (error) {
      this.logger.error(`Could not change stepping mode: ${String(error)}`);
      void vscode.window.showErrorMessage(
        "Stepping mode can be changed while the constexpr debugger is stopped.",
      );
    }
  }

  toggle() {
    return this.setGranularity(this.granularity === "opcode" ? "expression" : "opcode");
  }

  update() {
    void this.view?.webview.postMessage({
      type: "state", opcodes: this.displayedRows(),
      granularity: this.granularity, displayStyle: this.displayStyle,
    });
  }

  displayedRows() {
    if (this.displayStyle === "bytecode") return this.opcodes;
    return this.sourceRows;
  }

  html(webview, media) {
    const nonce = crypto.randomBytes(16).toString("hex");
    const style = webview.asWebviewUri(vscode.Uri.joinPath(media, "disassembly.css"));
    const script = webview.asWebviewUri(vscode.Uri.joinPath(media, "disassembly.js"));
    return fs.readFileSync(path.join(media.fsPath, "disassembly.html"), "utf8")
      .replaceAll("{{CSP_SOURCE}}", webview.cspSource)
      .replaceAll("{{NONCE}}", nonce)
      .replaceAll("{{STYLE_URI}}", String(style))
      .replaceAll("{{SCRIPT_URI}}", String(script));
  }
}

module.exports = { ConstexprDisassemblyView };
