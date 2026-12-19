import { requiredElement } from '../common.js';
import { object } from '../../src/protocol/inspection.js';
import { disassemblyMessage } from '../../src/protocol/webview.js';
import type { Opcode, OpcodeResult, Granularity, DisplayStyle } from '../../src/protocol/types.js';
const vscode = acquireVsCodeApi();
const content = requiredElement("content", HTMLTableSectionElement);
const empty = requiredElement("empty", HTMLElement);
let queue: Opcode[] = [];
let scheduled = false;
let cursor: Element | undefined;
let paused = false;
let cursorKey: string | undefined;
let displayStyle: DisplayStyle = "logical";
const rowByGroup = new Map<string, HTMLTableRowElement>();
const pendingResults = new Map<string, string>();
const rowByKey = new Map<string, HTMLTableRowElement>();

function key(opcode: Pick<Opcode, "evaluation" | "step">) { return `${opcode.evaluation}:${opcode.step}`; }
function setMode(mode: Granularity) {
  for (const name of ["expression", "opcode"] as const)
    requiredElement(name, HTMLElement).classList.toggle("selected", name === mode);
}
function setDisplay(display: DisplayStyle) {
  for (const name of ["logical", "bytecode"] as const)
    requiredElement(name, HTMLElement).classList.toggle("selected", name === display);
}
function reset() {
  queue = []; content.replaceChildren(); empty.hidden = false;
  rowByKey.clear(); rowByGroup.clear(); pendingResults.clear(); cursor = undefined;
}
function makeRow(opcode: Opcode) {
  const group = opcode.group?.id ?? -1;
  const row = document.createElement("tr");
  row.dataset.key = key(opcode);
  if (opcode.sourceRow && opcode.groupKey) row.dataset.groupKey = opcode.groupKey;
  row.className = `${Math.abs(group) % 2 ? "shade-b" : "shade-a"}${opcode.debuggerCaused ? " debugger" : ""}`;
  row.title = `${opcode.debuggerCaused ? "Debugger evaluation · " : ""}${opcode.group?.label || "<unmapped expression>"}${opcode.function ? ` · ${opcode.function}` : ""}`;
  row.onmouseenter = () => vscode.postMessage({ command: "hoverOpcode", opcode });
  row.onmouseleave = () => vscode.postMessage({ command: "clearOpcodeHover" });
  const evaluation = row.insertCell(); evaluation.className = "evaluation"; evaluation.textContent = String(opcode.evaluation);
  const step = row.insertCell(); step.className = "step";
  step.textContent = opcode.endStep !== undefined && opcode.endStep !== opcode.step
    ? `${opcode.step}–${opcode.endStep}` : String(opcode.step);
  const instruction = row.insertCell();
  const decoded = document.createElement("div"); decoded.className = "decoded";
  const mnemonic = document.createElement("span"); mnemonic.className = "mnemonic"; mnemonic.textContent = opcode.opcode || "";
  const operands = document.createElement("span"); operands.className = "operands";
  operands.textContent = opcode.sourceRow ? opcode.text || ""
    : (opcode.text || "").slice((opcode.opcode || "").length).trim();
  decoded.append(mnemonic, operands);
  const bytes = document.createElement("div"); bytes.className = "bytes-line";
  const parts = (opcode.bytes || "").split(/\s+/).filter(Boolean);
  const opcodeCount = opcode.opcodeByteCount ?? 4;
  const op = document.createElement("span"); op.className = "opcode-bytes"; op.textContent = parts.slice(0, opcodeCount).join(" ");
  const args = document.createElement("span"); args.className = "operand-bytes"; args.textContent = (parts.length > opcodeCount ? " " : "") + parts.slice(opcodeCount).join(" ");
  bytes.append(op, args); instruction.append(decoded, bytes);
  const result = pendingResults.get(key(opcode)) ?? opcode.result;
  const value = row.insertCell(); value.className = "value"; value.textContent = result === undefined ? "" : `= ${result}`;
  return row;
}
function render() {
  scheduled = false;
  const fragment = document.createDocumentFragment();
  for (const opcode of queue.splice(0, 100)) {
    const row = makeRow(opcode);
    const existing = opcode.sourceRow && opcode.groupKey
      ? rowByGroup.get(opcode.groupKey)
      : undefined;
    if (existing) {
      const oldKey = existing.dataset.key;
      if (oldKey) { rowByKey.delete(oldKey); pendingResults.delete(oldKey); }
      existing.replaceWith(row);
    }
    else fragment.append(row);
    rowByKey.set(key(opcode), row);
    if (opcode.sourceRow && opcode.groupKey) rowByGroup.set(opcode.groupKey, row);
  }
  content.append(fragment); empty.hidden = content.rows.length !== 0;
  if (cursor) cursor.classList.remove("cursor");
  cursor = cursorKey ? (displayStyle === "logical" ? rowByGroup.get(cursorKey) : rowByKey.get(cursorKey)) : undefined;
  if (paused) cursor?.classList.add("cursor");
  cursor?.scrollIntoView({ block: "nearest" });
  if (queue.length) schedule();
}
function schedule() { if (!scheduled) { scheduled = true; requestAnimationFrame(render); } }
function applyResults(results: OpcodeResult[]) {
  for (const result of results || []) {
    if (!rowByKey.has(key(result)) && !queue.some((row) => key(row) === key(result))) continue;
    pendingResults.set(key(result), result.value);
    const row = rowByKey.get(key(result));
    const cell = row?.cells[3];
    if (cell) cell.textContent = `= ${result.value}`;
  }
}

