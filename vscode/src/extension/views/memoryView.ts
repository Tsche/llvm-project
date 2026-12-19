import { sourceDigest } from "../../platform/digest.js";
import * as vscode from 'vscode';
import { configureWebview } from './webview.js';
import { normalizeMemory } from '../../core/memoryModel.js';
import { debuggerClient } from '../debug/client.js';
import { memoryCommand } from '../../protocol/webview.js';
import type { ClientSession, Logger } from '../debug/types.js';
import type { InspectionCapabilities, StopInfo, MemoryModel } from '../../protocol/types.js';

type PausedState = { phase: 'paused'; session: ClientSession; stop: StopInfo & { clangConstexprStopId: string };
  model: MemoryModel | undefined; error: string | undefined };
type MemoryState = { phase: 'running'; session: ClientSession } | PausedState | { phase: 'ended' };

export class ConstexprMemoryView implements vscode.WebviewViewProvider {
  readonly states = new Map<string, MemoryState>();
  private readonly caps = new Map<string, InspectionCapabilities>();
  private active: string | undefined;
  private view: vscode.WebviewView | undefined;
  private includeBytes = false;
  private readonly disposables: vscode.Disposable[];

  constructor(private readonly extensionUri: vscode.Uri, private readonly logger: Pick<Logger, 'error'>) {
    this.disposables = [vscode.debug.onDidChangeActiveDebugSession((session) => {
      this.active = session?.type === 'clang-constexpr' && this.states.has(session.id) ? session.id : undefined;
      this.update();
    })];
  }
  dispose(): void {
    this.states.clear(); this.caps.clear();
    for (const disposable of this.disposables) disposable.dispose();
  }
  capabilities(session: ClientSession, body: InspectionCapabilities): void { this.caps.set(session.id, body); }
  resolveWebviewView(view: vscode.WebviewView): void {
    this.view = view;
    configureWebview(view.webview, this.extensionUri, 'memory');
    this.disposables.push(view.webview.onDidReceiveMessage((message: unknown) => void this.message(message)));
    this.disposables.push(view.onDidDispose(() => { if (this.view === view) this.view = undefined; }));
  }
  async message(raw: unknown): Promise<void> {
    const message = memoryCommand(raw);
    if (!message) return;
    const state = this.active ? this.states.get(this.active) : undefined;
    if (message.command === 'ready') { this.update(); return; }
    if (message.command === 'bytes') {
      this.includeBytes = message.enabled;
      if (state?.phase === 'paused') await this.refresh(state.session, state.stop);
      return;
    }
    if (state?.phase !== 'paused' || message.stopId !== state.model?.stopId) return;
    const item = state.model.objects.find((item) => item.id === message.id);
    if (!item) return;
    if (message.command === 'reveal') {
      const at = item.source;
      if (!at) return;
      const document = await vscode.workspace.openTextDocument(vscode.Uri.file(at.source.path));
      if (this.states.get(state.session.id) !== state) return;
      const editor = await vscode.window.showTextDocument(document);
      if (this.states.get(state.session.id) !== state || this.active !== state.session.id) return;
      if (document.isDirty || (at.digest !== undefined && at.digest !== sourceDigest(document.getText())))
        void vscode.window.showInformationMessage("This source changed since the paused program was compiled. Its recorded location may have moved.");
      const position = document.validatePosition(new vscode.Position(at.line - 1, at.column - 1));
      editor.selection = new vscode.Selection(position, position);
      editor.revealRange(new vscode.Range(position, position));
      return;
    }
    if (item.kind !== 'operand' || !item.writable || item.index === undefined) return;
    const { session } = state, stopId = state.model.stopId;
    const value = await vscode.window.showInputBox({ title: `Set operand ${item.name}`, value: item.value,
      prompt: 'Enter a constant expression. Editing disables backward re-execution for this session.' });
    if (value === undefined || this.states.get(session.id) !== state || this.active !== session.id) return;
    try {
      await debuggerClient(session).setStackValue(stopId, item.index, value);
      if (this.states.get(session.id) === state) await this.refresh(session, state.stop);
    } catch (error) {
      if (this.states.get(session.id) === state) void vscode.window.showErrorMessage(`Could not edit operand: ${String(error)}`);
    }
  }
  reset(session: ClientSession): void {
    this.states.set(session.id, { phase: 'running', session });
    const focused = vscode.debug.activeDebugSession;
    if (!focused || focused.id === session.id) this.active = session.id;
    while (this.states.size > 10) {
      const first = this.states.keys().next();
      if (first.done) break;
      this.states.delete(first.value); this.caps.delete(first.value);
    }
    this.update();
  }
  ended(session: ClientSession): void {
    if (!this.states.has(session.id)) return;
    this.states.set(session.id, { phase: 'ended' });
    this.caps.delete(session.id); this.update();
  }
  continued(session: ClientSession): void {
    if (!this.states.has(session.id)) return;
    this.states.set(session.id, { phase: 'running', session });
    this.update();
  }
  async invalidated(session: ClientSession, runId: string): Promise<void> {
    const state = this.states.get(session.id);
    if (state?.phase === 'paused' && state.stop.clangConstexprRunId === runId) await this.refresh(session, state.stop);
  }
  async refresh(session: ClientSession, stop: StopInfo): Promise<void> {
    if (!this.states.has(session.id) || !stop.clangConstexprStopId) return;
    const previous = this.states.get(session.id);
    const state: PausedState = { phase: 'paused', session, stop: { ...stop, clangConstexprStopId: stop.clangConstexprStopId },
      model: undefined, error: undefined };
    this.states.set(session.id, state);
    // A stop from a background session must not replace the focused session's view.
    const focused = vscode.debug.activeDebugSession;
    if (!focused || focused.id === session.id) this.active = session.id;
    this.update();
    if (this.caps.get(session.id)?.memoryVersion !== 1 ||
        (this.caps.get(session.id)?.version !== undefined && this.caps.get(session.id)?.version !== 1)) {
      state.error = 'This adapter does not support typed memory snapshots. Use an adapter with inspection protocol v1.';
      this.update(); return;
    }
    try {
      const body = await debuggerClient(session).memory(state.stop.clangConstexprStopId, this.includeBytes);
      if (this.states.get(session.id) !== state) return;
      if (stop.clangConstexprRunId && body.runId !== stop.clangConstexprRunId) throw new Error('Memory response belongs to another run');
      state.model = normalizeMemory(body, previous?.phase === 'paused' ? previous.model : undefined);
      this.update();
    } catch (error) {
      if (this.states.get(session.id) !== state) return;
      state.error = String(error); this.update();
      this.logger.error(`Could not refresh constexpr memory: ${String(error)}`);
    }
  }
  update(): void {
    const state = this.active ? this.states.get(this.active) : undefined;
    void this.view?.webview.postMessage({ type: 'state', model: state?.phase === 'paused' ? state.model : undefined,
      stopped: state?.phase === 'paused', ended: state?.phase === 'ended', includeBytes: this.includeBytes,
      error: state?.phase === 'paused' ? state.error : undefined });
  }
}
