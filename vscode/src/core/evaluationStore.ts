import { VERSION, record, contains, object, text, integer } from '../protocol/inspection.js';
import type { Observation, SourceDigest, RunPhase, LaunchConfiguration, ObservationLimits, TruncationReasons } from '../protocol/types.js';
import { EvaluationTraceIndex } from './evaluationTrace.js';

export interface EvaluationRun {
  id: string;
  translationUnit: string;
  cwd: string | undefined;
  arguments: string[];
  launch: LaunchConfiguration | undefined;
  phase: RunPhase;
  startedAt: number;
  records: Map<string, Observation>;
  sources: SourceDigest[];
  truncated: boolean;
  modified: boolean;
  historyTruncated: boolean;
  limits: ObservationLimits;
  truncation: TruncationReasons;
}
export interface EvaluationEntry { run: EvaluationRun; item: Observation }
interface IndexEntry { run: EvaluationRun; id: string }
interface StoreOptions { maxRuns?: number; maxRecords?: number; maxTotalRecords?: number; fileKey?: (path: string) => string }

function launchConfiguration(value: unknown): LaunchConfiguration | undefined {
  if (!object(value) || typeof value.type !== 'string') return undefined;
  // JSON makes the archive independent of mutable launch objects owned by the host.
  try {
    const copy: unknown = JSON.parse(JSON.stringify(value));
    if (!object(copy)) return undefined;
    return { ...copy, type: value.type, request: text(copy.request) ?? 'launch', name: text(copy.name) ?? 'Debug constexpr' };
  } catch { return undefined; }
}
function phase(value: unknown): RunPhase | undefined {
  switch (value) {
    case 'running': case 'completed': case 'incomplete': case 'rewound': case 'interrupted': return value;
    default: return undefined;
  }
}
function metadata(run: EvaluationRun, body: Record<string, unknown>): void {
  if (object(body.limits)) {
    for (const key of ['roots', 'records', 'updates', 'instructionAssociations', 'retainedBytes', 'batchBytes'] as const) {
      const value = body.limits[key];
      if (integer(value) && value >= 0) run.limits[key] = value;
    }
  }
  if (object(body.truncation)) {
    for (const key of ['records', 'updates', 'instructionAssociations', 'roots', 'retainedBytes', 'batchBytes'] as const) {
      if (body.truncation[key] === true) run.truncation[key] = true;
    }
  }
  run.truncated ||= body.truncated === true || Object.values(run.truncation).some(Boolean);
}

// No editor dependency. Index entries always refer to records still retained in a run.
export class EvaluationStore {
  readonly runs = new Map<string, EvaluationRun>();
  readonly traces: EvaluationTraceIndex;
  private readonly byFile = new Map<string, Map<string, IndexEntry>>();
  private readonly fileKey: (path: string) => string;
  private readonly maxRuns: number;
  private readonly maxRecords: number;
  private readonly maxTotalRecords: number;

