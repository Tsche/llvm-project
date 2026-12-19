import * as vscode from 'vscode';
import { ExecutionHistory, opcodeKey } from '../../core/executionHistory.js';
import { object, sourceRange } from '../../protocol/inspection.js';
import { opcode as parseOpcode, opcodeResult } from '../../protocol/responses.js';
import { disassemblyCommand } from '../../protocol/webview.js';
import type { Opcode, Granularity, DisplayStyle, StopInfo } from '../../protocol/types.js';
import { sourceDigest } from '../../platform/digest.js';
import { resolvedSourcePath } from '../../platform/paths.js';
import type { ClientSession, Logger } from '../debug/types.js';
import { debuggerClient } from '../debug/client.js';
import { configureWebview } from './webview.js';

interface SessionHistory {
  session: ClientSession;
  history: ExecutionHistory;
  runId: string | undefined;
  current: Opcode | undefined;
  granularity: Granularity;
  phase: 'running' | 'paused' | 'ended';
}

export class ConstexprDisassemblyView implements vscode.WebviewViewProvider {
  private readonly sessions = new Map<string, SessionHistory>();
  private active: string | undefined;
  private displayStyle: DisplayStyle = 'logical';
  private readonly sourceDecoration: vscode.TextEditorDecorationType;
  private view: vscode.WebviewView | undefined;
  private readonly disposables: vscode.Disposable[] = [];

