import { decodeBase64Bytes } from '../platform/base64.js';
import { memorySnapshot } from '../protocol/responses.js';
import type { MemoryModel, MemoryObject, MemoryDisplayObject } from '../protocol/types.js';

export function normalizeMemory(body: unknown, previous?: MemoryModel): MemoryModel {
  const snapshot = memorySnapshot(body);
  const comparable = previous?.runId === snapshot.runId && previous.evaluation === snapshot.evaluation;
  const oldSlots = new Map((comparable ? previous.objects : []).filter((item) => item.kind !== 'allocation')
    .map((item) => [slot(item), item]));
  const objects: MemoryDisplayObject[] = snapshot.objects.map((raw) => {
    const old = oldSlots.get(slot(raw));
    return { ...raw, pointer: raw.pointer && { ...raw.pointer },
      bytes: (raw.data ? decodeBase64Bytes(raw.data) : []).slice(0, 128).map((byte) => byte.toString(16).padStart(2, '0')),
      changed: Boolean(old && (old.value !== raw.value || old.initialized !== raw.initialized)) };
  });
  const byId = new Map(objects.map((item) => [item.id, item]));
  for (const item of objects) {
    const pointer = item.pointer;
    if (!pointer?.targetId) continue;
    const target = byId.get(pointer.targetId);
    if (target) pointer.targetName = `${target.name} · ${target.type}`;
    else delete pointer.targetId;
  }
  return { ...snapshot, objects, changedCount: objects.filter((item) => item.changed).length,
    evaluationChanged: Boolean(previous && !comparable) };
}
function slot(item: MemoryObject): string {
  return `${item.kind}:${item.frameId ?? ''}:${item.index ?? ''}:${item.name}:${JSON.stringify(item.source ?? {})}`;
}
