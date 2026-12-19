import { integer, object } from './inspection.js';

export interface EvaluationGraphNode {
  key: string;
  role: 'ancestor' | 'focus' | 'child' | 'context';
  label: string;
  value: string | undefined;
  kind: string;
  status: string;
  detail: string;
  source: string;
  selectable: boolean;
  children: number;
  hiddenChildren: number;
  expanded: boolean;
  reuse: boolean;
  matches: boolean;
  origin: 'observed' | 'recalled' | 'folded' | 'context' | 'cursor';
  stackDepth: number | undefined;
  current: boolean;
  folded: number;
}
export interface EvaluationGraphState {
  type: 'graph';
  revision: number;
  nodes: EvaluationGraphNode[];
  edges: { from: string; to: string; label: string }[];
  focus: string | undefined;
  purpose: string;
  reason: string;
  reasonDetail: string;
  run: string;
  runDetail: string;
  sourceStatus: string;
  notice: string;
  notes: string[];
  recording: number;
  recordings: number;
  outcomes: number;
  anchor: string | undefined;
  overview: boolean;
  query: string;
  matches: number;
  limited: boolean;
  hasBack: boolean;
  hasRoot: boolean;
  replay: boolean;
  replayReason: string;
  empty: string;
  trace: string;
  following: boolean;
  current: string | undefined;
}
type BareCommand = 'ready' | 'openEditor' | 'debug';
type NavigationCommand = 'previous' | 'next' | 'back' | 'root' | 'overview' | 'focus' | 'follow';
type NodeCommand = 'select' | 'reveal' | 'replay' | 'copy' | 'expand' | 'more';
function stringFields<K extends string>(value: Record<string, unknown>, keys: readonly K[]): value is Record<string, unknown> & Record<K, string> {
  return keys.every((key) => typeof value[key] === 'string');
}
function countFields<K extends string>(value: Record<string, unknown>, keys: readonly K[]): value is Record<string, unknown> & Record<K, number> {
  return keys.every((key) => integer(value[key]) && value[key] >= 0);
}
export type EvaluationGraphCommand = { [K in BareCommand]: { command: K } }[BareCommand]
  | { [K in NavigationCommand]: { command: K; revision: number } }[NavigationCommand]
  | { [K in NodeCommand]: { command: K; revision: number; key: string } }[NodeCommand]
  | { command: 'preview'; revision: number; key: string | undefined }
  | { command: 'search'; revision: number; query: string };
