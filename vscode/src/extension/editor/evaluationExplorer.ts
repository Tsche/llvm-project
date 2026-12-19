import * as crypto from 'node:crypto';
import * as fs from 'node:fs/promises';
import * as vscode from 'vscode';
import { sourceDigest as hash } from '../../platform/digest.js';
import { normalizedSourcePath as keyPath } from '../../platform/paths.js';
import { EvaluationStore } from '../../core/evaluationStore.js';
import type { EvaluationEntry } from '../../core/evaluationStore.js';
import { EvaluationGraph, observationLocation } from '../../core/evaluationGraph.js';
import { displayText, evaluationRequirement, replaySources } from '../../core/observationInsight.js';
import { VERSION, EVENTS, object, integer, contains, sourceRange } from '../../protocol/inspection.js';
import { evaluationGraphCommand } from '../../protocol/evaluationGraph.js';
import { opcode as parseOpcode } from '../../protocol/responses.js';
import { sameRange } from '../../core/evaluationTrace.js';
import type { EvaluationGraphState } from '../../protocol/evaluationGraph.js';
import type { SourceLocation, StopInfo, Opcode } from '../../protocol/types.js';
import type { ClientSession, Logger } from '../debug/types.js';
import { configureWebview } from '../views/webview.js';

export class EvaluationExplorer implements vscode.WebviewViewProvider {
  private readonly store = new EvaluationStore({ fileKey: keyPath });
  private readonly graph = new EvaluationGraph(this.store, keyPath);
  private readonly hintsChanged = new vscode.EventEmitter<void>();
  private readonly archive: vscode.Uri | undefined;
  private writes: Promise<void> = Promise.resolve();
  private readonly digests = new WeakMap<vscode.TextDocument, { version: number; digest: string }>();
  private readonly pausedFiles = new Map<string, string>();
  private readonly previewEditors = new Set<vscode.TextEditor>();
  private readonly sessionRuns = new Map<string, string>();
  private readonly latestOpcodes = new Map<string, Opcode>();
  private readonly stops = new Map<string, StopInfo>();
  private saveTimer: ReturnType<typeof setTimeout> | undefined;
  private readonly decoration: vscode.TextEditorDecorationType;
  private readonly previewDecoration: vscode.TextEditorDecorationType;
  private readonly disposables: vscode.Disposable[];
  private view: vscode.WebviewView | undefined;
  private panel: vscode.WebviewPanel | undefined;
  private sourceColumn: vscode.ViewColumn | undefined;
  private timer: ReturnType<typeof setTimeout> | undefined;
  private revision = 0;
  private graphRevision = 0;
  private disposed = false;

  constructor(private readonly context: Pick<vscode.ExtensionContext, 'storageUri' | 'extensionUri'>,
    private readonly logger: Pick<Logger, 'error'>) {
    this.archive = context.storageUri && vscode.Uri.joinPath(context.storageUri, 'evaluations-v1.json');
    this.decoration = vscode.window.createTextEditorDecorationType({ borderWidth: '0 0 1px 0', borderStyle: 'dotted',
      borderColor: new vscode.ThemeColor('editorCodeLens.foreground'), rangeBehavior: vscode.DecorationRangeBehavior.ClosedClosed });
    this.previewDecoration = vscode.window.createTextEditorDecorationType({ isWholeLine: true,
      backgroundColor: new vscode.ThemeColor('editor.hoverHighlightBackground'), rangeBehavior: vscode.DecorationRangeBehavior.ClosedClosed });
    this.disposables = [this.hintsChanged, this.decoration, this.previewDecoration,
      vscode.window.registerWebviewViewProvider('clang-constexpr.evaluations', this),
      vscode.languages.registerHoverProvider([{ language: 'cpp', scheme: 'file' }, { language: 'c', scheme: 'file' }],
        { provideHover: (document, position) => this.hover(document, position) }),
      vscode.languages.registerInlayHintsProvider([{ language: 'cpp', scheme: 'file' }, { language: 'c', scheme: 'file' }],
        { onDidChangeInlayHints: this.hintsChanged.event, provideInlayHints: (document, range) => this.hints(document, range) }),
      vscode.commands.registerCommand('clang-constexpr.inspectEvaluations', (file: unknown, line: unknown, column: unknown, mode: unknown) => this.inspect(file, line, column, mode)),
      vscode.commands.registerCommand('clang-constexpr.openEvaluationGraph', () => this.openEditor()),
      vscode.commands.registerCommand('clang-constexpr.clearEvaluations', async () => {
        ++this.revision; this.store.clear(); this.graph.clear(); this.refresh(); await this.save();
      }),
      vscode.window.onDidChangeVisibleTextEditors(() => { this.preview(undefined); this.decorate(); }),
      vscode.workspace.onDidChangeTextDocument(() => { this.decorate(); this.publish(); }),
    ];
    const selection = vscode.window.onDidChangeTextEditorSelection?.((event) => this.follow(event.textEditor));
    if (selection) this.disposables.push(selection);
    void this.load();
  }

