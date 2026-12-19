import { object } from './inspection.js';
import { opcode, opcodeResult, memorySnapshot } from './responses.js';
import type { Granularity, DisplayStyle, Opcode, OpcodeResult, MemoryModel } from './types.js';

export type MemoryCommand = { command: 'ready' } | { command: 'bytes'; enabled: boolean }
  | { command: 'reveal' | 'editStack'; id: string; stopId: string };
export type DisassemblyCommand = { command: 'ready' | 'clearOpcodeHover' }
  | { command: 'setGranularity'; granularity: Granularity }
  | { command: 'setDisplay'; display: DisplayStyle }
  | { command: 'hoverOpcode'; opcode: Opcode };
export interface MemoryStateMessage {
  type: 'state'; model: MemoryModel | undefined; stopped: boolean; ended: boolean; includeBytes: boolean; error: string | undefined;
}
export type DisassemblyMessage = { type: 'status'; context: string; paused: boolean; cursorKey: string | undefined } | {
  type: 'state' | 'append'; context: string; paused: boolean; cursorKey: string | undefined; opcodes: Opcode[]; results: OpcodeResult[];
  removeKeys: string[]; removeGroups: string[]; granularity: Granularity; displayStyle: DisplayStyle;
};
export function memoryCommand(value: unknown): MemoryCommand | undefined {
  if (!object(value)) return undefined;
  if (value.command === 'ready') return { command: 'ready' };
  if (value.command === 'bytes' && typeof value.enabled === 'boolean') return { command: 'bytes', enabled: value.enabled };
  if ((value.command === 'reveal' || value.command === 'editStack') && typeof value.id === 'string' && typeof value.stopId === 'string')
    return { command: value.command, id: value.id, stopId: value.stopId };
  return undefined;
}
export function disassemblyCommand(value: unknown): DisassemblyCommand | undefined {
  if (!object(value)) return undefined;
  if (value.command === 'ready' || value.command === 'clearOpcodeHover') return { command: value.command };
  if (value.command === 'setGranularity' && (value.granularity === 'expression' || value.granularity === 'opcode'))
    return { command: value.command, granularity: value.granularity };
  if (value.command === 'setDisplay' && (value.display === 'logical' || value.display === 'bytecode'))
    return { command: value.command, display: value.display };
  if (value.command === 'hoverOpcode') {
    const row = opcode(value.opcode);
    if (row) return { command: value.command, opcode: row };
  }
  return undefined;
}
export function disassemblyMessage(value: unknown): DisassemblyMessage | undefined {
  if (!object(value) || typeof value.paused !== 'boolean') return undefined;
  if (value.type === 'status') return { type: value.type, context: typeof value.context === 'string' ? value.context : '', paused: value.paused, cursorKey: typeof value.cursorKey === 'string' ? value.cursorKey : undefined };
  if ((value.type !== 'state' && value.type !== 'append') || !Array.isArray(value.opcodes) ||
      (value.granularity !== 'expression' && value.granularity !== 'opcode') ||
      (value.displayStyle !== 'logical' && value.displayStyle !== 'bytecode')) return undefined;
  const strings = (raw: unknown): string[] => Array.isArray(raw) ? raw.filter((item): item is string => typeof item === 'string') : [];
  return { type: value.type, context: typeof value.context === 'string' ? value.context : '', paused: value.paused, cursorKey: typeof value.cursorKey === 'string' ? value.cursorKey : undefined, granularity: value.granularity, displayStyle: value.displayStyle,
    opcodes: value.opcodes.flatMap((raw: unknown) => { const row = opcode(raw); return row ? [row] : []; }),
    results: Array.isArray(value.results) ? value.results.flatMap((raw: unknown) => { const row = opcodeResult(raw); return row ? [row] : []; }) : [],
    removeKeys: strings(value.removeKeys), removeGroups: strings(value.removeGroups) };
}

// Host messages are external inputs too. Validate the normalized display fields
// rather than importing a Node-backed model into the browser.
export function memoryStateMessage(value: unknown): MemoryStateMessage | undefined {
  if (!object(value) || value.type !== 'state' || typeof value.stopped !== 'boolean' ||
      typeof value.ended !== 'boolean' || typeof value.includeBytes !== 'boolean') return undefined;
  let model: MemoryModel | undefined;
  if (value.stopped && value.model !== undefined) {
    try {
      const snapshot = memorySnapshot(value.model);
      if (!object(value.model) || !Array.isArray(value.model.objects)) return undefined;
      const display = new Map<string, Record<string, unknown>>();
      for (const item of value.model.objects) if (object(item) && typeof item.id === 'string') display.set(item.id, item);
      const objects = snapshot.objects.map((item) => {
        const raw = display.get(item.id);
        const bytes = raw && Array.isArray(raw.bytes)
          ? raw.bytes.filter((byte): byte is string => typeof byte === 'string' && /^[a-f0-9]{2}$/.test(byte)).slice(0, 128) : [];
        if (item.pointer && raw && object(raw.pointer) && typeof raw.pointer.targetName === 'string')
          item.pointer.targetName = raw.pointer.targetName;
        return { ...item, bytes, changed: raw?.changed === true };
      });
      model = { ...snapshot, objects, changedCount: objects.filter((item) => item.changed).length,
        evaluationChanged: value.model.evaluationChanged === true };
    } catch { return undefined; }
  }
  return { type: 'state', stopped: value.stopped, ended: value.ended, includeBytes: value.includeBytes,
    error: typeof value.error === 'string' ? value.error : undefined, model };
}
