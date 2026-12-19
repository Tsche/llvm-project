import { EvaluationStore } from './evaluationStore.js';
import type { EvaluationEntry } from './evaluationStore.js';
import { evaluationPurpose, evaluationRequirement, runNotes } from './observationInsight.js';
import { evaluationNeighborhood, observationIdentity, observationLocation, GRAPH_BRANCH_SIZE } from './evaluationNeighborhood.js';
import type { GraphTarget } from './evaluationNeighborhood.js';
import { EvaluationRecall, FULL_GRAPH_LIMIT } from './evaluationRecall.js';
import type { TraceCursor, RecalledEvaluation } from './evaluationRecall.js';
import type { Observation, SourceRange } from '../protocol/types.js';
import type { EvaluationGraphState } from '../protocol/evaluationGraph.js';
export { observationLocation, sourceLabel } from './evaluationNeighborhood.js';
export type { GraphTarget } from './evaluationNeighborhood.js';

interface Reference { runId: string; id: string }
const reference = (entry: EvaluationEntry): Reference => ({ runId: entry.run.id, id: entry.item.id });
const equal = (left: Reference | undefined, right: Reference): boolean => left?.runId === right.runId && left.id === right.id;
function span(item: Observation): number {
  const at = observationLocation(item);
  return at ? (at.endLine - at.line) * 1000000 + at.endColumn - at.column : Infinity;
}

// Source selection establishes a canvas; graph selection changes its inspector.
// Expansion and filtering keep individual occurrence/replay identities intact.
export class EvaluationGraph {
  private selected: Reference | undefined;
  private anchor: Reference | undefined;
  private recordings: Reference[] = [];
  private readonly history: Reference[] = [];
  private targets = new Map<string, GraphTarget>();
  private readonly expanded = new Map<string, number>();
  private wholeRun = false;
  private query = '';
  private searchExpansion: Map<string, number> | undefined;
  private canvasRevision = 0;
  private full = false;
  private selectedKey: string | undefined;
  private viewFocus: string | undefined;
  private viewParents = new Map<string, string>();
  private scope: Reference | undefined;
  private following = true;
  private execution: { runId: string; root: SourceRange | undefined; rootId: string | undefined; cursor: TraceCursor } | undefined;
  private readonly recalls = new Map<string, { runId: string; rootId: string; recall: EvaluationRecall }>();