  resolveWebviewView(view: vscode.WebviewView): void {
    this.view = view;
    configureWebview(view.webview, this.context.extensionUri, 'evaluations');
    this.connect(view.webview);
    this.disposables.push(view.onDidDispose(() => { if (this.view === view) this.view = undefined; this.publish(); }),
      view.onDidChangeVisibility(() => this.publish()));
    this.publish();
  }
  private connect(webview: vscode.Webview): void {
    this.disposables.push(webview.onDidReceiveMessage((raw: unknown) => { void this.message(raw).catch((error: unknown) =>
      this.logger.error(`Could not inspect evaluation graph: ${String(error)}`)); }));
  }
  private async show(): Promise<void> {
    if (this.panel) { this.panel.reveal(vscode.ViewColumn.Beside, true); return; }
    if (this.view) this.view.show(true);
    else await vscode.commands.executeCommand('clang-constexpr.evaluations.focus');
  }
  openEditor(): void {
    if (!this.panel) {
      const panel = vscode.window.createWebviewPanel('clang-constexpr.evaluationGraph', 'Evaluation graph', { viewColumn: vscode.ViewColumn.Beside, preserveFocus: true }, {});
      let wasVisible = panel.visible;
      this.panel = panel; configureWebview(panel.webview, this.context.extensionUri, 'evaluations'); this.connect(panel.webview);
      this.disposables.push(panel, panel.onDidDispose(() => { if (this.panel === panel) this.panel = undefined; this.publish(); }),
        panel.onDidChangeViewState(() => { if (panel.visible !== wasVisible) { wasVisible = panel.visible; this.publish(); } }));
    } else this.panel.reveal(vscode.ViewColumn.Beside, true);
    this.publish();
  }
  snapshot(): EvaluationGraphState {
    const state = this.graph.snapshot(this.graphRevision), entry = this.graph.entry();
    const at = state.focus ? this.graph.target(state.focus)?.at : entry && observationLocation(entry.item);
    const document = at && vscode.workspace.textDocuments.find((candidate) => keyPath(candidate.uri.fsPath) === keyPath(at.source.path));
    if (document && at && (document.isDirty || this.digest(document) !== at.digest)) state.sourceStatus = 'Source changed since this recording; its positions may have moved.';
    return state;
  }
  private publish(): void {
    if (this.disposed) return;
    this.preview(undefined);
    ++this.graphRevision;
    const state = this.snapshot();
    void this.view?.webview.postMessage(state); void this.panel?.webview.postMessage(state);
  }
  async message(raw: unknown): Promise<void> {
    const message = evaluationGraphCommand(raw);
    if (!message || this.disposed) return;
    if (message.command === 'ready') { this.publish(); return; }
    if (message.command === 'openEditor') { this.openEditor(); return; }
    if (message.command === 'debug') { await vscode.commands.executeCommand('clang-constexpr.debugCurrentFile'); return; }
    if (message.revision !== this.graphRevision) return;
    if (message.command === 'preview') { this.preview(message.key); return; }
    switch (message.command) {
      case 'previous': this.graph.move(-1); break;
      case 'next': this.graph.move(1); break;
      case 'back': this.graph.back(); break;
      case 'root': this.graph.root(); break;
      case 'overview': this.graph.overview(); break;
      case 'follow': this.graph.followExecution(); break;
      case 'focus': { const entry = this.graph.entry(); if (entry) this.graph.open(entry, false); break; }
      case 'search': this.graph.search(message.query); break;
      default: {
        const target = this.graph.target(message.key);
        if (!target) return;
        if (message.command === 'select') {
          if (!target.context) this.graph.selectNode(message.key);
          await this.reveal(target.at);
        } else if (message.command === 'expand' || message.command === 'more') {
          this.graph.expand(message.key, message.command === 'more');
        } else if (message.command === 'reveal') await this.reveal(target.at);
        else if (message.command === 'replay') { if (!target.context) await this.replay(target.entry); }
        else if (message.command === 'copy' && !target.context && target.entry.item.value !== undefined) await vscode.env.clipboard.writeText(target.entry.item.value);
      }
    }
    this.publish();
  }
  private preview(key: string | undefined): void {
    const at = key === undefined ? undefined : this.graph.target(key)?.at;
    const visible = new Set(vscode.window.visibleTextEditors), editors = new Set([...visible, ...this.previewEditors]);
    this.previewEditors.clear();
    for (const editor of editors) {
      const document = editor.document;
      const matches = visible.has(editor) && at && document.uri.scheme === 'file' && !document.isDirty && !document.isClosed && at.line <= document.lineCount &&
        keyPath(document.uri.fsPath) === keyPath(at.source.path) && this.digest(document) === at.digest;
      editor.setDecorations(this.previewDecoration, matches ? [document.lineAt(at.line - 1).range] : []);
      if (matches) this.previewEditors.add(editor);
    }
  }
  refresh(): void {
    if (this.disposed) return;
    this.hintsChanged.fire(); this.decorate();
    if (!this.graph.entry()) {
      this.follow(vscode.window.activeTextEditor);
      if (!this.graph.entry()) {
        const run = [...this.store.runs.values()].reverse().find((candidate) => candidate.records.size > 0);
        const item = run && [...run.records.values()].find((candidate) => candidate.kind === 'evaluation' || candidate.kind === 'templateInstantiation');
        if (run && item) this.graph.open({ run, item }, false);
      }
    }
    this.publish();
  }
  private follow(editor: vscode.TextEditor | undefined): void {
    if (!editor || editor.document.uri.scheme !== 'file') return;
    this.sourceColumn = editor.viewColumn;
    const entries = this.entries(editor.document, editor.selection.active.line + 1, editor.selection.active.character + 1);
    if (entries.length) { this.graph.select(entries, true); this.publish(); }
  }
  async inspect(rawFile: unknown, rawLine?: unknown, rawColumn?: unknown, mode?: unknown): Promise<void> {
    const editor = vscode.window.activeTextEditor;
    if (editor?.document.uri.scheme === 'file') this.sourceColumn = editor.viewColumn;
    const file = typeof rawFile === 'string' ? rawFile : object(rawFile) && typeof rawFile.fsPath === 'string' ? rawFile.fsPath : editor?.document.uri.fsPath;
    if (!file) return;
    const line = integer(rawLine) && rawLine > 0 ? rawLine : (editor?.selection.active.line ?? 0) + 1;
    const column = integer(rawColumn) && rawColumn > 0 ? rawColumn : (editor?.selection.active.character ?? 0) + 1;
    const entries = mode === 'line' ? this.store.inFile(file).filter(({ item }) => [item.location, item.requiredAt].some((at) =>
      at && keyPath(at.source.path) === keyPath(file) && at.line <= line && at.endLine >= line)) : this.store.at(file, line, column);
    this.graph.select(entries); this.publish();
    if (entries.length) this.openEditor(); else await this.show();
  }
  hover(document: vscode.TextDocument, position: vscode.Position): vscode.Hover | undefined {
    if ([...this.pausedFiles.values()].includes(keyPath(document.uri.fsPath))) return undefined;
    const entries = this.entries(document, position.line + 1, position.character + 1);
    if (!entries.length) return undefined;
    const preview = new EvaluationGraph(this.store, keyPath); preview.select(entries);
    const entry = preview.entry(); if (!entry) return undefined;
    const markdown = new vscode.MarkdownString();
    markdown.appendMarkdown('**Recorded evaluation**\n\n');
    markdown.appendCodeblock(displayText(entry.item.name, 200), 'cpp');
    markdown.appendText(entry.item.value === undefined ? 'No result was recorded.\n\n' : `Result: ${displayText(entry.item.value, 200)}\n\n`);
    markdown.appendText(evaluationRequirement(entry.item, this.store.lineage(entry.run.id, entry.item.id)).summary);
    markdown.appendText('\n\nSelect this expression to follow its evaluation graph.');
    return new vscode.Hover(markdown);
  }

