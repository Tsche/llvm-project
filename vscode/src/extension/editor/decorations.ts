import { sourceDigest } from "../../platform/digest.js";
import type { SourceRange } from "../../protocol/types.js";

import * as vscode from "vscode";
import { normalizedSourcePath } from "../../platform/paths.js";

function applyEvaluationRootDecorations(editors: readonly vscode.TextEditor[], roots: ReadonlyMap<string, SourceRange>, decorationType: vscode.TextEditorDecorationType, activeSession: string | undefined) {
  for (const editor of editors) {
    const sourcePath = normalizedSourcePath(editor.document.uri.fsPath);
    const decorations = [];
    for (const [id, root] of roots) {
      if (id !== activeSession || root.digest === undefined) continue;
      if (editor.document.isDirty || root.endLine > editor.document.lineCount ||
          (root.digest !== undefined && root.digest !== sourceDigest(editor.document.getText()))) continue;
      if (normalizedSourcePath(root?.source?.path ?? "") !== sourcePath ||
          !Number.isInteger(root?.line) || !Number.isInteger(root?.column) ||
          !Number.isInteger(root?.endLine) ||
          !Number.isInteger(root?.endColumn)) continue;
      decorations.push(new vscode.Range(
        root.line - 1, root.column - 1,
        root.endLine - 1, root.endColumn - 1,
      ));
    }
    editor.setDecorations(decorationType, decorations);
  }
}

export { applyEvaluationRootDecorations };
