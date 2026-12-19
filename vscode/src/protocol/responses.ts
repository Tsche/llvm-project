import { object, positive, integer, text, number, boolean, sourceRange } from './inspection.js';
import type { MemorySnapshot, MemoryObject, MemoryPointer, BytecodeListing, Opcode, OpcodeResult } from './types.js';

export function memorySnapshot(body: unknown): MemorySnapshot {
  if (!object(body) || body.version !== 1 || typeof body.runId !== 'string' || typeof body.stopId !== 'string' ||
      !integer(body.evaluation) || !Array.isArray(body.objects) || !Array.isArray(body.frames))
    throw new Error('Unsupported memory snapshot');
  const frames: MemorySnapshot['frames'] = [];
  for (const frame of body.frames.slice(0, 2048)) {
    if (object(frame) && positive(frame.id) && typeof frame.name === 'string') frames.push({ id: frame.id, name: frame.name });
  }
  const objects: MemoryObject[] = [], ids = new Set<string>();
  for (const raw of body.objects.slice(0, 2048)) {
    if (!object(raw) || typeof raw.id !== 'string' || ids.has(raw.id) ||
        (raw.kind !== 'local' && raw.kind !== 'argument' && raw.kind !== 'operand' && raw.kind !== 'allocation') ||
        typeof raw.name !== 'string' || typeof raw.type !== 'string' || typeof raw.value !== 'string' ||
        !integer(raw.storageBytes) || raw.storageBytes < 0) continue;
    ids.add(raw.id);
    let pointer: MemoryPointer | undefined;
    if (object(raw.pointer) && (raw.pointer.kind === 'null' || raw.pointer.kind === 'object' || raw.pointer.kind === 'external')) {
      pointer = { kind: raw.pointer.kind };
      if (pointer.kind !== 'null' && typeof raw.pointer.targetId === 'string') pointer.targetId = raw.pointer.targetId;
      if (integer(raw.pointer.offset)) pointer.offset = raw.pointer.offset;
      if (typeof raw.pointer.alive === 'boolean') pointer.alive = raw.pointer.alive;
    }
    objects.push({ id: raw.id, kind: raw.kind, name: raw.name, type: raw.type, value: raw.value,
      alive: raw.alive !== false, initialized: boolean(raw.initialized), frameId: number(raw.frameId),
      index: number(raw.index), writable: raw.kind === 'operand' && integer(raw.index) && raw.index >= 0 && raw.writable === true,
      storageBytes: raw.storageBytes, address: text(raw.address), source: sourceRange(raw.source), pointer,
      data: typeof raw.data === 'string' && raw.data.length <= 172 && /^(?:[A-Za-z0-9+/]{4})*(?:[A-Za-z0-9+/]{2}==|[A-Za-z0-9+/]{3}=)?$/.test(raw.data)
        ? raw.data : undefined, bytesTruncated: raw.bytesTruncated === true });
  }
  return { version: 1, runId: body.runId, stopId: body.stopId, evaluation: body.evaluation, frames, objects,
    scope: text(body.scope), truncated: body.truncated === true || body.objects.length > 2048 || body.frames.length > 2048 };
}
export function bytecodeListing(body: unknown): BytecodeListing {
  if (!object(body) || body.version !== 1 || typeof body.function !== 'string' || !Array.isArray(body.instructions))
    throw new Error('Unsupported bytecode response');
  const instructions: BytecodeListing['instructions'] = [];
  for (const row of body.instructions.slice(0, 4096)) {
    if (!object(row) || !integer(row.offset) || row.offset < 0 || typeof row.text !== 'string')
      throw new Error('Invalid bytecode instruction');
    instructions.push({ offset: row.offset, text: row.text, bytes: text(row.bytes) ?? '', location: sourceRange(row.location) });
  }
  return { version: 1, stopId: text(body.stopId), function: body.function, instructions, truncated: body.truncated === true || body.instructions.length > 4096 };
}
export function opcode(value: unknown): Opcode | undefined {
  if (!object(value) || !integer(value.evaluation) || !integer(value.step) || typeof value.text !== 'string') return undefined;
  const row: Opcode = { evaluation: value.evaluation, step: value.step, text: value.text };
  if (integer(value.depth) && value.depth >= 0) row.depth = value.depth;
  const at = sourceRange(value);
  if (at) Object.assign(row, at);
  if (typeof value.opcode === 'string') row.opcode = value.opcode;
  if (typeof value.bytes === 'string') row.bytes = value.bytes;
  if (integer(value.opcodeByteCount) && value.opcodeByteCount >= 0) row.opcodeByteCount = value.opcodeByteCount;
  if (typeof value.function === 'string') row.function = value.function;
  if (typeof value.debuggerCaused === 'boolean') row.debuggerCaused = value.debuggerCaused;
  if (typeof value.result === 'string') row.result = value.result;
  if (object(value.group) && integer(value.group.id) && typeof value.group.kind === 'string' && typeof value.group.label === 'string')
    row.group = { id: value.group.id, kind: value.group.kind, label: value.group.label };
  if (value.sourceRow === true && typeof value.groupKey === 'string' && integer(value.endStep)) {
    row.sourceRow = true; row.groupKey = value.groupKey; row.endStep = value.endStep;
  }
  return row;
}
export function opcodeResult(value: unknown): OpcodeResult | undefined {
  if (!object(value) || !integer(value.evaluation) || !integer(value.step) || typeof value.value !== 'string') return undefined;
  return { evaluation: value.evaluation, step: value.step, value: value.value };
}