  dispose() {
    if (this.disposed) return;
    this.preview(undefined); void this.save(); this.disposed = true; ++this.revision; clearTimeout(this.timer); clearTimeout(this.saveTimer); this.panel?.dispose();
    for (const disposable of this.disposables) disposable.dispose();
  }

  private async load() {
    if (!this.archive) return;
    const revision = this.revision;
    try {
      const snapshot: unknown = JSON.parse(Buffer.from(await vscode.workspace.fs.readFile(this.archive)).toString("utf8"));
      // Do not overwrite a session that started while the archive was loading.
      if (this.revision === revision && !this.store.runs.size) this.store.restore(snapshot);
      if (!this.disposed) this.refresh();
    } catch (error) {
      if (!object(error) || (error.code !== "FileNotFound" && error.code !== "ENOENT"))
        this.logger.error(`Could not restore evaluation history: ${String(error)}`);
    }
  }

  save() {
    const archive = this.archive, storageUri = this.context.storageUri;
    if (!archive || !storageUri) return Promise.resolve();
    const snapshot = Buffer.from(JSON.stringify(this.store.snapshot()));
    this.writes = this.writes.catch(() => {}).then(async () => {
      await vscode.workspace.fs.createDirectory(storageUri);
      await vscode.workspace.fs.writeFile(archive, snapshot);
    }).catch((error) => this.logger.error(`Could not save evaluation history: ${String(error)}`));
    return this.writes;
  }

