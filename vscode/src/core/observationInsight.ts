import type { EvaluationEntry, EvaluationRun } from './evaluationStore.js';
import type { Observation } from '../protocol/types.js';

// Truncate presentation only. Accepted protocol records retain complete values.
export function displayText(value: string, limit = 512): string {
  const compact = value.slice(0, limit).replace(/\s+/g, ' ');
  return value.length > limit ? `${compact}…` : compact;
}

export function evaluationPurpose(item: Observation): string {
  if (item.kind === 'templateInstantiation') return 'Clang instantiated a template';
  if (item.reuse === 'constantExprResult') return 'The interpreter observed a stored ConstantExpr result';
  if (item.kind === 'expression') return item.valueRole === 'cached' ? 'A cached expression result was observed'
    : item.valueRole === 'returned' ? 'The expression returned a value' : 'The interpreter observed this expression';
  if (item.evaluationKind === 'destruction') return 'Clang checked constant destruction';
  if (item.evaluationKind === 'initializer') return 'Clang evaluated an initializer';
  switch (item.mode) {
    case 'fold': return 'Clang performed preparatory folding';
    case 'potential': return 'Clang checked whether the expression could be constant';
    case 'unevaluated': return 'Clang evaluated in an unevaluated context';
    case 'ignoreSideEffects': return 'Clang evaluated while ignoring side effects';
    default: return 'Clang checked a constant expression';
  }
}
export function runNotes(run: EvaluationRun): string[] {
  const notes: string[] = [];
  if (run.modified) notes.push('This run contains debugger edits; its recorded results cannot be replayed as an unmodified run.');
  if (run.phase === 'incomplete' || run.phase === 'interrupted') notes.push(`The compilation is ${run.phase}; recorded activity is partial.`);
  if (run.truncated) {
    const reasons = Object.entries(run.truncation).filter(([, reached]) => reached).map(([reason]) =>
      reason === 'retainedBytes' ? 'retained result byte limit' : reason === 'batchBytes' ? 'pending result batch byte limit' : reason);
    notes.push(`Observation limits omitted activity${reasons.length ? ` (${reasons.join(', ')})` : ''}.`);
  }
  if (run.historyTruncated) notes.push('The backward-execution history limit was reached.');
  if (!run.sources.length) notes.push('The final source manifest is unavailable; only observed source digests can be checked.');
  return notes;
}
export function observationInsight(entry: EvaluationEntry, lineage: Observation[]): string {
  const { item, run } = entry;
  const root = lineage.filter((candidate) => candidate.kind === 'evaluation').at(-1) ?? item;
  const result = item.value === undefined ? 'No result value was recorded.' : `Recorded result: ${displayText(item.value, 2048)}.`;
  const why = root.id === item.id ? '' : ` Requested within ${displayText(root.name)}: ${evaluationPurpose(root).toLowerCase()}.`;
  return `${evaluationPurpose(item)} (${item.status}). ${result}${why} ${runNotes(run).join(' ')}`.trim();
}

export function replaySources(run: EvaluationRun, fileKey: (file: string) => string): ReadonlyMap<string, string> {
  const expected = new Map<string, string>();
  const add = (file: string, digest: string): void => {
    const key = fileKey(file), old = expected.get(key);
    if (old !== undefined && old !== digest) throw new Error(`Conflicting recorded source digests: ${file}.`);
    expected.set(key, digest);
  };
  for (const source of run.sources) add(source.path, source.digest);
  for (const item of run.records.values()) for (const at of [item.location, item.requiredAt]) if (at) add(at.source.path, at.digest);
  return expected;
}

export interface EvaluationRequirement { summary: string; detail: string }
export function evaluationRequirement(item: Observation, lineage: readonly Observation[]): EvaluationRequirement {
  const root = lineage.find((candidate) => candidate.kind === 'evaluation') ?? item;
  const contextOwner = [root, ...lineage].find((candidate) => candidate.templateContext.length > 0);
  const context = contextOwner?.templateContext.at(-1);
  const template = lineage.find((candidate) => candidate.kind === 'templateInstantiation' && candidate.id !== item.id);
  if (item.kind === 'templateInstantiation') {
    const enclosing = contextOwner?.templateContext.filter((candidate) => candidate.name !== item.name).at(-1)?.name ?? template?.name;
    return { summary: `Clang instantiated ${displayText(item.name, 160)}${enclosing ? ` while instantiating ${displayText(enclosing, 160)}` : ''}.`,
      detail: 'The requesting source location identifies the recorded use site. Template context is separate from the live interpreter stack.' };
  }
  if (context || template) {
    const name = context?.name ?? template?.name ?? '';
    return { summary: root.mode === 'fold' ? `Clang attempted folding while instantiating ${displayText(name, 160)}.`
      : `Instantiating ${displayText(name, 160)} requested this evaluation.`,
    detail: 'The recorded template synthesis context identifies the requesting instantiation. Follow its source to the use site.' };
  }
  if (root.evaluationKind === 'initializer') return { summary: `Computing the constant initializer: ${displayText(root.name, 160)}`,
    detail: 'The compiler recorded an initializer evaluation. Follow its source to the evaluated initializer.' };
  if (root.evaluationKind === 'destruction') return { summary: `Checking constant destruction: ${displayText(root.name, 160)}`,
    detail: 'The compiler recorded a constant-destruction check for this root.' };
  if (root.kind === 'templateInstantiation' || root.evaluationKind === 'templateInstantiation') return {
    summary: `Requested during template instantiation: ${displayText(root.name, 160)}`,
    detail: 'The specific requesting template name was not retained.' };
  if (root.mode === 'fold') return { summary: 'Clang attempted preparatory constant folding.',
    detail: 'This is an attempted fold, not evidence of a language requirement or a reused cached result.' };
  if (root.mode === 'potential') return { summary: 'Checking whether this can be a constant expression.',
    detail: 'The compiler recorded a suitability check, rather than a required constant result.' };
  return { summary: 'The specific requesting construct was not recorded.',
    detail: 'This root records constant evaluation, but no template, initializer or destruction context explains why it was requested.' };
}
