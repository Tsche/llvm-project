import type { EvaluationEntry } from './evaluationStore.js';
import { displayText } from './observationInsight.js';
import type { Observation, SourceLocation } from '../protocol/types.js';
import type { EvaluationGraphNode, EvaluationGraphState } from '../protocol/evaluationGraph.js';

export interface GraphTarget { entry: EvaluationEntry; at: SourceLocation | undefined; context: boolean }
interface Group { item: Observation; count: number; values: Set<string> }
interface ContextBranch { key: string | undefined; children: Map<string, ContextBranch> }
export const GRAPH_NODE_LIMIT = 96;
export const GRAPH_BRANCH_SIZE = 6;
export const observationLocation = (item: Observation): SourceLocation | undefined =>
  item.kind === 'templateInstantiation' ? item.requiredAt ?? item.location : item.location ?? item.requiredAt;
export function sourceLabel(at: SourceLocation | undefined): string {
  if (!at) return '';
  return `${at.source.path.replaceAll('\\', '/').split('/').at(-1) ?? at.source.path}:${at.line}`;
}
export function observationIdentity(item: Observation, fileKey: (file: string) => string): string {
  const at = observationLocation(item);
  return JSON.stringify([item.kind, item.name, item.depth, at ? [fileKey(at.source.path), at.digest, at.line, at.column, at.endLine, at.endColumn] : item.id]);
}
export interface Neighborhood {
  nodes: EvaluationGraphNode[];
  edges: EvaluationGraphState['edges'];
  targets: Map<string, GraphTarget>;
  limited: boolean;
  matches: number;
}

