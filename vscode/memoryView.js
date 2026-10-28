"use strict";

const crypto = require("node:crypto");
const fs = require("node:fs");
const path = require("node:path");
const vscode = require("vscode");

class ConstexprMemoryView {
  constructor(extensionUri, logger) {
    this.extensionUri = extensionUri;
    this.logger = logger;
    this.rows = [];
    this.generation = 0;
  }

  resolveWebviewView(view) {
    this.view = view;
    const media = vscode.Uri.joinPath(this.extensionUri, "media");
    view.webview.options = { enableScripts: true, localResourceRoots: [media] };
    view.webview.html = this.html(view.webview, media);
    view.webview.onDidReceiveMessage(async (message) => {
      if (message?.command === "ready") this.update();
      else if (message?.command === "editStack" &&
          Number.isInteger(message.index) && this.session) {
        const value = await vscode.window.showInputBox({
          title: `Set constexpr operand stack #${message.index}`,
          value: typeof message.value === "string" ? message.value : "",
          prompt: "Enter a constant expression for the new typed stack value.",
        });
        if (value === undefined) return;
        try {
          await this.session.customRequest("clangConstexpr/setStackValue", {
            index: message.index, value,
          });
          await this.refresh(this.session);
        } catch (error) {
          void vscode.window.showErrorMessage(`Could not mutate stack value: ${String(error)}`);
        }
      }
    });
  }

  reset(session) {
    this.session = session;
    this.rows = [];
    ++this.generation;
    this.update();
  }

  ended(session) {
    if (this.session?.id !== session?.id) return;
    this.session = undefined;
    this.rows = [];
    ++this.generation;
    this.update();
  }

  continued(session) {
    if (this.session?.id !== session?.id) return;
    this.rows = [];
    ++this.generation;
    this.update();
  }

  async refresh(session) {
    if (this.session?.id !== session?.id) return;
    const generation = ++this.generation;
    try {
      const memory = await session.customRequest("clangConstexpr/memory");
      const decode = (data) => [...Buffer.from(data || "", "base64")];
      const rows = (memory?.locals || []).map((item) => ({
        kind: item.kind,
        item: `${item.frame}: ${item.name}`,
        value: item.value,
        address: item.address,
        bytes: decode(item.data),
        writable: false,
      }));
      rows.push(...(memory?.stack || []).map((item) => ({
        kind: "stack",
        item: `#${item.index} ${item.type}`,
        value: item.value,
        address: item.address,
        bytes: decode(item.data),
        writable: item.writable === true,
        index: item.index,
      })));
      rows.push(...(memory?.heap || []).map((item) => ({
        kind: item.alive === false ? "freed" : "heap",
        item: `${item.form} (${item.size} bytes)`,
        value: item.source?.path && item.line
          ? `${item.source.path}:${item.line}` : "",
        address: item.address,
        bytes: decode(item.data),
        writable: false,
      })));
      for (const row of rows) {
        row.ascii = row.bytes.map((byte) => byte >= 32 && byte < 127
          ? String.fromCharCode(byte) : ".").join("");
        row.bytes = row.bytes.map((byte) => byte.toString(16).padStart(2, "0"));
      }
      if (this.session?.id !== session.id || this.generation !== generation) return;
      this.rows = rows;
      this.update();
    } catch (error) {
      this.logger.error(`Could not refresh constexpr memory: ${String(error)}`);
    }
  }

  update() {
    void this.view?.webview.postMessage({ type: "state", rows: this.rows });
  }

  html(webview, media) {
    const nonce = crypto.randomBytes(16).toString("hex");
    const style = webview.asWebviewUri(vscode.Uri.joinPath(media, "memory.css"));
    const script = webview.asWebviewUri(vscode.Uri.joinPath(media, "memory.js"));
    return fs.readFileSync(path.join(media.fsPath, "memory.html"), "utf8")
      .replaceAll("{{CSP_SOURCE}}", webview.cspSource)
      .replaceAll("{{NONCE}}", nonce)
      .replaceAll("{{STYLE_URI}}", String(style))
      .replaceAll("{{SCRIPT_URI}}", String(script));
  }
}

module.exports = { ConstexprMemoryView };
