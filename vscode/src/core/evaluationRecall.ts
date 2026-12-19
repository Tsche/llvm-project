import type { EvaluationEntry, EvaluationRun } from './evaluationStore.js';
import type { EvaluationTrace, EvaluationTraceIndex, TracePoint } from './evaluationTrace.js';
import { sameRange } from './evaluationTrace.js';
import type { Observation, SourceRange } from '../protocol/types.js';

export interface TraceCursor { at: SourceRange | undefined; instruction: number | undefined; depth: number | undefined; paused: boolean; pointId?: string }
export interface TraceDecoration {
  origin: 'observed' | 'recalled' | 'folded' | 'cursor';
  depth: number | undefined;
  current: boolean;
  folded: number;
}
export interface RecalledEvaluation {
  run: EvaluationRun;
  selected: Observation;
  entries: Map<string, EvaluationEntry>;
  decorations: Map<string, TraceDecoration>;
  comparison: 'none' | 'matching' | 'diverged';
  observed: number;
  recalled: number;
  folded: number;
  current: string | undefined;
  depth: number | undefined;
}
const sameEntry = (entry: EvaluationEntry, other: EvaluationEntry): boolean => entry.run.id === other.run.id && entry.item.id === other.item.id;
export const FULL_GRAPH_LIMIT = 512;
const PAGE = FULL_GRAPH_LIMIT - 64;

