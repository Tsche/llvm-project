const vscode = acquireVsCodeApi();
const content = document.getElementById("content");
const empty = document.getElementById("empty");
let queue = [];
let scheduled = false;
let cursor;
const rowByKey = new Map();

function key(opcode) { return `${opcode.evaluation}:${opcode.step}`; }
function setMode(mode) {
  for (const name of ["expression", "opcode"])
    document.getElementById(name).classList.toggle("selected", name === mode);
}
function setDisplay(display) {
  for (const name of ["logical", "bytecode"])
    document.getElementById(name).classList.toggle("selected", name === display);
}
function reset() {
  queue = []; content.replaceChildren(); empty.hidden = false;
  rowByKey.clear(); cursor = undefined;
}
function makeRow(opcode) {
  const group = opcode.group?.id ?? -1;
  const row = document.createElement("tr");
  row.dataset.key = key(opcode);
  if (opcode.sourceRow) row.dataset.groupKey = opcode.groupKey;
  row.className = `${Math.abs(group) % 2 ? "shade-b" : "shade-a"}${opcode.debuggerCaused ? " debugger" : ""}`;
  row.title = `${opcode.debuggerCaused ? "Debugger evaluation · " : ""}${opcode.group?.label || "<unmapped expression>"}${opcode.function ? ` · ${opcode.function}` : ""}`;
  row.onmouseenter = () => vscode.postMessage({ command: "hoverOpcode", opcode });
  row.onmouseleave = () => vscode.postMessage({ command: "clearOpcodeHover" });
  const evaluation = row.insertCell(); evaluation.className = "evaluation"; evaluation.textContent = opcode.evaluation;
  const step = row.insertCell(); step.className = "step";
  step.textContent = opcode.endStep !== undefined && opcode.endStep !== opcode.step
    ? `${opcode.step}–${opcode.endStep}` : opcode.step;
  const instruction = row.insertCell();
  const decoded = document.createElement("div"); decoded.className = "decoded";
  const mnemonic = document.createElement("span"); mnemonic.className = "mnemonic"; mnemonic.textContent = opcode.opcode || "";
  const operands = document.createElement("span"); operands.className = "operands";
  operands.textContent = opcode.sourceRow ? opcode.text || ""
    : (opcode.text || "").slice((opcode.opcode || "").length).trim();
  decoded.append(mnemonic, operands);
  const bytes = document.createElement("div"); bytes.className = "bytes-line";
  const parts = (opcode.bytes || "").split(/\s+/).filter(Boolean);
  const opcodeCount = Number.isInteger(opcode.opcodeByteCount) ? opcode.opcodeByteCount : 4;
  const op = document.createElement("span"); op.className = "opcode-bytes"; op.textContent = parts.slice(0, opcodeCount).join(" ");
  const args = document.createElement("span"); args.className = "operand-bytes"; args.textContent = (parts.length > opcodeCount ? " " : "") + parts.slice(opcodeCount).join(" ");
  bytes.append(op, args); instruction.append(decoded, bytes);
  const value = row.insertCell(); value.className = "value"; value.textContent = opcode.result === undefined ? "" : `= ${opcode.result}`;
  return row;
}
function render() {
  scheduled = false;
  const fragment = document.createDocumentFragment();
  for (const opcode of queue.splice(0, 100)) {
    const row = makeRow(opcode);
    const existing = opcode.sourceRow
      ? [...content.rows].find((candidate) => candidate.dataset.groupKey === opcode.groupKey)
      : undefined;
    if (existing) existing.replaceWith(row);
    else fragment.append(row);
    rowByKey.set(key(opcode), row);
  }
  content.append(fragment); empty.hidden = content.rows.length !== 0;
  if (cursor) cursor.classList.remove("cursor");
  cursor = content.lastElementChild; cursor?.classList.add("cursor");
  cursor?.scrollIntoView({ block: "nearest" });
  if (queue.length) schedule();
}
function schedule() { if (!scheduled) { scheduled = true; requestAnimationFrame(render); } }
function applyResults(results) {
  for (const result of results || []) {
    const row = rowByKey.get(key(result));
    if (row) row.cells[3].textContent = `= ${result.value}`;
  }
}

for (const mode of ["expression", "opcode"])
  document.getElementById(mode).onclick = () => vscode.postMessage({ command: "setGranularity", granularity: mode });
for (const display of ["logical", "bytecode"])
  document.getElementById(display).onclick = () => vscode.postMessage({ command: "setDisplay", display });
const saved = vscode.getState() || {};
const bytesCheckbox = document.getElementById("bytes");
bytesCheckbox.checked = saved.showBytes !== false;
document.body.classList.toggle("hide-bytes", !bytesCheckbox.checked);
bytesCheckbox.onchange = () => {
  document.body.classList.toggle("hide-bytes", !bytesCheckbox.checked);
  vscode.setState({ showBytes: bytesCheckbox.checked });
};
for (const handle of document.querySelectorAll("th .resize")) {
  handle.onpointerdown = (event) => {
    const th = handle.parentElement; const col = document.querySelectorAll("col")[th.cellIndex];
    const startX = event.clientX; const startWidth = th.getBoundingClientRect().width;
    handle.setPointerCapture(event.pointerId);
    handle.onpointermove = (move) => { col.style.width = `${Math.max(48, startWidth + move.clientX - startX)}px`; };
    handle.onpointerup = () => { handle.onpointermove = null; handle.onpointerup = null; };
  };
}
addEventListener("message", ({ data }) => {
  if (data.type === "state") { reset(); setMode(data.granularity); setDisplay(data.displayStyle); queue.push(...data.opcodes); schedule(); }
  else if (data.type === "append") { setMode(data.granularity); setDisplay(data.displayStyle); queue.push(...data.opcodes); applyResults(data.results); schedule(); }
});
vscode.postMessage({ command: "ready" });