for (const mode of ["expression", "opcode"] as const)
  requiredElement(mode, HTMLElement).onclick = () => vscode.postMessage({ command: "setGranularity", granularity: mode });
for (const display of ["logical", "bytecode"] as const)
  requiredElement(display, HTMLElement).onclick = () => vscode.postMessage({ command: "setDisplay", display });
const saved = vscode.getState();
const bytesCheckbox = requiredElement("bytes", HTMLInputElement);
bytesCheckbox.checked = !object(saved) || saved.showBytes !== false;
document.body.classList.toggle("hide-bytes", !bytesCheckbox.checked);
bytesCheckbox.onchange = () => {
  document.body.classList.toggle("hide-bytes", !bytesCheckbox.checked);
  vscode.setState({ showBytes: bytesCheckbox.checked });
};
for (const handle of document.querySelectorAll<HTMLElement>("th .resize")) {
  handle.onpointerdown = (event) => {
    const th = handle.parentElement;
    if (!(th instanceof HTMLTableCellElement)) return;
    const col = document.querySelectorAll("col")[th.cellIndex];
    if (!col) return;
    const startX = event.clientX; const startWidth = th.getBoundingClientRect().width;
    handle.setPointerCapture(event.pointerId);
    handle.onpointermove = (move) => { col.style.width = `${Math.max(48, startWidth + move.clientX - startX)}px`; };
    handle.onpointerup = () => { handle.onpointermove = null; handle.onpointerup = null; };
  };
}
addEventListener("message", (event: MessageEvent<unknown>) => {
  const data = disassemblyMessage(event.data);
  if (!data) return;
  requiredElement("status", HTMLElement).textContent = data.context;
  paused = data.paused; cursorKey = data.cursorKey;
  if (data.type === 'status') {
    cursor?.classList.remove('cursor');
    cursor = cursorKey ? (displayStyle === 'logical' ? rowByGroup.get(cursorKey) : rowByKey.get(cursorKey)) : undefined;
    if (paused) cursor?.classList.add('cursor');
    return;
  }
  displayStyle = data.displayStyle;
  const removed = new Set(data.removeKeys || []), groups = new Set(data.removeGroups || []);
  queue = queue.filter((opcode) => !removed.has(key(opcode)) && !(opcode.groupKey && groups.has(opcode.groupKey)));
  for (const key of removed) { rowByKey.get(key)?.remove(); rowByKey.delete(key); pendingResults.delete(key); }
  for (const group of groups) {
    const row = rowByGroup.get(group);
    if (row) {
      const oldKey = row.dataset.key;
      if (oldKey) { rowByKey.delete(oldKey); pendingResults.delete(oldKey); }
      row.remove();
    }
    rowByGroup.delete(group);
  }
  if (data.type === "state") { reset(); setMode(data.granularity); setDisplay(data.displayStyle); queue.push(...data.opcodes); schedule(); }
  else if (data.type === "append") { setMode(data.granularity); setDisplay(data.displayStyle); queue.push(...data.opcodes); applyResults(data.results); schedule(); }
});
vscode.postMessage({ command: "ready" });
