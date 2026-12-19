import type { Observation, ReplayTarget, SourceLocation, SourceRange, StopInfo, InspectionCapabilities } from './types.js';

export const VERSION = 1;
export const EVENTS = Object.freeze({ run: 'clangConstexpr/run', observations: 'clangConstexpr/observations' });
export const REQUESTS = Object.freeze({ memory: 'clangConstexpr/memory', bytecode: 'clangConstexpr/bytecode',
  setStackValue: 'clangConstexpr/setStackValue', setStepGranularity: 'clangConstexpr/setStepGranularity' });
export const keyPath = (value: string): string => value;
export function object(value: unknown): value is Record<string, unknown> {
  return typeof value === 'object' && value !== null && !Array.isArray(value);
}
export const integer = (value: unknown): value is number => typeof value === 'number' && Number.isSafeInteger(value);
export const positive = (value: unknown): value is number => integer(value) && value > 0;
export const text = (value: unknown): string | undefined => typeof value === 'string' ? value : undefined;
export const number = (value: unknown): number | undefined => integer(value) ? value : undefined;
export const boolean = (value: unknown): boolean | undefined => typeof value === 'boolean' ? value : undefined;

export function sourceRange(value: unknown): SourceRange | undefined {
  if (!object(value) || !object(value.source) || typeof value.source.path !== 'string' || !value.source.path ||
      !positive(value.line) || !positive(value.column) || !positive(value.endLine) || !positive(value.endColumn) ||
      value.endLine < value.line || (value.endLine === value.line && value.endColumn < value.column)) return undefined;
  const at: SourceRange = { source: { path: value.source.path }, line: value.line, column: value.column,
    endLine: value.endLine, endColumn: value.endColumn };
  if (typeof value.digest === 'string' && /^[a-f0-9]{64}$/.test(value.digest)) at.digest = value.digest;
  return at;
}
export function location(value: unknown): SourceLocation | undefined {
  const at = sourceRange(value);
  if (!at || !object(value) || typeof value.digest !== 'string' || !/^[a-f0-9]{64}$/.test(value.digest)) return undefined;
  return { ...at, digest: value.digest };
}
export function replay(value: unknown): ReplayTarget | undefined {
  if (!object(value) || !positive(value.evaluation) || !integer(value.instruction) || value.instruction < -1 ||
      typeof value.location !== 'string' || typeof value.group !== 'string' ||
      value.location.length > 16384 || value.group.length > 32768) return undefined;
  return { evaluation: value.evaluation, instruction: value.instruction, location: value.location, group: value.group };
}
export function record(value: unknown): Observation | undefined {
  if (!object(value) || typeof value.id !== 'string' || !value.id || value.id.length > 128 ||
      (value.kind !== 'evaluation' && value.kind !== 'expression' && value.kind !== 'templateInstantiation') ||
      typeof value.name !== 'string' || typeof value.status !== 'string') return undefined;
  const at = location(value.location), requiredAt = location(value.requiredAt);
  if (!at && !requiredAt) return undefined;
  const templateContext: Observation['templateContext'] = [];
  if (Array.isArray(value.templateContext)) {
    for (const frame of value.templateContext.slice(0, 128)) {
      if (!object(frame) || typeof frame.name !== 'string') continue;
      const at = location(frame.location);
      if (at) templateContext.push({ name: frame.name, location: at });
    }
  }
  return { id: value.id, kind: value.kind, name: value.name, status: value.status,
    location: at, requiredAt, parent: text(value.parent) ?? '',
    evaluation: positive(value.evaluation) ? value.evaluation : undefined,
    value: text(value.value), preparatory: value.preparatory === true,
    mode: text(value.mode), reuse: value.reuse === 'constantExprResult' ? value.reuse : undefined,
    valueRole: value.valueRole === 'returned' || value.valueRole === 'cached' ? value.valueRole : undefined,
    evaluationKind: text(value.evaluationKind), replay: replay(value.replay), instruction: number(value.instruction),
    depth: integer(value.depth) && value.depth >= 0 ? value.depth : undefined, bytecodeInstructions: number(value.bytecodeInstructions), templateContext };
}
export function contains(at: SourceRange | undefined, line: number, column: number): boolean {
  return !!at && line >= at.line && line <= at.endLine && (line !== at.line || column >= at.column) &&
    (line !== at.endLine || column < at.endColumn ||
      (at.line === at.endLine && at.column === at.endColumn && column === at.column));
}
export function stopInfo(value: unknown): StopInfo {
  if (!object(value)) return {};
  const result: StopInfo = {};
  if (positive(value.threadId)) result.threadId = value.threadId;
  if (typeof value.clangConstexprStopId === 'string') result.clangConstexprStopId = value.clangConstexprStopId;
  if (typeof value.clangConstexprRunId === 'string') result.clangConstexprRunId = value.clangConstexprRunId;
  const at = sourceRange(value.clangConstexprLocation), root = sourceRange(value.clangConstexprEvaluationRoot);
  if (at) result.clangConstexprLocation = at;
  if (root) result.clangConstexprEvaluationRoot = root;
  return result;
}
export function capabilities(value: unknown): InspectionCapabilities {
  if (!object(value)) return {};
  const result: InspectionCapabilities = {};
  if (integer(value.version)) result.version = value.version;
  if (integer(value.memoryVersion)) result.memoryVersion = value.memoryVersion;
  if (typeof value.bytecode === 'boolean') result.bytecode = value.bytecode;
  if (typeof value.observations === 'boolean') result.observations = value.observations;
  if (typeof value.replay === 'string') result.replay = value.replay;
  return result;
}
