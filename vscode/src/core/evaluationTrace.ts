import type { Observation, SourceRange } from '../protocol/types.js';
import type { EvaluationRun, EvaluationEntry } from './evaluationStore.js';

export interface TracePoint { item: Observation; parent: string; ordinal: number }
export interface EvaluationTrace {
  run: EvaluationRun;
  root: Observation;
  points: Map<string, TracePoint>;
  sequence: TracePoint[];
  revision: number;
}
interface RunIndex {
  run: EvaluationRun;
  traces: Map<string, EvaluationTrace>;
  owner: Map<string, string>;
  children: Map<string, Set<string>>;
  ordinal: number;
  unresolved: Set<string>;
  sources: Map<string, Set<string>>;
  resolving: boolean;
}
export const sameRange = (left: SourceRange | undefined, right: SourceRange | undefined, fileKey: (file: string) => string): boolean =>
  !!left && !!right && fileKey(left.source.path) === fileKey(right.source.path) && left.digest === right.digest && left.line === right.line &&
  left.column === right.column && left.endLine === right.endLine && left.endColumn === right.endColumn;
const at = (item: Observation): SourceRange | undefined => item.location ?? item.requiredAt;
function rootOf(run: EvaluationRun, item: Observation): Observation | undefined {
  const seen = new Set<string>(); let node: Observation | undefined = item, instantiation: Observation | undefined;
  while (node && !seen.has(node.id)) {
    if (node.kind === 'evaluation') return node;
    if (node.kind === 'templateInstantiation') instantiation = node;
    if (node.parent && !run.records.has(node.parent)) return undefined;
    seen.add(node.id); node = run.records.get(node.parent);
  }
  return instantiation;
}