  constructor({ maxRuns = 20, maxRecords = 50000, maxTotalRecords = 100000, fileKey = (value) => value }: StoreOptions = {}) {
    for (const limit of [maxRuns, maxRecords, maxTotalRecords]) {
      if (!Number.isSafeInteger(limit) || limit < 1) throw new Error('Retention limits must be positive integers');
    }
    this.fileKey = fileKey;
    this.traces = new EvaluationTraceIndex(fileKey);
    this.maxRuns = maxRuns;
    this.maxRecords = Math.min(maxRecords, maxTotalRecords);
    this.maxTotalRecords = maxTotalRecords;
  }
  begin(body: unknown, launch?: unknown): boolean {
    if (!object(body) || body.version !== VERSION || typeof body.runId !== 'string' || !body.runId ||
        typeof body.translationUnit !== 'string' || !body.translationUnit) return false;
    // Replacing a pass also replaces its insertion order and source index.
    this.runs.delete(body.runId); this.traces.remove(body.runId);
    this.runs.set(body.runId, { id: body.runId, translationUnit: this.fileKey(body.translationUnit),
      cwd: text(body.cwd), arguments: Array.isArray(body.arguments) ? body.arguments.filter((arg): arg is string => typeof arg === 'string') : [],
      launch: launchConfiguration(launch), phase: 'running', startedAt: Date.now(), records: new Map(), sources: [],
      truncated: false, modified: false, historyTruncated: false, limits: {}, truncation: {} });
    const started = this.runs.get(body.runId); if (started) this.traces.begin(started);
    while (this.runs.size > this.maxRuns) {
      const first = this.runs.keys().next();
      if (first.done) break;
      this.runs.delete(first.value); this.traces.remove(first.value);
    }
    this.reindex();
    return true;
  }
  finish(body: unknown): boolean {
    if (!object(body) || body.version !== VERSION || typeof body.runId !== 'string') return false;
    const run = this.runs.get(body.runId);
    const nextPhase = phase(body.phase);
    if (!run || (!nextPhase && body.phase !== 'modified')) return false;
    if (nextPhase) run.phase = nextPhase;
    run.modified ||= body.modified === true || body.phase === 'modified';
    // A modification notification has no manifest; retain an already received one.
    if (Array.isArray(body.sources)) {
      run.sources = body.sources.flatMap((source: unknown): SourceDigest[] => object(source) && typeof source.path === 'string' &&
        typeof source.digest === 'string' && /^[a-f0-9]{64}$/.test(source.digest) ? [{ path: source.path, digest: source.digest }] : []);
    }
    metadata(run, body);
    run.historyTruncated ||= body.historyTruncated === true;
    return true;
  }
  append(body: unknown): boolean {
    if (!object(body) || body.version !== VERSION || typeof body.runId !== 'string' || !Array.isArray(body.records)) return false;
    const run = this.runs.get(body.runId);
    if (!run) return false;
    for (const raw of body.records) {
      const accepted = record(raw);
      if (!accepted) continue;
      const old = run.records.get(accepted.id);
      if (!old && run.records.size >= this.maxRecords) { run.truncated = true; continue; }
      if (old) this.index(run, old, false);
      run.records.set(accepted.id, accepted);
      this.traces.upsert(run, accepted, old);
      this.index(run, accepted, true);
    }
    metadata(run, body);
    let total = [...this.runs.values()].reduce((sum, entry) => sum + entry.records.size, 0);
    let evicted = false;
    while (total > this.maxTotalRecords) {
      const oldest = [...this.runs.values()].find((entry) => entry !== run);
      if (!oldest) break;
      this.runs.delete(oldest.id); this.traces.remove(oldest.id); total -= oldest.records.size; evicted = true;
    }
    if (evicted) this.reindex();
    return true;
  }
  private index(run: EvaluationRun, item: Observation, add: boolean): void {
    for (const at of [item.location, item.requiredAt]) {
      if (!at) continue;
      const file = this.fileKey(at.source.path), key = `${run.id}\0${item.id}`;
      let entries = this.byFile.get(file);
      if (add) {
        if (!entries) this.byFile.set(file, entries = new Map());
        entries.set(key, { run, id: item.id });
      } else if (entries) {
        entries.delete(key);
        if (!entries.size) this.byFile.delete(file);
      }
    }
  }
  reindex(): void {
    this.byFile.clear();
    for (const run of this.runs.values()) for (const item of run.records.values()) this.index(run, item, true);
  }
  at(file: string, line: number, column: number): EvaluationEntry[] {
    return this.inFile(file).filter(({ item }) => [item.location, item.requiredAt].some((at) => at &&
      this.fileKey(at.source.path) === this.fileKey(file) && contains(at, line, column)));
  }
  inFile(file: string): EvaluationEntry[] {
    const result: EvaluationEntry[] = [];
    for (const { run, id } of this.byFile.get(this.fileKey(file))?.values() ?? []) {
      const item = run.records.get(id);
      if (item) result.push({ run, item });
    }
    return result;
  }
  get(runId: string, id: string): EvaluationEntry | undefined {
    const run = this.runs.get(runId), item = run?.records.get(id);
    return run && item ? { run, item } : undefined;
  }
  lineage(runId: string, id: string): Observation[] {
    const run = this.runs.get(runId), result: Observation[] = [], visited = new Set<string>();
    if (!run) return result;
    let item = run.records.get(id);
    while (item && !visited.has(item.id)) {
      visited.add(item.id); result.push(item); item = run.records.get(item.parent);
    }
    return result;
  }
  snapshot() {
    return { version: VERSION, runs: [...this.runs.values()].map((run) => ({ ...run, records: [...run.records.values()] })) };
  }
  restore(snapshot: unknown): void {
    if (!object(snapshot) || snapshot.version !== VERSION || !Array.isArray(snapshot.runs)) return;
    for (const raw of snapshot.runs.slice(-this.maxRuns)) {
      if (!object(raw) || typeof raw.id !== 'string' || this.runs.has(raw.id) ||
          !this.begin({ ...raw, version: VERSION, runId: raw.id }, raw.launch)) continue;
      this.append({ ...raw, version: VERSION, runId: raw.id });
      const run = this.runs.get(raw.id);
      if (run && typeof raw.startedAt === 'number' && Number.isFinite(raw.startedAt)) run.startedAt = raw.startedAt;
      this.finish({ ...raw, version: VERSION, runId: raw.id,
        phase: raw.phase === 'running' ? 'interrupted' : phase(raw.phase) ?? 'incomplete' });
    }
  }
  clear(): void { this.runs.clear(); this.byFile.clear(); this.traces.clear(); }
}