  constructor(private readonly extensionUri: vscode.Uri, private readonly logger: Pick<Logger, 'error'>) {
    this.sourceDecoration = vscode.window.createTextEditorDecorationType({
      backgroundColor: new vscode.ThemeColor('editor.wordHighlightBackground'), border: '1px solid',
      borderColor: new vscode.ThemeColor('editor.wordHighlightBorder'),
    });
    const focus = vscode.debug?.onDidChangeActiveDebugSession?.((session) => {
      if (session?.type === 'clang-constexpr' && this.sessions.has(session.id)) this.active = session.id;
      else if (session || this.current()?.phase === 'paused') this.active = undefined;
      this.clearSourceHighlight(); this.update();
    });
    if (focus) this.disposables.push(focus);
  }
  dispose(): void {
    this.sessions.clear(); this.clearSourceHighlight(); this.sourceDecoration.dispose();
    for (const disposable of this.disposables) disposable.dispose();
  }
  resolveWebviewView(view: vscode.WebviewView): void {
    this.view = view;
    configureWebview(view.webview, this.extensionUri, 'disassembly');
    this.disposables.push(view.webview.onDidReceiveMessage((raw: unknown) => {
      const message = disassemblyCommand(raw);
      if (!message) return;
      switch (message.command) {
        case 'ready': this.update(); break;
        case 'setGranularity': void this.setGranularity(message.granularity); break;
        case 'setDisplay': this.displayStyle = message.display; this.update(); break;
        case 'hoverOpcode': this.highlightSource(message.opcode); break;
        case 'clearOpcodeHover': this.clearSourceHighlight(); break;
      }
    }));
    this.disposables.push(view.onDidDispose(() => { if (this.view === view) this.view = undefined; }));
  }
  private current(): SessionHistory | undefined { return this.active ? this.sessions.get(this.active) : undefined; }
  reset(session: ClientSession, runId?: string): void {
    this.sessions.set(session.id, { session, history: new ExecutionHistory(), runId, current: undefined, phase: 'running',
      granularity: session.configuration.stepGranularity === 'opcode' ? 'opcode' : 'expression' });
    const focused = vscode.debug?.activeDebugSession;
    if (!focused || focused.id === session.id) this.active = session.id;
    while (this.sessions.size > 10) {
      const first = this.sessions.keys().next();
      if (first.done) break;
      this.sessions.delete(first.value);
    }
    this.clearSourceHighlight(); this.update();
  }
  ended(session: ClientSession): void {
    const state = this.sessions.get(session.id);
    if (!state) return;
    state.phase = 'ended'; state.current = undefined;
    this.clearSourceHighlight(); this.update();
  }
  append(session: ClientSession, body: unknown): void {
    const state = this.sessions.get(session.id);
    if (!state || !object(body) || !Array.isArray(body.opcodes) || (body.version !== undefined && body.version !== 1)) return;
    if (typeof body.runId === 'string') {
      if (state.runId && state.runId !== body.runId) return;
      state.runId = body.runId;
    }
    state.granularity = body.granularity === 'opcode' ? 'opcode' : 'expression';
    const opcodes = body.opcodes.flatMap((raw: unknown) => { const row = parseOpcode(raw); return row ? [row] : []; });
    const results = Array.isArray(body.results) ? body.results.flatMap((raw: unknown) => {
      const result = opcodeResult(raw); return result ? [result] : [];
    }) : [];
    const delta = state.history.append(opcodes, results);
    if (this.current() !== state) return;
    void this.view?.webview.postMessage({ type: 'append', paused: state.phase === 'paused', cursorKey: this.cursorKey(state),
      context: this.context(state), removeKeys: this.displayStyle === 'bytecode' ? delta.removeKeys : [], removeGroups: delta.removeGroups,
      opcodes: this.displayStyle === 'logical' ? delta.sourceRows : delta.opcodes,
      results: this.displayStyle === 'logical' ? [] : delta.results,
      granularity: state.granularity, displayStyle: this.displayStyle });
  }
  private context(state: SessionHistory | undefined): string {
    return state ? `Recorded executions · ${state.runId ?? state.session.id} · ${state.phase}` : 'Select a constexpr debug session to inspect its recorded executions.';
  }
  private cursorKey(state: SessionHistory | undefined): string | undefined {
    if (state?.phase !== 'paused' || !state.current) return undefined;
    return this.displayStyle === 'logical' ? `${state.current.evaluation}:${state.current.group?.id ?? -1}` : opcodeKey(state.current);
  }
  clearSourceHighlight(): void {
    for (const editor of vscode.window.visibleTextEditors) editor.setDecorations(this.sourceDecoration, []);
  }
  highlightSource(value: unknown): void {
    this.clearSourceHighlight();
    const opcode = sourceRange(value);
    if (!opcode?.digest) return;
    const editor = vscode.window.visibleTextEditors.find((candidate) =>
      resolvedSourcePath(candidate.document.uri.fsPath) === resolvedSourcePath(opcode.source.path));
    if (!editor || editor.document.isDirty || opcode.endLine > editor.document.lineCount || opcode.digest !== sourceDigest(editor.document.getText())) return;
    editor.setDecorations(this.sourceDecoration, [new vscode.Range(opcode.line - 1, opcode.column - 1, opcode.endLine - 1, opcode.endColumn - 1)]);
  }
  stopped(session: ClientSession, stop: StopInfo): void {
    const state = this.sessions.get(session.id);
    if (!state) return;
    state.phase = 'paused';
    const latest = state.history.latest(), at = stop.clangConstexprLocation;
    // Atomic roots without a matching dispatched instruction have no cursor.
    state.current = latest && at && latest.source?.path === at.source.path && latest.line === at.line && latest.column === at.column &&
      latest.endLine === at.endLine && latest.endColumn === at.endColumn ? latest : undefined;
    if (this.current() === state) void this.view?.webview.postMessage({ type: 'status', paused: true,
      cursorKey: this.cursorKey(state), context: this.context(state) });
  }
  continued(session: ClientSession): void {
    const state = this.sessions.get(session.id);
    if (!state || state.phase === 'ended') return;
    state.phase = 'running'; state.current = undefined;
    if (this.current() === state) {
      this.clearSourceHighlight();
      void this.view?.webview.postMessage({ type: 'status', paused: false, cursorKey: undefined, context: this.context(state) });
    }
  }
  async setGranularity(granularity: Granularity): Promise<void> {
    const state = this.current();
    if (!state || state.phase === 'ended') return;
    try {
      await debuggerClient(state.session).setStepGranularity(granularity);
      if (this.sessions.get(state.session.id) === state) { state.granularity = granularity; this.update(); }
    } catch (error) {
      if (this.current() !== state) return;
      this.logger.error(`Could not change stepping mode: ${String(error)}`);
      void vscode.window.showErrorMessage('Stepping mode can be changed while the constexpr debugger is stopped.');
    }
  }
  toggle(): Promise<void> { return this.setGranularity(this.current()?.granularity === 'opcode' ? 'expression' : 'opcode'); }
  update(): void {
    const state = this.current();
    void this.view?.webview.postMessage({ type: 'state', paused: state?.phase === 'paused', cursorKey: this.cursorKey(state),
      context: this.context(state), opcodes: this.displayedRows(), granularity: state?.granularity ?? 'expression', displayStyle: this.displayStyle });
  }
  displayedRows(): readonly Opcode[] { return this.current()?.history.rows(this.displayStyle) ?? []; }
}