  event(event: Pick<vscode.DebugSessionCustomEvent, "event" | "session"> & { body?: unknown }) {
    const body = event.body;
    let accepted = false;
    if (event.event === EVENTS.run) {
      accepted = object(body) && body.phase === "begin" ? this.store.begin(body, event.session.configuration) : this.store.finish(body);
      if (accepted && object(body) && body.phase === 'begin' && typeof body.runId === 'string') {
        this.sessionRuns.set(event.session.id, body.runId); this.latestOpcodes.delete(event.session.id); this.stops.delete(event.session.id);
        if (this.isFocused(event.session)) this.graph.beginExecution(body.runId);
      }
      if (accepted && object(body) && body.phase !== "begin") void this.save();
    } else if (event.event === EVENTS.observations) accepted = this.store.append(body);
    if (accepted) {
      ++this.revision; ++this.graphRevision; this.preview(undefined); this.graph.updateExecution();
      if (!this.saveTimer) this.saveTimer = setTimeout(() => { this.saveTimer = undefined; if (!this.disposed) void this.save(); }, 500);
    }
    if (accepted && !this.timer) this.timer = setTimeout(() => {
      this.timer = undefined; this.refresh();
    }, 100);
    return accepted;
  }

  digest(document: vscode.TextDocument) {
    let cached = this.digests.get(document);
    if (!cached || cached.version !== document.version) {
      cached = { version: document.version, digest: hash(document.getText()) };
      this.digests.set(document, cached);
    }
    return cached.digest;
  }

  entries(document: vscode.TextDocument, line: number, column: number) {
    if (document.isDirty) return [];
    const digest = this.digest(document);
    return this.store.at(document.uri.fsPath, line, column).filter(({ item }) =>
      [item.location, item.requiredAt].some((at) => at && keyPath(at.source.path) === keyPath(document.uri.fsPath) && at.digest === digest && contains(at, line, column)));
  }

