
import * as crypto from "node:crypto";
import * as fs from "node:fs";
import * as path from "node:path";
import * as vscode from "vscode";

function configureWebview(webview: vscode.Webview, extensionUri: vscode.Uri, name: "memory" | "disassembly" | "evaluations") {
  const resources = vscode.Uri.joinPath(extensionUri, "webview", name);
  const nonce = crypto.randomBytes(16).toString("hex");
  webview.options = { enableScripts: true, localResourceRoots: [resources, vscode.Uri.joinPath(extensionUri, "dist")] };
  webview.html = fs.readFileSync(path.join(resources.fsPath, "index.html"), "utf8")
    .replaceAll("{{CSP_SOURCE}}", webview.cspSource)
    .replaceAll("{{NONCE}}", nonce)
    .replaceAll("{{STYLE_URI}}", String(webview.asWebviewUri(vscode.Uri.joinPath(resources, "styles.css"))))
    .replaceAll("{{SCRIPT_URI}}", String(webview.asWebviewUri(vscode.Uri.joinPath(extensionUri, "dist", "browser", "webview", name, "main.js"))));
}

export { configureWebview };
