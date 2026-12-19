import type { EvaluationGraphCommand } from "../src/protocol/evaluationGraph.js";
import type { MemoryCommand, DisassemblyCommand } from '../src/protocol/webview.js';

interface WebviewApi {
  postMessage(message: MemoryCommand | DisassemblyCommand | EvaluationGraphCommand): void;
  getState(): unknown;
  setState(state: unknown): void;
}
declare global { function acquireVsCodeApi(): WebviewApi }

export function requiredElement<T extends HTMLElement>(id: string, elementType: { new(): T }): T {
  const value = document.getElementById(id);
  if (!(value instanceof elementType)) throw new Error(`Missing or invalid webview element: ${id}`);
  return value;
}