  decorate() {
    for (const editor of vscode.window.visibleTextEditors) {
      const seen = new Set<string>(), decorations: vscode.Range[] = [];
      if (!editor.document.isDirty && editor.document.uri.scheme === "file") {
        const digest = this.digest(editor.document);
        for (const { item } of this.store.inFile(editor.document.uri.fsPath)) {
          for (const at of [item.location, item.requiredAt]) {
            if (!at || at.digest !== digest || keyPath(at.source.path) !== keyPath(editor.document.uri.fsPath)) continue;
            const key = `${at.line}:${at.column}:${at.endLine}:${at.endColumn}`;
            if (seen.has(key) || at.endLine > editor.document.lineCount) continue;
            seen.add(key);
            decorations.push(new vscode.Range(at.line - 1, at.column - 1, at.endLine - 1, at.endColumn - 1));
          }
        }
      }
      editor.setDecorations(this.decoration, decorations);
    }
  }

  stopped(session: ClientSession, stop: StopInfo) {
    const known = this.sessionRuns.get(session.id);
    if (known && stop.clangConstexprRunId && known !== stop.clangConstexprRunId) return;
    const file = stop.clangConstexprLocation?.source?.path;
    if (file) this.pausedFiles.set(session.id, keyPath(file));
    else this.pausedFiles.delete(session.id);
    this.stops.set(session.id, stop);
    const runId = stop.clangConstexprRunId ?? this.sessionRuns.get(session.id);
    if (runId && this.isFocused(session)) {
      const row = this.latestOpcodes.get(session.id);
      const matches = row && sameRange(sourceRange(row), stop.clangConstexprLocation, keyPath);
      this.graph.stopped(runId, stop.clangConstexprEvaluationRoot, stop.clangConstexprLocation, matches ? row.step : undefined, matches ? row.depth : undefined);
      this.publish(); void this.save();
    }
    this.hintsChanged.fire();
  }
  continued(session: ClientSession) {
    this.pausedFiles.delete(session.id); this.stops.delete(session.id);
    const runId = this.sessionRuns.get(session.id); if (runId) this.graph.continued(runId);
    this.hintsChanged.fire(); this.publish();
  }
  ended(session: ClientSession): void {
    const runId = this.sessionRuns.get(session.id);
    if (runId) {
      this.graph.ended(runId);
      if (this.store.runs.get(runId)?.phase === 'running') this.store.finish({ version: VERSION, runId, phase: 'interrupted' });
      void this.save();
    }
    this.continued(session); this.sessionRuns.delete(session.id); this.latestOpcodes.delete(session.id);
  }
  private isFocused(session: ClientSession): boolean { const focused = vscode.debug?.activeDebugSession; return !focused || focused.id === session.id; }
  focused(session: ClientSession | undefined): void {
    if (!session || session.type !== 'clang-constexpr') { this.graph.suspend(); this.publish(); return; }
    const runId = this.sessionRuns.get(session.id); if (!runId) { this.graph.suspend(); this.publish(); return; }
    this.graph.beginExecution(runId); const stop = this.stops.get(session.id);
    if (stop) this.stopped(session, stop); else this.publish();
  }
  opcodes(session: ClientSession, raw: unknown): void {
    const runId = this.sessionRuns.get(session.id);
    if (!runId || !object(raw) || (raw.version !== undefined && raw.version !== VERSION) ||
        (raw.runId !== undefined && raw.runId !== runId) || !Array.isArray(raw.opcodes)) return;
    for (const value of raw.opcodes) { const row = parseOpcode(value); if (row && !row.debuggerCaused) this.latestOpcodes.set(session.id, row); }
  }

