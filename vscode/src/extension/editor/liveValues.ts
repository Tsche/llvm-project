import * as vscode from 'vscode';
import { LiveValueFrames, inlineValueText } from '../../core/liveValueFrames.js';
import { sourceIdentifiers } from '../../core/sourceIdentifiers.js';
import { sourceDigest } from '../../platform/digest.js';
import { normalizedSourcePath } from '../../platform/paths.js';
import type { StopInfo } from '../../protocol/types.js';
import { selectedFrame } from '../debug/types.js';
import type { ClientSession, Logger } from '../debug/types.js';
import { debuggerClient } from '../debug/client.js';

// Live values use ordinary DAP scopes for the selected frame. Nothing is archived.
export class LiveValues {
  private readonly frames = new LiveValueFrames(normalizedSourcePath);
  private readonly digests = new WeakMap<vscode.TextDocument, { version: number; digest: string }>();
  private readonly identifiers = new WeakMap<vscode.TextDocument, { version: number; lines: ReadonlyMap<number, ReadonlySet<string>> }>();
  private readonly changed = new vscode.EventEmitter<void>();
  private readonly disposables: vscode.Disposable[];

  constructor(private readonly logger: Pick<Logger, 'error'>) {
    this.disposables = [this.changed, vscode.languages.registerInlineValuesProvider([
      { language: 'cpp', scheme: 'file' }, { language: 'c', scheme: 'file' },
    ], { onDidChangeInlineValues: this.changed.event,
      provideInlineValues: (...args) => this.provide(...args) })];
    const listeners = [vscode.debug.onDidChangeActiveDebugSession?.(() => this.changed.fire()),
      vscode.workspace?.onDidChangeTextDocument?.(() => this.changed.fire()),
      vscode.workspace?.onDidSaveTextDocument?.(() => this.changed.fire())];
    for (const listener of listeners) if (listener) this.disposables.push(listener);
  }

  dispose(): void { this.frames.clear(); for (const disposable of this.disposables) disposable.dispose(); }

  started(session: ClientSession, runId?: string): void {
    const sources = (vscode.workspace?.textDocuments ?? []).filter((document) => document.uri.scheme === 'file' && !document.isClosed)
      .map((document) => ({ file: document.uri.fsPath, digest: this.digest(document), dirty: document.isDirty }));
    this.frames.started(session.id, sources, runId);
    this.changed.fire();
  }

  stopped(session: ClientSession, body: StopInfo): void { this.frames.stopped(session.id, body); this.changed.fire(); }
  continued(session: ClientSession): void { this.frames.continued(session.id); this.changed.fire(); }
  invalidated(session: ClientSession, runId: string): void {
    if (this.frames.invalidated(session.id, runId)) this.changed.fire();
  }
  ended(session: ClientSession): void { this.frames.ended(session.id); this.changed.fire(); }

  private digest(document: vscode.TextDocument): string {
    let cached = this.digests.get(document);
    if (!cached || cached.version !== document.version) {
      cached = { version: document.version, digest: sourceDigest(document.getText()) };
      this.digests.set(document, cached);
    }
    return cached.digest;
  }

  async provide(document: vscode.TextDocument, viewPort: vscode.Range, context: vscode.InlineValueContext, token: vscode.CancellationToken): Promise<vscode.InlineValueText[]> {
    const session = vscode.debug.activeDebugSession;
    const stop = session && this.frames.current(session.id);
    if (!session || !stop || document.uri.scheme !== 'file' || document.isDirty || document.isClosed || token.isCancellationRequested ||
        !this.frames.matchesSource(session.id, document.uri.fsPath, this.digest(document))) return [];
    const version = document.version;
    try {
      const variables = await stop.frame(context.frameId, () => debuggerClient(session).frameVariables(context.frameId));
      if (this.frames.current(session.id) !== stop || vscode.debug.activeDebugSession !== session || token.isCancellationRequested ||
          document.isDirty || document.isClosed || document.version !== version ||
          !this.frames.matchesSource(session.id, document.uri.fsPath, this.digest(document))) return [];
      const selected = selectedFrame(vscode.debug, session.id);
      if (selected !== undefined && selected !== context.frameId) return [];
      let identifiers = this.identifiers.get(document);
      if (!identifiers || identifiers.version !== version) {
        identifiers = { version, lines: sourceIdentifiers(document.getText()) };
        this.identifiers.set(document, identifiers);
      }
      // Focus on the statement in this frame, with source provenance for its own
      // file. A top-frame digest must never be applied to an unrelated caller.
      const start = Math.max(viewPort.start.line, context.stoppedLocation.start.line);
      const end = Math.min(document.lineCount - 1, viewPort.end.line, context.stoppedLocation.end.line);
      const values: vscode.InlineValueText[] = [];
      for (let line = start; line <= end; ++line) {
        const source = document.lineAt(line);
        const text = inlineValueText(variables, identifiers.lines.get(line) ?? new Set<string>());
        if (text) values.push(new vscode.InlineValueText(source.range, text));
      }
      return values;
    } catch (error) {
      if (this.frames.current(session.id) === stop) this.logger.error(`Could not read live inline values: ${String(error)}`);
      return [];
    }
  }
}
