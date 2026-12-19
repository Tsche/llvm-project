import type { SourceRange, StopInfo } from '../protocol/types.js';

export type FrameValues = ReadonlyMap<string, string>;
export interface LiveSourceRevision { file: string; digest: string; dirty: boolean }

// Each instance belongs to one pause, even if an adapter repeats its wire ID.
export class LiveValueStop {
  private readonly frames = new Map<number, Promise<FrameValues>>();

  frame(frameId: number, load: () => Promise<FrameValues>): Promise<FrameValues> {
    const cached = this.frames.get(frameId);
    if (cached) return cached;
    const pending = load().catch((error: unknown) => {
      if (this.frames.get(frameId) === pending) this.frames.delete(frameId);
      throw error;
    });
    this.frames.set(frameId, pending);
    return pending;
  }

  clear(): void { this.frames.clear(); }
}

interface LiveValueRun {
  id: string | undefined;
  stop: LiveValueStop | undefined;
  sources: Map<string, string | false>;
}

export class LiveValueFrames {
  private readonly runs = new Map<string, LiveValueRun>();

  constructor(private readonly fileKey: (file: string) => string = (file) => file) {}

  started(sessionId: string, sources: readonly LiveSourceRevision[], runId?: string): void {
    this.clearFrames();
    this.runs.set(sessionId, { id: runId, stop: undefined, sources: new Map(sources.map((source) =>
      [this.fileKey(source.file), source.dirty ? false : source.digest])) });
  }

  stopped(sessionId: string, info: StopInfo): void {
    this.clearFrames();
    let run = this.runs.get(sessionId);
    if (!run || (run.id !== undefined && info.clangConstexprRunId !== undefined && run.id !== info.clangConstexprRunId)) {
      // A missed launch/run event cannot establish caller-file source provenance.
      run = { id: info.clangConstexprRunId, stop: undefined, sources: new Map() };
      this.runs.set(sessionId, run);
    }
    run.id ??= info.clangConstexprRunId;
    run.stop = new LiveValueStop();
    this.observeSources(run, [info.clangConstexprLocation, info.clangConstexprEvaluationRoot]);
  }

  continued(sessionId: string): void {
    this.clearFrames();
    const run = this.runs.get(sessionId);
    if (run) run.stop = undefined;
    // Only path/digest provenance survives resume, never frames or VM values.
  }

  invalidated(sessionId: string, runId: string): boolean {
    const run = this.runs.get(sessionId);
    if (!run?.stop || run.id !== runId) return false;
    run.stop.clear(); run.stop = new LiveValueStop();
    return true;
  }

  ended(sessionId: string): void {
    this.runs.get(sessionId)?.stop?.clear();
    this.runs.delete(sessionId);
  }

  current(sessionId: string): LiveValueStop | undefined { return this.runs.get(sessionId)?.stop; }

  matchesSource(sessionId: string, file: string, digest: string): boolean {
    const run = this.runs.get(sessionId);
    return run?.stop !== undefined && run.sources.get(this.fileKey(file)) === digest;
  }

  clear(): void { this.clearFrames(); this.runs.clear(); }

  private observeSources(run: LiveValueRun, locations: readonly (SourceRange | undefined)[]): void {
    const known = new Map<string, string | false>();
    for (const at of locations) {
      if (!at?.digest) continue;
      const key = this.fileKey(at.source.path), previous = known.get(key);
      known.set(key, previous !== undefined && previous !== at.digest ? false : at.digest);
    }
    // Native buffer digests are authoritative over launch-time editor snapshots.
    for (const [file, digest] of known) run.sources.set(file, digest);
  }

  private clearFrames(): void { for (const run of this.runs.values()) run.stop?.clear(); }
}

export function inlineValueText(variables: FrameValues, names: ReadonlySet<string>): string {
  return [...variables].filter(([name]) => names.has(name)).slice(0, 6)
    .map(([name, value]) => `${name} = ${value.replace(/\s+/g, ' ').slice(0, 80)}`).join('  ·  ');
}
