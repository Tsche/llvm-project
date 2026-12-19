import { object, integer } from '../../protocol/inspection.js';

export interface Logger { info(message: string): void; error(message: string): void; show(): void }
export interface ClientSession {
  id: string;
  type: string;
  configuration: Readonly<Record<string, unknown>>;
  customRequest(command: string, args?: unknown): Thenable<unknown>;
}

// activeStackItem was added after the minimum VS Code API. Use it only when the
// running host supplies a frame; older hosts use the adapter's top frame.
export function selectedFrame(debug: unknown, sessionId: string): number | undefined {
  if (!object(debug) || !object(debug.activeStackItem)) return undefined;
  const selected = debug.activeStackItem;
  return object(selected.session) && selected.session.id === sessionId && integer(selected.frameId) ? selected.frameId : undefined;
}
