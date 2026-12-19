import type { DisplayStyle, Opcode, OpcodeResult, SourceRow } from '../protocol/types.js';

export const opcodeKey = (row: Pick<Opcode, 'evaluation' | 'step'>): string => `${row.evaluation}:${row.step}`;
const groupKey = (row: Opcode): string => `${row.evaluation}:${row.group?.id ?? -1}`;
export interface HistoryDelta {
  opcodes: Opcode[];
  sourceRows: SourceRow[];
  results: OpcodeResult[];
  removeKeys: string[];
  removeGroups: string[];
}

// Compiled listings never enter this buffer. These are bounded recorded
// execution rows; a controller supplies any current-stop marker separately.
export class ExecutionHistory {
  private readonly byKey = new Map<string, Opcode>();
  private readonly byGroup = new Map<string, SourceRow>();
  private opcodes: Opcode[] = [];
  private sourceRows: SourceRow[] = [];

  constructor(private readonly limit = 5000) {
    if (!Number.isSafeInteger(limit) || limit < 1) throw new Error('History limit must be a positive integer');
  }
  clear(): void { this.opcodes = []; this.sourceRows = []; this.byKey.clear(); this.byGroup.clear(); }
  rows(style: DisplayStyle): readonly Opcode[] { return style === 'bytecode' ? this.opcodes : this.sourceRows; }
  latest(): Opcode | undefined { return this.opcodes.at(-1); }
  append(opcodes: Opcode[], results: OpcodeResult[]): HistoryDelta {
    const added: Opcode[] = [];
    for (const raw of opcodes) {
      const key = opcodeKey(raw);
      if (this.byKey.has(key)) continue;
      const row = { ...raw };
      this.byKey.set(key, row); this.opcodes.push(row); added.push(row);
    }
    for (const result of results) {
      const row = this.byKey.get(opcodeKey(result));
      if (row) row.result = result.value;
    }
    const removed = this.opcodes.splice(0, Math.max(0, this.opcodes.length - this.limit));
    for (const row of removed) this.byKey.delete(opcodeKey(row));
    // A single producer batch can exceed the whole retention window. Never
    // emit already-evicted rows after their removals in that same browser delta.
    const retained = added.filter((row) => this.byKey.get(opcodeKey(row)) === row);
    const addedKeys = new Set(retained.map(opcodeKey));
    const lateResults = results.filter((row) => this.byKey.has(opcodeKey(row)) && !addedKeys.has(opcodeKey(row)));
    const changed = new Map<string, SourceRow>();
    for (const opcode of retained) {
      const key = groupKey(opcode);
      let row = this.byGroup.get(key);
      if (!row) {
        row = { ...opcode, groupKey: key, sourceRow: true, opcode: opcode.group?.kind || 'source',
          text: opcode.group?.label || '<unmapped source>', bytes: '', endStep: opcode.step };
        this.sourceRows.push(row); this.byGroup.set(key, row);
      } else {
        row.endStep = opcode.step;
        if (opcode.result !== undefined) row.result = opcode.result;
      }
      changed.set(key, row);
    }
    for (const result of lateResults) {
      const opcode = this.byKey.get(opcodeKey(result));
      if (!opcode) continue;
      const row = this.byGroup.get(groupKey(opcode));
      if (row) { row.result = result.value; changed.set(row.groupKey, row); }
    }
    const removedGroups = this.sourceRows.splice(0, Math.max(0, this.sourceRows.length - this.limit));
    for (const row of removedGroups) this.byGroup.delete(row.groupKey);
    return { opcodes: retained, sourceRows: [...changed.values()].filter((row) => this.byGroup.get(row.groupKey) === row),
      results: lateResults, removeKeys: removed.map(opcodeKey), removeGroups: removedGroups.map((row) => row.groupKey) };
  }
}
