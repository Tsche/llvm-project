import { VERSION, REQUESTS, object, integer } from './inspection.js';
import { memorySnapshot, bytecodeListing } from './responses.js';
import type { Granularity, MemorySnapshot, BytecodeListing } from './types.js';

export interface RequestMap {
  'clangConstexpr/memory': { version: 1; stopId: string; includeBytes: boolean };
  'clangConstexpr/bytecode': { version: 1; stopId: string; frameId: number };
  'clangConstexpr/setStackValue': { stopId: string; index: number; value: string };
  'clangConstexpr/setStepGranularity': { granularity: Granularity };
  stackTrace: { threadId: number; startFrame: number; levels: number };
  scopes: { frameId: number };
  variables: { variablesReference: number };
}
export interface ResponseMap {
  'clangConstexpr/memory': MemorySnapshot;
  'clangConstexpr/bytecode': BytecodeListing;
  'clangConstexpr/setStackValue': unknown;
  'clangConstexpr/setStepGranularity': unknown;
  stackTrace: { stackFrames: { id: number }[] };
  scopes: { scopes: { name: string; variablesReference: number; presentationHint?: string }[] };
  variables: { variables: { name: string; value: string }[] };
}
export type Request = <K extends keyof RequestMap>(command: K, args: RequestMap[K]) => Promise<unknown>;

// Raw transport replies remain unknown until each response boundary validates them.
export class DebuggerClient {
  constructor(private readonly request: Request) {}

  async memory(stopId: string, includeBytes = false): Promise<ResponseMap['clangConstexpr/memory']> {
    const snapshot = memorySnapshot(await this.request(REQUESTS.memory, { version: VERSION, stopId, includeBytes }));
    if (snapshot.stopId !== stopId) throw new Error('Memory response belongs to another stop');
    return snapshot;
  }
  async bytecode(stopId: string, frameId: number): Promise<ResponseMap['clangConstexpr/bytecode']> {
    const listing = bytecodeListing(await this.request(REQUESTS.bytecode, { version: VERSION, stopId, frameId }));
    if (listing.stopId !== undefined && listing.stopId !== stopId) throw new Error("Bytecode response belongs to another stop");
    return listing;
  }
  setStackValue(stopId: string, index: number, value: string): Promise<unknown> {
    return this.request(REQUESTS.setStackValue, { index, value, stopId });
  }
  setStepGranularity(granularity: Granularity): Promise<unknown> {
    return this.request(REQUESTS.setStepGranularity, { granularity });
  }
  async topFrame(threadId = 1): Promise<number | undefined> {
    const body = await this.request('stackTrace', { threadId, startFrame: 0, levels: 1 });
    if (!object(body) || !Array.isArray(body.stackFrames)) throw new Error('Invalid DAP stackTrace response');
    const first: unknown = body.stackFrames[0];
    if (first === undefined) return undefined;
    if (!object(first) || !integer(first.id)) throw new Error('Invalid DAP frame handle');
    return first.id;
  }
  async frameVariables(frameId: number): Promise<Map<string, string>> {
    const body = await this.request('scopes', { frameId });
    if (!object(body) || !Array.isArray(body.scopes)) throw new Error('Invalid DAP scopes response');
    const scopes: { reference: number; local: boolean }[] = [];
    for (const scope of body.scopes) {
      if (!object(scope) || !integer(scope.variablesReference) || scope.variablesReference <= 0) continue;
      const local = scope.presentationHint === 'locals' || scope.name === 'Locals';
      if (local || scope.presentationHint === 'arguments' || scope.name === 'Arguments')
        scopes.push({ reference: scope.variablesReference, local });
    }
    scopes.sort((left, right) => Number(right.local) - Number(left.local));
    const responses = await Promise.all(scopes.map(async (scope) => ({ scope,
      response: await this.request('variables', { variablesReference: scope.reference }) })));
    const variables = new Map<string, string>(), locals = new Set<string>(), ambiguous = new Set<string>();
    for (const { scope, response } of responses) {
      if (!object(response) || !Array.isArray(response.variables)) throw new Error('Invalid DAP variables response');
      for (const variable of response.variables) {
        if (!object(variable) || typeof variable.name !== 'string' || typeof variable.value !== 'string') continue;
        if (scope.local) {
          // DAP does not identify which same-named local is lexically active.
          // Omit ambiguous names rather than showing an outer slot as the inner one.
          if (locals.has(variable.name)) { ambiguous.add(variable.name); variables.delete(variable.name); }
          locals.add(variable.name);
        }
        if (!ambiguous.has(variable.name) && !variables.has(variable.name)) variables.set(variable.name, variable.value);
      }
    }
    return variables;
  }
}