  hints(document: vscode.TextDocument, visibleRange: vscode.Range) {
    if (document.isDirty || [...this.pausedFiles.values()].includes(keyPath(document.uri.fsPath))) return [];
    const digest = this.digest(document), groups = new Map<string, { at: SourceLocation; entries: EvaluationEntry[] }>();
    for (const entry of this.store.inFile(document.uri.fsPath)) {
      const { item } = entry;
      const at = item.kind === "templateInstantiation" ? item.requiredAt : item.location;
      if (!at || at.digest !== digest || keyPath(at.source.path) !== keyPath(document.uri.fsPath) ||
          at.endLine > document.lineCount || at.endLine - 1 < visibleRange.start.line ||
          at.endLine - 1 > visibleRange.end.line ||
          (item.value === undefined && item.kind !== "templateInstantiation")) continue;
      const key = `${at.endLine}`;
      let group = groups.get(key);
      if (!group) groups.set(key, group = { at, entries: [] });
      group.entries.push(entry);
    }
    return [...groups.values()].slice(0, 300).map(({ at, entries }) => {
      const values = [...new Set(entries.map(({ item }) => item.value).filter((value) => value !== undefined))];
      const label = values.length === 1 ? ` observed: ${displayText(values[0] ?? "", 32)}`
        : values.length > 1 ? ` ${values.length} recorded results` : ` instantiated ×${entries.length}`;
      const part = new vscode.InlayHintLabelPart(label);
      part.command = { command: "clang-constexpr.inspectEvaluations", title: "Inspect constant evaluations",
        arguments: [document.uri.fsPath, at.endLine, at.endColumn, "line"] };
      part.tooltip = `${entries.length} recorded observations on this line. Open the evaluation graph: result, requesting instantiation and related work.`;
      const hint = new vscode.InlayHint(document.lineAt(at.endLine - 1).range.end, [part]);
      hint.paddingLeft = true;
      return hint;
    });
  }

  async reveal(at: SourceLocation | undefined) {
    if (!at) return;
    const document = await vscode.workspace.openTextDocument(vscode.Uri.file(at.source.path));
    const existing = vscode.window.visibleTextEditors.find((candidate) => keyPath(candidate.document.uri.fsPath) === keyPath(at.source.path));
    const editor = await vscode.window.showTextDocument(document, { viewColumn: existing?.viewColumn ?? this.sourceColumn ?? vscode.ViewColumn.One, preserveFocus: false });
    if (document.isDirty || this.digest(document) !== at.digest)
      void vscode.window.showInformationMessage("This source changed since the observation was recorded. Its recorded location may have moved.");
    const range = document.validateRange(new vscode.Range(at.line - 1, at.column - 1, at.endLine - 1, at.endColumn - 1));
    editor.selection = new vscode.Selection(range.start, range.end);
    editor.revealRange(range, vscode.TextEditorRevealType.InCenterIfOutsideViewport);
  }

  async replay(entry: EvaluationEntry | undefined) {
    if (!entry?.item?.replay || !entry.run.launch) return;
    try {
      if (entry.run.modified) throw new Error("This run contains debugger edits; start a fresh unmodified run before replaying it.");
      const expected = replaySources(entry.run, keyPath);
      for (const [file, digest] of expected) {
        if (vscode.workspace.textDocuments.some((document) => document.isDirty && keyPath(document.uri.fsPath) === file))
          throw new Error(`Unsaved changes in ${file}.`);
        if (hash(await fs.readFile(file)) !== digest) throw new Error(`Source changed: ${file}.`);
      }
      if (vscode.workspace.textDocuments.some((document) => document.isDirty && expected.has(keyPath(document.uri.fsPath))))
        throw new Error("A source buffer changed while replay sources were being checked.");
      const config = { ...entry.run.launch };
      config.name = `Replay: ${displayText(entry.item.name).slice(0, 60)}`;
      config.stopOnEntry = false;
      config.inspection = { version: VERSION, runId: crypto.randomUUID(), replay: entry.item.replay };
      const started = await vscode.debug.startDebugging(vscode.workspace.getWorkspaceFolder(vscode.Uri.file(entry.run.translationUnit)), config);
      if (!started) throw new Error("The debug session could not be started.");
    } catch (error) {
      void vscode.window.showErrorMessage(`Cannot replay this observation: ${error instanceof Error ? error.message : String(error)}`);
    }
  }
}