export function evaluationGraphCommand(value: unknown): EvaluationGraphCommand | undefined {
  if (!object(value)) return undefined;
  if (value.command === 'ready' || value.command === 'openEditor' || value.command === 'debug') return { command: value.command };
  if (!integer(value.revision) || value.revision < 0) return undefined;
  if (value.command === 'preview' && (value.key === undefined || typeof value.key === 'string')) return { command: 'preview', revision: value.revision, key: value.key };
  if (value.command === 'previous' || value.command === 'next' || value.command === 'back' || value.command === 'root' ||
      value.command === 'overview' || value.command === 'focus' || value.command === 'follow') return { command: value.command, revision: value.revision };
  if ((value.command === 'select' || value.command === 'reveal' || value.command === 'replay' || value.command === 'copy' || value.command === 'expand' || value.command === 'more') &&
      typeof value.key === 'string') return { command: value.command, revision: value.revision, key: value.key };
  if (value.command === 'search' && typeof value.query === 'string' && value.query.length <= 256) return { command: 'search', revision: value.revision, query: value.query };
  return undefined;
}
export function evaluationGraphState(value: unknown): EvaluationGraphState | undefined {
  if (!object(value) || value.type !== 'graph' || !integer(value.revision) || value.revision < 0 || !Array.isArray(value.nodes) || value.nodes.length > 512 ||
      !Array.isArray(value.edges) || value.edges.length > 1024 || !Array.isArray(value.notes) ||
      !value.notes.every((note: unknown) => typeof note === 'string')) return undefined;
  const nodes: EvaluationGraphNode[] = [];
  for (const raw of value.nodes) {
    if (!object(raw) || typeof raw.key !== 'string' || typeof raw.label !== 'string' || typeof raw.kind !== 'string' ||
        typeof raw.status !== 'string' || typeof raw.detail !== 'string' || typeof raw.source !== 'string' || typeof raw.selectable !== 'boolean' ||
        !integer(raw.children) || raw.children < 0 || !integer(raw.hiddenChildren) || raw.hiddenChildren < 0 ||
        typeof raw.expanded !== 'boolean' || typeof raw.reuse !== 'boolean' || typeof raw.matches !== 'boolean' ||
        typeof raw.current !== 'boolean' || !integer(raw.folded) || raw.folded < 0 ||
        (raw.stackDepth !== undefined && (!integer(raw.stackDepth) || raw.stackDepth < 0)) ||
        (raw.origin !== 'observed' && raw.origin !== 'recalled' && raw.origin !== 'folded' && raw.origin !== 'context' && raw.origin !== 'cursor') ||
        (raw.value !== undefined && typeof raw.value !== 'string') ||
        (raw.role !== 'focus' && raw.role !== 'ancestor' && raw.role !== 'child' && raw.role !== 'context')) return undefined;
    nodes.push({ key: raw.key, label: raw.label, kind: raw.kind, status: raw.status, detail: raw.detail, source: raw.source, value: raw.value,
      children: raw.children, hiddenChildren: raw.hiddenChildren, expanded: raw.expanded, reuse: raw.reuse, matches: raw.matches,
      origin: raw.origin, stackDepth: raw.stackDepth, current: raw.current, folded: raw.folded,
      role: raw.role, selectable: raw.selectable });
  }
  const edges: EvaluationGraphState['edges'] = [];
  const keys = new Set(nodes.map((node) => node.key));
  if (keys.size !== nodes.length) return undefined;
  for (const raw of value.edges) {
    if (!object(raw) || typeof raw.from !== 'string' || typeof raw.to !== 'string' || typeof raw.label !== 'string' ||
        !keys.has(raw.from) || !keys.has(raw.to)) return undefined;
    edges.push({ from: raw.from, to: raw.to, label: raw.label });
  }
  const strings = ['purpose', 'reason', 'reasonDetail', 'run', 'runDetail', 'sourceStatus', 'notice', 'replayReason', 'empty', 'query', 'trace'] as const;
  if (!stringFields(value, strings) || value.query.length > 256) return undefined;
  const numbers = ['recording', 'recordings', 'outcomes', 'matches'] as const;
  if (!countFields(value, numbers)) return undefined;
  if ((value.focus !== undefined && (typeof value.focus !== 'string' || !keys.has(value.focus))) ||
      (value.anchor !== undefined && typeof value.anchor !== 'string') || typeof value.overview !== 'boolean' || typeof value.limited !== 'boolean' ||
      typeof value.following !== 'boolean' || (value.current !== undefined && (typeof value.current !== 'string' || !keys.has(value.current))) ||
      typeof value.hasBack !== 'boolean' || typeof value.hasRoot !== 'boolean' || typeof value.replay !== 'boolean') return undefined;
  return { type: 'graph', revision: value.revision, nodes, edges, focus: typeof value.focus === 'string' ? value.focus : undefined,
    purpose: value.purpose, reason: value.reason, reasonDetail: value.reasonDetail, run: value.run,
    runDetail: value.runDetail, sourceStatus: value.sourceStatus, notice: value.notice, notes: value.notes,
    recording: value.recording, recordings: value.recordings, outcomes: value.outcomes,
    anchor: typeof value.anchor === 'string' ? value.anchor : undefined, overview: value.overview, query: value.query, matches: value.matches, limited: value.limited,
    hasBack: value.hasBack, hasRoot: value.hasRoot, replay: value.replay, replayReason: value.replayReason, empty: value.empty,
    trace: value.trace, following: value.following, current: typeof value.current === 'string' ? value.current : undefined };
}