// Group only siblings at the same recorded source revision. This retains the
// occurrence parent relation; it does not resolve memoizations by source name.
export function evaluationNeighborhood(entry: EvaluationEntry, anchor: Observation,
  expanded: ReadonlyMap<string, number>, overview: boolean, query: string, fileKey: (file: string) => string,
  options: { limit?: number; origin?: (id: string) => string; identity?: (item: Observation) => string; rootFirst?: string } = {}): Neighborhood {
  const { run, item: selected } = entry;
  const result: Neighborhood = { nodes: [], edges: [], targets: new Map(), limited: false, matches: 0 };
  const limit = options.limit ?? GRAPH_NODE_LIMIT;
  const groups = new Map<string, Map<string, Group>>();
  const parents = new Set<string>();
  const ancestors: Observation[] = [];
  let current: Observation | undefined = selected;
  while (current && !parents.has(current.id)) {
    ancestors.push(current); parents.add(current.id); current = run.records.get(current.parent);
  }
  const needle = query.trim().toLocaleLowerCase();
  const matches = (item: Observation): boolean => !!needle && [item.name, observationLocation(item)?.source.path ?? '',
    ...item.templateContext.flatMap((context) => [context.name, context.location.source.path])].join('\n').toLocaleLowerCase().includes(needle);
  for (const item of run.records.values()) {
    let siblings = groups.get(item.parent);
    if (!siblings) groups.set(item.parent, siblings = new Map());
    const identity = options.identity?.(item) ?? `${observationIdentity(item, fileKey)}:${options.origin?.(item.id) ?? ''}`, group = siblings.get(identity);
    if (group) { if (group.item.id !== selected.id) group.item = item; ++group.count; if (item.value !== undefined) group.values.add(item.value); }
    else siblings.set(identity, { item, count: 1, values: new Set(item.value === undefined ? [] : [item.value]) });
    if (matches(item)) ++result.matches;
  }
  const visible = new Map<string, EvaluationGraphNode>();
  const add = (item: Observation, group?: Group): EvaluationGraphNode | undefined => {
    const key = `record:${item.id}`, existing = visible.get(key);
    if (existing) return existing;
    if (visible.size >= limit) { result.limited = true; return undefined; }
    const count = group?.count ?? 1, outcomes = group?.values.size ?? 0;
    const node: EvaluationGraphNode = { key, role: item.id === selected.id ? 'focus' : parents.has(item.id) ? 'ancestor' : 'child',
      label: displayText(item.name, 160), value: item.value === undefined ? undefined : displayText(item.value, 512),
      kind: item.kind === 'evaluation' ? 'Evaluation root' : item.kind === 'templateInstantiation' ? 'Template instantiation' : 'Expression',
      status: item.status, detail: count > 1 ? `${count} occurrences${outcomes > 1 ? ` · ${outcomes} distinct results` : ''}` : '',
      source: sourceLabel(observationLocation(item)), selectable: true, reuse: item.reuse === 'constantExprResult',
      children: groups.get(item.id)?.size ?? 0, expanded: false, hiddenChildren: 0, matches: matches(item),
      origin: 'observed', stackDepth: item.depth, current: false, folded: 0 };
    visible.set(key, node); result.targets.set(key, { entry: { run, item }, at: observationLocation(item), context: false });
    return node;
  };
  const path = (item: Observation): void => {
    const visited = new Set<string>();
    let at: Observation | undefined = item;
    while (at && !visited.has(at.id)) {
      visited.add(at.id); if (!add(at)) break; at = run.records.get(at.parent);
    }
  };
  // The selected occurrence and its path have priority under the view cap.
  const first = options.rootFirst && run.records.get(options.rootFirst); if (first) add(first);
  path(selected);
  if (needle) {
    for (const item of run.records.values()) if (matches(item)) path(item);
  } else if (overview) {
    for (const item of run.records.values()) if (!run.records.has(item.parent)) add(item);
  } else path(anchor);

  // Expansions stay in the current canvas as its selection changes. Iterating
  // the map visits newly revealed descendants without rebuilding a flat tree UI.
  for (const [key, node] of visible) {
    const target = result.targets.get(key);
    if (!target) continue;
    const children = [...groups.get(target.entry.item.id)?.values() ?? []];
    const limit = expanded.get(target.entry.item.id) ?? (!needle && overview ? GRAPH_BRANCH_SIZE : 0);
    node.expanded = limit > 0 && children.length > 0;
    if (node.expanded) for (const group of children.slice(0, limit)) add(group.item, group);
    node.hiddenChildren = children.filter((group) => !visible.has(`record:${group.item.id}`)).length;
    node.expanded = node.hiddenChildren < children.length;
  }

  // Use only recorded parent edges whose two endpoints are retained here.
  for (const [key, target] of result.targets) {
    const parent = `record:${target.entry.item.parent}`;
    if (parent !== key && visible.has(parent)) result.edges.push({ from: parent, to: key, label: 'recorded within' });
  }
  // Identical recorded context prefixes can explain several evaluation roots.
  // Share their provenance path, while preserving every actual parent edge and
  // occurrence. A trie avoids copying a whole context stack into every key.
  const contextTree: ContextBranch = { key: undefined, children: new Map() };
  const edgeKeys = new Set(result.edges.map((edge) => JSON.stringify([edge.from, edge.to])));
  const edge = (from: string, to: string, label: string): void => {
    const key = JSON.stringify([from, to]);
    if (!edgeKeys.has(key)) { edgeKeys.add(key); result.edges.push({ from, to, label }); }
  };
  for (const owner of run.records.values()) {
    if (!visible.has(`record:${owner.id}`) || !owner.templateContext.length) continue;
    let previous: string | undefined;
    let branch = contextTree;
    const first = Math.max(0, owner.templateContext.length - (limit - visible.size));
    for (const [index, context] of owner.templateContext.entries()) {
      const at = context.location, identity = JSON.stringify([context.name, fileKey(at.source.path), at.digest, at.line, at.column, at.endLine, at.endColumn]);
      let nested = branch.children.get(identity);
      if (!nested) { nested = { key: undefined, children: new Map() }; branch.children.set(identity, nested); }
      branch = nested;
      if (!branch.key) {
        if (index < first || visible.size >= limit) { result.limited = true; continue; }
        branch.key = `context:${owner.id}:${index}`;
        const key = branch.key;
        visible.set(key, { key, role: 'context', label: displayText(context.name, 160), value: undefined, kind: 'Template context',
          status: '', detail: '', source: sourceLabel(at), selectable: false, children: 0, expanded: false, hiddenChildren: 0, reuse: false,
          matches: !!needle && `${context.name}\n${at.source.path}`.toLocaleLowerCase().includes(needle),
          origin: 'context', stackDepth: undefined, current: false, folded: 0 });
        result.targets.set(key, { entry: { run, item: owner }, at, context: true });
      }
      const key = branch.key;
      if (previous) edge(previous, key, 'enclosing template context');
      previous = key;
    }
    if (previous) edge(previous, `record:${owner.id}`, 'instantiation context');
  }
  result.nodes = [...visible.values()];
  return result;
}