  constructor(private readonly store: EvaluationStore, private readonly fileKey: (file: string) => string = (file) => file) {}
  entry(): EvaluationEntry | undefined { return this.selected && this.store.get(this.selected.runId, this.selected.id); }
  target(key: string): GraphTarget | undefined {
    const target = this.targets.get(key), current = target && this.store.get(target.entry.run.id, target.entry.item.id);
    return target && current ? { ...target, entry: current } : undefined;
  }
  clear(): void {
    this.selected = undefined; this.anchor = undefined; this.recordings = []; this.history.length = 0;
    this.targets.clear(); this.expanded.clear(); this.wholeRun = false; this.query = '';
    this.searchExpansion = undefined;
    this.full = false; this.scope = undefined; this.recalls.clear(); this.execution = undefined;
    this.selectedKey = undefined; this.viewFocus = undefined; this.viewParents.clear();
    ++this.canvasRevision;
  }
  select(entries: readonly EvaluationEntry[], preserve = false): void {
    const ranked = [...entries].reverse().sort((left, right) =>
      Number(right.item.kind === 'expression') - Number(left.item.kind === 'expression') || span(left.item) - span(right.item) ||
      right.run.startedAt - left.run.startedAt || Number(right.item.value !== undefined) - Number(left.item.value !== undefined));
    const existing = this.entry();
    if (preserve && existing && entries.some((entry) => equal(reference(entry), reference(existing)))) return;
    const chosen = ranked[0];
    if (chosen) this.open(chosen, false); else this.clear();
  }
  private remember(entry: EvaluationEntry): void {
    if (this.selected && !equal(this.selected, reference(entry))) {
      this.history.push(this.selected); if (this.history.length > 50) this.history.shift();
    }
    this.selected = reference(entry); this.updateRecordings(entry);
  }
  focus(entry: EvaluationEntry, remember = true): void {
    this.selectedKey = undefined;
    if (remember) this.remember(entry); else { this.selected = reference(entry); this.updateRecordings(entry); }
    this.anchor = reference(entry); this.wholeRun = false; this.query = ''; this.expanded.clear();
    this.searchExpansion = undefined;
    ++this.canvasRevision;
    this.expanded.set(entry.item.id, GRAPH_BRANCH_SIZE);
    this.full = false; this.following = false;
  }
  open(entry: EvaluationEntry, remember = true): void {
    const wasFollowing = this.following;
    this.focus(entry, remember);
    const trace = this.store.traces.root(entry);
    if (!trace) return;
    this.full = true; this.scope = { runId: entry.run.id, id: trace.root.id };
    this.following = wasFollowing && (!this.execution || (this.execution.runId === entry.run.id && this.execution.rootId === trace.root.id));
    this.expanded.clear();
  }
  private recall(runId: string, rootId: string): EvaluationRecall {
    const key = JSON.stringify([runId, rootId]); let view = this.recalls.get(key);
    if (!view) { view = { runId, rootId, recall: new EvaluationRecall(this.store.traces, this.fileKey) }; this.recalls.set(key, view); }
    while (this.recalls.size > 32) { const first = this.recalls.keys().next(); if (first.done) break; this.recalls.delete(first.value); }
    return view.recall;
  }
  beginExecution(runId: string): void {
    this.execution = { runId, root: undefined, rootId: undefined, cursor: { at: undefined, instruction: undefined, depth: undefined, paused: false } };
    this.following = true; this.updateExecution();
  }
  stopped(runId: string, root: SourceRange | undefined, at: SourceRange | undefined, instruction?: number, depth?: number): void {
    this.execution = { runId, root, rootId: undefined, cursor: { at, instruction, depth, paused: true } };
    this.updateExecution(true);
  }
  continued(runId: string): void { if (this.execution?.runId === runId) { this.execution.cursor.paused = false; this.execution.root = undefined; } }
  ended(runId: string): void { if (this.execution?.runId === runId) this.execution = undefined; }
  suspend(): void { this.execution = undefined; }
  followExecution(): void { this.following = !this.following; if (this.following) this.updateExecution(true); }
  updateExecution(select = false): void {
    const execution = this.execution; if (!execution) return;
    const trace = this.store.traces.current(execution.runId, execution.cursor.paused ? execution.root : undefined);
    if (!trace) return;
    const changed = this.scope?.runId !== trace.run.id || this.scope.id !== trace.root.id;
    if (changed && this.following) {
      this.open({ run: trace.run, item: trace.root }, false); this.following = true;
    }
    if (execution.rootId !== trace.root.id) {
      delete execution.cursor.pointId;
      if (!execution.cursor.paused) execution.cursor = { at: undefined, instruction: undefined, depth: undefined, paused: false };
    }
    execution.rootId = trace.root.id;
    if (execution.cursor.paused) {
      const pending = execution.cursor.pointId === undefined;
      const point = this.recall(trace.run.id, trace.root.id).cursor(trace, execution.cursor);
      if (point) execution.cursor.pointId = point.item.id;
      if (this.following && (select || changed || (pending && point))) { this.selected = reference({ run: trace.run, item: point?.item ?? trace.root }); this.selectedKey = undefined; }
    }
  }
  selectNode(key: string): void {
    const target = this.target(key); if (target && !target.context) { this.remember(target.entry); this.selectedKey = key; }
  }
  expand(key: string, more = false): void {
    if (this.full && this.scope && this.recall(this.scope.runId, this.scope.id).expand(key.replace(/^record:/, ''))) return;
    const target = this.target(key); if (!target || target.context) return;
    if (this.full) {
      const id = key.replace(/^record:/, ''), open = [...this.targets.keys()].some((child) => this.viewParents.get(child.replace(/^record:/, '')) === id);
      this.expanded.set(id, open && !more ? 0 : Number.MAX_SAFE_INTEGER);
      if (open && !more) {
        const seen = new Set<string>(); let selected = this.viewFocus;
        while (selected && !seen.has(selected)) {
          if (selected === id) { this.remember(target.entry); this.selectedKey = key; break; }
          seen.add(selected); selected = this.viewParents.get(selected);
        }
      }
      return;
    }
    const id = target.entry.item.id, limit = this.expanded.get(id) ?? (this.wholeRun && !this.query ? GRAPH_BRANCH_SIZE : 0);
    const open = [...this.targets.values()].some((candidate) => !candidate.context && candidate.entry.item.parent === id && candidate.entry.item.id !== id);
    this.expanded.set(id, more ? limit + GRAPH_BRANCH_SIZE : open ? 0 : GRAPH_BRANCH_SIZE);
    if (!more && open) {
      const entry = this.entry();
      if (entry && this.store.lineage(entry.run.id, entry.item.id).some((item) => item.id === id)) this.remember(target.entry);
      if (this.anchor && this.store.lineage(this.anchor.runId, this.anchor.id).some((item) => item.id === id)) this.anchor = reference(target.entry);
    }
  }
  overview(): void {
    this.wholeRun = true; this.query = ''; this.expanded.clear(); this.searchExpansion = undefined; ++this.canvasRevision;
    if (this.full && this.scope) this.recall(this.scope.runId, this.scope.id).showAll();
  }
  search(query: string): void {
    const text = query.trim(); if (text === this.query) return;
    if (text && !this.query) this.searchExpansion = new Map(this.expanded);
    this.expanded.clear();
    if (!text) { for (const [key, count] of this.searchExpansion ?? []) this.expanded.set(key, count); this.searchExpansion = undefined; }
    this.query = text;
  }
  private updateRecordings(entry: EvaluationEntry): void {
    const at = observationLocation(entry.item), identity = observationIdentity(entry.item, this.fileKey);
    this.recordings = (at ? this.store.inFile(at.source.path) : [entry]).filter(({ item }) => observationIdentity(item, this.fileKey) === identity)
      .reverse().sort((left, right) => right.run.startedAt - left.run.startedAt).map(reference);
  }
  move(offset: number): void {
    const index = this.recordings.findIndex((entry) => equal(this.selected, entry)), next = this.recordings[index + offset];
    const entry = next && this.store.get(next.runId, next.id);
    if (entry) this.open(entry, false);
  }
  back(): void {
    let previous: Reference | undefined;
    while ((previous = this.history.pop())) {
      const entry = this.store.get(previous.runId, previous.id);
      if (entry) { const destination = previous; const visible = [...this.targets].find(([, target]) => equal(reference(target.entry), destination));
        if (visible) { this.selected = previous; this.selectedKey = visible[0]; }
        else this.open(entry, false);
        this.updateRecordings(entry); return; }
    }
  }
  root(): void {
    const entry = this.entry(); if (!entry) return;
    const root = this.store.lineage(entry.run.id, entry.item.id).at(-1);
    if (root) this.open({ run: entry.run, item: root });
  }
  snapshot(revision: number): EvaluationGraphState {
    this.targets.clear();
    for (const [key, view] of this.recalls) if (!this.store.traces.trace(view.runId, view.rootId)) this.recalls.delete(key);
    let entry = this.entry();
    const state: EvaluationGraphState = { type: 'graph', revision, nodes: [], edges: [], focus: undefined, purpose: '', reason: '', reasonDetail: '',
      run: '', runDetail: '', sourceStatus: '', notice: '', notes: [], recording: 0, recordings: 0, outcomes: 0, anchor: undefined,
      overview: this.wholeRun, query: this.query, matches: 0, limited: false, hasBack: false, hasRoot: false, replay: false, replayReason: '',
      trace: '', following: this.following, current: undefined,
      empty: this.selected ? 'This recording is no longer retained. Select another underlined expression.' : 'Select an underlined expression to explore its evaluation.' };
    if (!entry) return state;
    const anchor = this.anchor && this.store.get(this.anchor.runId, this.anchor.id);
    const trace = this.full && this.scope ? this.store.traces.trace(this.scope.runId, this.scope.id) : undefined;
    let recalled: RecalledEvaluation | undefined;
    let viewEntry = entry, expansions = this.expanded;
    if (trace) {
      const cursor = this.execution?.runId === trace.run.id && this.execution.rootId === trace.root.id ? this.execution.cursor : undefined;
      recalled = this.recall(trace.run.id, trace.root.id).build(trace, entry, cursor, this.query);
      const chosen = this.selectedKey && recalled.run.records.get(this.selectedKey.replace(/^record:/, ''));
      if (chosen) recalled.selected = chosen;
      viewEntry = { run: recalled.run, item: recalled.selected };
      entry = recalled.entries.get(recalled.selected.id) ?? entry;
      this.selected = reference(entry);
      this.viewParents = new Map([...recalled.run.records.values()].map((item) => [item.id, item.parent])); this.viewFocus = viewEntry.item.id;
      expansions = this.query ? new Map() : new Map([...recalled.run.records.keys()].map((id) => [id, Number.MAX_SAFE_INTEGER]));
      for (const [id, count] of this.expanded) expansions.set(id, count);
      state.current = recalled.current ? `record:${recalled.current}` : undefined;
      const phase = cursor?.paused ? 'Paused' : trace.run.phase === 'running' && trace.root.status === 'running' ? 'Recording' : 'Recorded evaluation';
      state.trace = `${phase} · ${recalled.observed} observed${recalled.recalled ? ` · ${recalled.recalled} from previous evaluation` : ''}${recalled.folded ? ` · ${recalled.folded} folded` : ''}${recalled.depth === undefined ? '' : ` · stack depth ${recalled.depth}`}`;
      if (recalled.comparison === 'diverged') state.trace += ' · previous evaluation differs';
    }
    this.updateRecordings(entry);
    const { run, item } = entry, lineage = this.store.lineage(run.id, item.id);
    const neighborhood = evaluationNeighborhood(viewEntry, recalled ? recalled.run.records.get(trace?.root.id ?? '') ?? viewEntry.item : anchor?.item ?? item,
      expansions, !!recalled || this.wholeRun, this.query, this.fileKey,
      recalled ? { limit: FULL_GRAPH_LIMIT, identity: (item) => item.id, rootFirst: trace?.root.id ?? viewEntry.item.id } : {});
    if (recalled) {
      for (const [key, target] of neighborhood.targets) {
        const original = recalled.entries.get(target.entry.item.id); if (original) target.entry = original;
        const decoration = recalled.decorations.get(key.replace(/^record:/, ''));
        const node = neighborhood.nodes.find((candidate) => candidate.key === key);
        if (node && decoration) {
          node.origin = decoration.origin; node.stackDepth = decoration.depth; node.current = decoration.current; node.folded = decoration.folded;
          if (decoration.origin === 'folded') {
            node.source = ''; node.selectable = false; node.children = decoration.folded; node.hiddenChildren = decoration.folded;
            node.expanded = false; target.at = undefined; target.context = true;
          } else if (decoration.origin === 'cursor') {
            node.kind = 'Current stop'; target.context = true;
          }
        }
      }
      for (const edge of neighborhood.edges) {
        if (edge.label !== 'recorded within') continue;
        const child = recalled.entries.get(edge.to.replace(/^record:/, '')), parent = recalled.entries.get(edge.from.replace(/^record:/, ''));
        if (child?.item.depth !== undefined && parent && child.item.parent !== parent.item.id) edge.label = 'Observed stack-depth nesting';
      }
    }
    this.targets = neighborhood.targets; state.nodes = neighborhood.nodes; state.edges = neighborhood.edges;
    state.focus = `record:${viewEntry.item.id}`; state.anchor = JSON.stringify([trace?.run.id ?? run.id, this.scope?.id ?? this.anchor?.id ?? item.id, this.canvasRevision]);
    if (state.current && !state.nodes.some((node) => node.key === state.current)) state.current = undefined;
    state.limited = neighborhood.limited; state.matches = neighborhood.matches;
    const requirement = evaluationRequirement(item, lineage);
    state.purpose = evaluationPurpose(item); state.reason = requirement.summary; state.reasonDetail = requirement.detail;
    state.run = run.translationUnit.replaceAll('\\', '/').split('/').at(-1) ?? run.translationUnit;
    state.runDetail = `${run.phase} · ${new Date(run.startedAt).toLocaleString()} · ${run.translationUnit}`;
    state.notes = runNotes(run);
    state.notice = [run.truncated || run.phase === 'incomplete' || run.phase === 'interrupted' ? 'Partial recording' : '',
      run.modified ? 'Contains debugger edits' : ''].filter(Boolean).join(' · ');
    if (lineage.at(-1)?.parent) state.notes.push('Some requesting context is missing or cyclic in this recording.');
    if (state.limited) state.notes.push(`This view reached its ${recalled ? FULL_GRAPH_LIMIT : 96}-node limit. Folded work remains retained; filter or focus a branch to explore it.`);
    state.recording = this.recordings.findIndex((candidate) => equal(this.selected, candidate)) + 1;
    state.recordings = this.recordings.length;
    state.outcomes = new Set(this.recordings.flatMap((candidate) => {
      const value = this.store.get(candidate.runId, candidate.id)?.item.value; return value === undefined ? [] : [value];
    })).size;
    state.hasBack = this.history.length > 0; state.hasRoot = lineage.length > 1;
    state.replay = !!item.replay && !!run.launch && !run.modified;
    state.replayReason = run.modified ? 'This run contains debugger edits. Start a fresh run to replay.' : !run.launch ? 'The original launch configuration is unavailable.'
      : !item.replay ? 'No replay checkpoint was recorded for this point.' : 'Re-execute the original translation unit and stop at this occurrence.';
    if (state.nodes.find((node) => node.key === state.focus)?.origin === 'cursor') { state.replay = false; state.replayReason = 'This stop has no recorded occurrence checkpoint yet.'; }
    return state;
  }
}