// A prior completed trace seeds only historical structure. Confirmation replaces
// each seeded point with this run's actual observation and original action target.
export class EvaluationRecall {
  private readonly aliases = new Map<number, string>();
  private prefixOpen = false;
  private offset = 0;
  private readonly folds = new Map<string, 'prefix' | 'tail'>();
  constructor(private readonly index: EvaluationTraceIndex, private readonly fileKey: (file: string) => string) {}
  showAll(): void { this.prefixOpen = true; this.offset = 0; }
  expand(id: string): boolean {
    const fold = this.folds.get(id); if (!fold) return false;
    if (fold === 'prefix') { this.prefixOpen = true; this.offset = 0; } else this.offset += PAGE;
    return true;
  }
  cursor(trace: EvaluationTrace, cursor: TraceCursor | undefined): TracePoint | undefined {
    if (!cursor?.at) return undefined;
    if (cursor.pointId) return trace.points.get(cursor.pointId);
    return [...trace.sequence].reverse().find((point) => {
      const at = point.item.location ?? point.item.requiredAt;
      return sameRange(at, cursor.at, this.fileKey) && (cursor.depth === undefined || point.item.depth === cursor.depth) &&
        (cursor.instruction === undefined || (point.item.instruction ?? -1) <= cursor.instruction);
    });
  }
  build(trace: EvaluationTrace, requested: EvaluationEntry, cursor?: TraceCursor, query = ''): RecalledEvaluation {
    this.folds.clear();
    const root = trace.root, points = this.index.descendants(trace).filter((point) => point.item.id !== root.id);
    const prior = this.index.previous(trace), previous = prior ? this.index.descendants(prior).filter((point) => point.item.id !== prior.root.id) : [];
    const currentParents = new Map(points.map((point, index) => [point.item.id, index]));
    const priorParents = new Map(previous.map((point, index) => [point.item.id, index]));
    const relative = (list: TracePoint[], index: number): number | undefined => {
      const instruction = list[index]?.item.instruction, first = list[0]?.item.instruction;
      return instruction === undefined || first === undefined ? undefined : instruction - first;
    };
    let matched = 0;
    for (; matched < points.length && matched < previous.length; ++matched) {
      const current = points[matched], old = previous[matched]; if (!current || !old) break;
      const a = current.item, b = old.item;
      if (a.kind !== b.kind || a.name !== b.name || a.depth !== b.depth ||
          !sameRange(a.location ?? a.requiredAt, b.location ?? b.requiredAt, this.fileKey) ||
          (currentParents.get(current.parent) ?? -1) !== (priorParents.get(old.parent) ?? -1) || relative(points, matched) !== relative(previous, matched) ||
          (a.value !== undefined && b.value !== undefined && a.value !== b.value)) break;
    }
    const mismatch = !!prior && (matched < points.length || (root.value !== undefined && prior.root.value !== undefined && root.value !== prior.root.value));
    const seed = !!prior && !mismatch && root.status === 'running' && trace.run.phase === 'running';
    const comparison = !prior ? 'none' : mismatch ? 'diverged' : 'matching';
    const records = new Map<string, Observation>(), entries = new Map<string, EvaluationEntry>(), decorations = new Map<string, TraceDecoration>();
    const cursorPoint = this.cursor(trace, cursor);
    const frontier = cursorPoint?.item.id;
    const frontierIndex = points.findIndex((point) => point.item.id === frontier);
    const keep = new Set<string>([root.id]);
    let parent = cursorPoint;
    while (parent && !keep.has(parent.item.id) && keep.size <= 32) { keep.add(parent.item.id); const id = currentParents.get(parent.parent); parent = id === undefined ? undefined : points[id]; }
    const needle = query.trim().toLocaleLowerCase();
    if (needle) for (const [list, positions] of [[points, currentParents], [previous, priorParents]] as const) for (const point of list) {
      if (!`${point.item.name}\n${point.item.location?.source.path ?? ''}`.toLocaleLowerCase().includes(needle)) continue;
      let node: TracePoint | undefined = point; const seen = new Set<string>();
      while (node && !seen.has(node.item.id)) { seen.add(node.item.id); keep.add(node.item.id); const id = positions.get(node.parent); node = id === undefined ? undefined : list[id]; }
    }
    const count = seed ? Math.max(points.length, previous.length) : points.length;
    const ids = new Map<string, string>([[root.id, root.id]]), oldIds = new Map<string, string>();
    if (prior) oldIds.set(prior.root.id, root.id);
    for (let n = 0; n < count; ++n) {
      const point = points[n], old = previous[n];
      let id = this.aliases.get(n);
      if (!id) { id = point?.item.id ?? `history:${prior?.run.id ?? ''}:${old?.item.id ?? n}`; this.aliases.set(n, id); }
      if (point) ids.set(point.item.id, id); if (old) oldIds.set(old.item.id, id);
    }
    const add = (item: Observation, entry: EvaluationEntry, parentId: string, origin: TraceDecoration['origin'], current = false): void => {
      records.set(item.id, { ...item, parent: parentId }); entries.set(item.id, entry);
      decorations.set(item.id, { origin, depth: entry.item.depth, current, folded: 0 });
    };
    const rootSource = root.kind === 'templateInstantiation' ? root.requiredAt ?? root.location : root.location ?? root.requiredAt;
    const atRoot = !!cursor?.paused && sameRange(rootSource, cursor.at, this.fileKey);
    add(root, { run: trace.run, item: root }, root.parent, 'observed', atRoot && !frontier);
    let selected = root.id, folded = 0, observed = 0, recalled = 0;
    const hiddenPrefix: TracePoint[] = [], hiddenTail: TracePoint[] = [];
    const foldBefore = !this.prefixOpen && frontierIndex >= 0 && comparison !== 'matching';
    for (let n = 0; n < count; ++n) {
      const current = points[n], point = current ?? previous[n]; if (!point) continue;
      const actual = current ? trace : prior; if (!actual) continue;
      const entry = { run: actual.run, item: point.item }, id = current ? ids.get(point.item.id) : oldIds.get(point.item.id); if (!id) continue;
      const isSelected = sameEntry(entry, requested), isCurrent = !!cursor?.paused && point.item.id === frontier && !!current;
      if (current) ++observed; else ++recalled;
      if (((foldBefore && n < frontierIndex) || n < this.offset) && !keep.has(point.item.id) && !isSelected) { hiddenPrefix.push(point); continue; }
      if (records.size >= PAGE && !isCurrent && !isSelected && !keep.has(point.item.id)) { hiddenTail.push(point); continue; }
      const mapping = current ? ids : oldIds;
      const parentId = mapping.get(point.parent) ?? root.id;
      add({ ...point.item, id }, entry, parentId, current ? 'observed' : 'recalled', isCurrent);
      if (isSelected) selected = id;
    }
    const fold = (list: TracePoint[], kind: 'prefix' | 'tail'): void => {
      if (!list.length) return;
      const id = `fold:${root.id}:${kind}`, name = `${list.length} ${kind === 'prefix' ? 'earlier observations' : 'more observations'}`;
      records.set(id, { ...root, id, kind: 'expression', name, value: undefined, status: 'folded', parent: root.id, replay: undefined, templateContext: [] });
      entries.set(id, { run: trace.run, item: root }); decorations.set(id, { origin: 'folded', depth: undefined, current: false, folded: list.length });
      this.folds.set(id, kind); folded += list.length;
    };
    fold(hiddenPrefix, 'prefix'); fold(hiddenTail, 'tail');
    let stopId: string | undefined;
    if (cursor?.paused && !frontier && !atRoot && cursor.at?.digest) {
      const id = `cursor:${root.id}`, location = { ...cursor.at, digest: cursor.at.digest };
      records.set(id, { ...root, id, kind: 'expression', name: 'Current breakpoint', value: undefined, status: 'paused', parent: root.id,
        location, requiredAt: undefined, replay: undefined, templateContext: [], depth: cursor.depth });
      entries.set(id, { run: trace.run, item: root }); decorations.set(id, { origin: 'cursor', depth: cursor.depth, current: true, folded: 0 });
      stopId = id; if (selected === root.id) selected = id;
    }
    // A folded ancestor is represented explicitly, rather than leaving its
    // descendants disconnected or inventing an unexecuted caller.
    for (const [id, item] of records) if (id !== root.id && item.parent !== root.id && !records.has(item.parent))
      records.set(id, { ...item, parent: hiddenPrefix.length ? `fold:${root.id}:prefix` : hiddenTail.length ? `fold:${root.id}:tail` : root.id });
    const currentId = frontier && ids.get(frontier);
    const chosen = records.get(selected) ?? root;
    return { run: { ...trace.run, records }, selected: chosen, entries, decorations, comparison, observed, recalled, folded,
      current: cursor?.paused ? currentId ?? stopId ?? (atRoot ? root.id : undefined) : undefined,
      depth: cursor?.paused ? cursor.depth ?? cursorPoint?.item.depth : undefined };
  }
}
