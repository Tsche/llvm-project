import { requiredElement } from '../common.js';
import { object } from '../../src/protocol/inspection.js';
import { memoryStateMessage } from '../../src/protocol/webview.js';
import type { MemoryStateMessage } from '../../src/protocol/webview.js';
import type { MemoryDisplayObject } from '../../src/protocol/types.js';
const vscode = acquireVsCodeApi();
const content = requiredElement("content", HTMLElement);
const empty = requiredElement("empty", HTMLElement);
const region = requiredElement("region", HTMLSelectElement);
const bytes = requiredElement("bytes", HTMLInputElement);
let state: MemoryStateMessage = { type: "state", stopped: false, ended: false, includeBytes: false, model: undefined, error: undefined };
const saved = vscode.getState();
region.value = object(saved) && typeof saved.region === "string" && ["all", "frames", "operand", "allocation"].includes(saved.region) ? saved.region : "all";

function element<K extends keyof HTMLElementTagNameMap>(tag: K, className?: string, text?: string): HTMLElementTagNameMap[K] {
  const node = document.createElement(tag);
  if (className) node.className = className;
  if (text !== undefined) node.textContent = text;
  return node;
}
function render() {
  const model = state.stopped ? state.model : undefined;
  requiredElement("status", HTMLElement).textContent = model
    ? `Live evaluation ${model.evaluation} · paused at stop ${model.stopId}`
    : state.ended ? "Session ended. Live memory is no longer available."
      : state.stopped ? state.error ? "Paused · memory unavailable" : "Paused · loading memory…"
        : "Pause constant evaluation to inspect live memory.";
  requiredElement("notice", HTMLElement).textContent = state.error || (model?.truncated
    ? "Object limit reached; this snapshot is partial." : model?.evaluationChanged
      ? "A different evaluation is active. Its dynamic allocations have a separate lifetime."
      : model?.changedCount ? `${model.changedCount} frame/operand slots changed since the last stop.` : "");
  bytes.checked = state.includeBytes === true;
  bytes.disabled = !state.stopped;
  region.disabled = !state.stopped;
  const footer = document.querySelector("footer");
  if (footer) footer.hidden = !model;
  const groups = new Map<string, MemoryDisplayObject[]>();
  for (const item of model?.objects || []) {
    const frame = item.kind === "local" || item.kind === "argument";
    if (region.value !== "all" && !(region.value === "frames" && frame) && region.value !== item.kind) continue;
    const title = frame ? `Frame ${item.frameId ?? "not exposed"}: ${model?.frames.find((entry) => entry.id === item.frameId)?.name || "<frame>"}`
      : item.kind === "operand" ? "Operand stack — top first" : "Dynamic allocations — this evaluation";
    let group = groups.get(title);
    if (!group) groups.set(title, group = []);
    group.push(item);
  }
  content.replaceChildren();
  for (const [name, items] of groups) {
    const section = element("section"), heading = element("h2", "", `${name} (${items.length})`);
    section.append(heading);
    for (const item of items) {
      const card = element("details", `object${item.changed ? " changed" : ""}${!item.alive ? " dead" : ""}`);
      card.id = item.id; card.tabIndex = -1;
      const top = element("summary", "object-heading");
      top.append(element("strong", "", item.name), element("span", "type", item.type));
      if (item.changed) top.append(element("span", "badge", "changed"));
      if (!item.alive) top.append(element("span", "badge", item.kind === "allocation" ? "deleted" : "out of lifetime"));
      else if (item.initialized === false) top.append(element("span", "badge", "uninitialized"));
      const preview = element("span", "value-preview", item.value);
      preview.title = item.value;
      top.append(preview);
      const body = element("div", "object-details");
      body.append(element("pre", "value", item.value));
      card.append(top, body);
      if (item.pointer) {
        const pointer = item.pointer;
        const link = element(pointer.targetId ? "button" : "span", "pointer",
          pointer.kind === "null" ? "null pointer" : pointer.targetId
            ? `→ ${pointer.targetName || pointer.targetId}${pointer.offset === undefined ? "" : ` + ${pointer.offset} (VM offset)`}${pointer.alive === false ? " · dangling" : ""}`
            : "→ external, global, or unavailable object");
        if (pointer.targetId) link.onclick = () => {
          const target = pointer.targetId && document.getElementById(pointer.targetId);
          if (target instanceof HTMLDetailsElement) { target.open = true; target.focus({ preventScroll: true }); target.scrollIntoView({ block: "center", behavior: "smooth" }); }
        };
        body.append(link);
      }
      if (item.source?.source?.path) {
        const source = element("button", "pointer", `${item.kind === "allocation" ? "Allocation site" : "Declaration"} ↗`);
        source.onclick = () => vscode.postMessage({ command: "reveal", id: item.id, stopId: model?.stopId ?? "" });
        body.append(source);
      }
      if (item.writable) {
        const edit = element("button", "edit", "Edit value");
        edit.disabled = !state.stopped;
        edit.onclick = () => vscode.postMessage({ command: "editStack", id: item.id, stopId: model?.stopId ?? "" });
        body.append(edit);
      }
      if (state.includeBytes) {
        const details = element("details");
        details.append(element("summary", "", `${item.storageBytes} interpreter storage bytes · ${item.address || ""}`));
        details.append(element("pre", "bytes", item.bytes.length ? item.bytes.join(" ") + (item.bytesTruncated ? " …" : "")
          : item.alive ? "No initialized byte representation available." : "Deleted storage is not read."));
        body.append(details);
      }
      section.append(card);
    }
    content.append(section);
  }
  empty.hidden = groups.size !== 0;
  empty.textContent = model ? region.value === "allocation" ? "No dynamic allocations at this stop." : "No objects in this region at this stop."
    : state.stopped ? state.error ? "Memory is unavailable for this stop." : "Loading current memory…" : "Live objects are available only while paused.";
}
region.onchange = () => { vscode.setState({ region: region.value }); render(); };
bytes.onchange = () => vscode.postMessage({ command: "bytes", enabled: bytes.checked });
addEventListener("message", (event: MessageEvent<unknown>) => {
  const message = memoryStateMessage(event.data);
  if (message) { state = message; render(); }
});
vscode.postMessage({ command: "ready" });