// This is the retained evaluation topology, not a browser neighborhood. Normal
// dispatch appends one point; value-only upserts retain its identity and edges.
// Archive restoration uses the same path as live observation batches.
export class EvaluationTraceIndex {
  private readonly runs = new Map<string, RunIndex>();
  private readonly frames = new WeakMap<EvaluationTrace, { depth: number; id: string }[]>();
  constructor(private readonly fileKey: (file: string) => string) {}
  begin(run: EvaluationRun): void {
    this.runs.set(run.id, { run, traces: new Map(), owner: new Map(), children: new Map(), ordinal: 0, unresolved: new Set(), sources: new Map(), resolving: false });
  }
  remove(runId: string): void { this.runs.delete(runId); }
  clear(): void { this.runs.clear(); }
  root(entry: EvaluationEntry): EvaluationTrace | undefined {
    const root = rootOf(entry.run, entry.item);
    return root && this.runs.get(entry.run.id)?.traces.get(root.id);
  }
  trace(runId: string, rootId: string): EvaluationTrace | undefined { return this.runs.get(runId)?.traces.get(rootId); }
  upsert(run: EvaluationRun, item: Observation, previous?: Observation): void {
    if (previous && previous.kind !== item.kind) {
      this.begin(run);
      for (const node of run.records.values()) if (node.kind === 'evaluation') this.upsert(run, node);
      for (const node of run.records.values()) if (node.kind !== 'evaluation') this.upsert(run, node);
      return;
    }
    const index = this.runs.get(run.id); if (!index) return;
    for (const location of [item.location, item.requiredAt]) if (location) {
      const file = this.fileKey(location.source.path); let digests = index.sources.get(file);
      if (!digests) index.sources.set(file, digests = new Set()); digests.add(location.digest);
    }
    const root = rootOf(run, item);
    if (!root) { index.unresolved.add(item.id); return; }
    let trace = index.traces.get(root.id);
    if (!trace) {
      trace = { run, root, points: new Map(), sequence: [], revision: 0 }; index.traces.set(root.id, trace);
    }
    const oldRoot = index.owner.get(item.id);
    if (oldRoot && oldRoot !== root.id) {
      const old = index.traces.get(oldRoot);
      if (old) { const moved = old.points.get(item.id); if (moved) index.children.get(moved.parent)?.delete(item.id);
        old.points.delete(item.id); old.sequence = old.sequence.filter((point) => point.item.id !== item.id); this.rebuild(old, index); }
    }
    const old = trace.points.get(item.id);
    const point: TracePoint = old ?? { item, parent: item.parent, ordinal: index.ordinal++ };
    point.item = item; trace.points.set(item.id, point); index.owner.set(item.id, root.id); ++trace.revision;
    if (item.id === root.id) { trace.root = item; this.link(index, point, item.parent); }
    else if (old) {
      if (previous?.depth !== item.depth || previous?.instruction !== item.instruction || previous?.parent !== item.parent || oldRoot !== root.id) this.rebuild(trace, index);
    } else {
      const last = trace.sequence.at(-1);
      if (last && this.instruction(item) !== Number.MAX_SAFE_INTEGER && this.instruction(last.item) !== Number.MAX_SAFE_INTEGER && this.instruction(item) < this.instruction(last.item)) { trace.sequence.push(point); this.rebuild(trace, index); }
      else { this.place(trace, index, point); trace.sequence.push(point); }
    }
    // A parent/root can arrive later than its children in a partial batch.
    if (index.unresolved.size && !index.resolving) {
      index.resolving = true;
      try { for (const id of [...index.unresolved]) {
        const pending = run.records.get(id);
        if (pending && rootOf(run, pending)) { index.unresolved.delete(id); this.upsert(run, pending); }
      } } finally { index.resolving = false; }
    }
  }
  private instruction(item: Observation): number { return item.instruction ?? item.replay?.instruction ?? Number.MAX_SAFE_INTEGER; }
  private link(index: RunIndex, point: TracePoint, parent: string): void {
    index.children.get(point.parent)?.delete(point.item.id);
    point.parent = parent;
    let children = index.children.get(parent); if (!children) index.children.set(parent, children = new Set());
    children.add(point.item.id);
  }
  private place(trace: EvaluationTrace, index: RunIndex, point: TracePoint): void {
    const depth = point.item.depth;
    let parent = point.item.parent;
    if (depth !== undefined && depth >= 0 && point.item.parent === trace.root.id) {
      // The dispatch stream supplies chronological VM depths, not frame IDs.
      // The closest shallower observation owns this observed call nesting.
      let frames = this.frames.get(trace); if (!frames) this.frames.set(trace, frames = []);
      while (frames.length && (frames.at(-1)?.depth ?? -1) >= depth) frames.pop();
      parent = frames.at(-1)?.id ?? trace.root.id; frames.push({ depth, id: point.item.id });
    }
    this.link(index, point, parent);
  }
  private rebuild(trace: EvaluationTrace, index: RunIndex): void {
    const sequence = [...trace.sequence].sort((left, right) => (this.instruction(left.item) !== Number.MAX_SAFE_INTEGER && this.instruction(right.item) !== Number.MAX_SAFE_INTEGER
      ? this.instruction(left.item) - this.instruction(right.item) : 0) || left.ordinal - right.ordinal);
    trace.sequence = [];
    this.frames.set(trace, []);
    for (const point of sequence) { this.place(trace, index, point); trace.sequence.push(point); }
    ++trace.revision;
  }
  descendants(trace: EvaluationTrace): TracePoint[] {
    const index = this.runs.get(trace.run.id); if (!index) return [];
    const result: TracePoint[] = [], seen = new Set<string>(), queue = [trace.root.id];
    const pointFor = (id: string): TracePoint | undefined => { const owner = index.owner.get(id); return owner ? index.traces.get(owner)?.points.get(id) : undefined; };
    while (queue.length) {
      const id = queue.pop(); if (id === undefined || seen.has(id)) continue; seen.add(id);
      const point = pointFor(id);
      if (point) result.push(point);
      const children = [...index.children.get(id) ?? []].filter((child) => child !== id).sort((left, right) => {
        const a = pointFor(left), b = pointFor(right); if (!a || !b) return 0;
        return (index.owner.get(left) === index.owner.get(right) && this.instruction(a.item) !== Number.MAX_SAFE_INTEGER && this.instruction(b.item) !== Number.MAX_SAFE_INTEGER
          ? this.instruction(a.item) - this.instruction(b.item) : 0) || a.ordinal - b.ordinal;
      });
      queue.push(...children.reverse());
    }
    return result;
  }
  current(runId: string, rootRange?: SourceRange): EvaluationTrace | undefined {
    const index = this.runs.get(runId); if (!index) return undefined;
    const traces = [...index.traces.values()], latest = traces.at(-1);
    const candidates = traces.filter((trace) => rootRange ? sameRange(at(trace.root), rootRange, this.fileKey) : trace.root.status === 'running');
    return candidates.reverse().sort((left, right) => Number(right.root.status === 'running') - Number(left.root.status === 'running'))[0]
      ?? (!rootRange && latest?.root.kind === 'templateInstantiation' ? latest : undefined);
  }
  previous(current: EvaluationTrace): EvaluationTrace | undefined {
    if (current.run.modified || current.run.truncated) return undefined;
    const candidates: EvaluationTrace[] = [];
    for (const index of this.runs.values()) for (const trace of index.traces.values()) {
      if (trace === current) return candidates.reverse().find((candidate) => this.compatible(candidate, current));
      if (trace.root.status === 'completed' && !trace.run.modified && !trace.run.truncated) candidates.push(trace);
    }
    return candidates.reverse().find((candidate) => this.compatible(candidate, current));
  }
  private compatible(old: EvaluationTrace, current: EvaluationTrace): boolean {
    const a = old.root, b = current.root;
    if (old.run.translationUnit !== current.run.translationUnit || old.run.cwd !== current.run.cwd ||
        JSON.stringify(old.run.arguments) !== JSON.stringify(current.run.arguments) || JSON.stringify(old.run.launch?.args) !== JSON.stringify(current.run.launch?.args) || a.kind !== b.kind || a.name !== b.name || a.mode !== b.mode ||
        a.evaluationKind !== b.evaluationKind || !sameRange(at(a), at(b), this.fileKey) ||
        JSON.stringify(a.templateContext) !== JSON.stringify(b.templateContext)) return false;
    if (!!a.requiredAt !== !!b.requiredAt || (a.requiredAt && !sameRange(a.requiredAt, b.requiredAt, this.fileKey))) return false;
    const sources = this.runs.get(old.run.id)?.sources, currentSources = this.runs.get(current.run.id)?.sources;
    if (sources && currentSources) for (const [file, digests] of currentSources) {
      const prior = sources.get(file); if (prior && (digests.size !== 1 || prior.size !== 1 || [...digests][0] !== [...prior][0])) return false;
    }
    const known = new Map(old.run.sources.map((source) => [this.fileKey(source.path), source.digest]));
    for (const source of current.run.sources) {
      const file = this.fileKey(source.path), previous = known.get(file);
      if (previous !== undefined && previous !== source.digest) return false;
      const prior = sources?.get(file); if (prior && (!prior.has(source.digest) || prior.size !== 1)) return false;
    }
    return true;
  }
}
