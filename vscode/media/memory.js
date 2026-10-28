const vscode = acquireVsCodeApi();
const content = document.getElementById("content");
const empty = document.getElementById("empty");

addEventListener("message", ({ data }) => {
  if (data.type !== "state") return;
  const fragment = document.createDocumentFragment();
  for (const row of data.rows || []) {
    const element = document.createElement("tr");
    element.className = row.kind;
    for (const value of [
      row.kind,
      row.item,
      row.value,
      row.address,
      row.bytes.join(" "),
      row.ascii,
    ]) {
      const cell = element.insertCell();
      cell.textContent = value;
      cell.title = value;
    }
    if (row.writable) {
      element.classList.add("writable");
      element.title = "Double-click to mutate this typed operand-stack value";
      element.ondblclick = () => vscode.postMessage({
        command: "editStack", index: row.index, value: row.value,
      });
    }
    fragment.append(element);
  }
  content.replaceChildren(fragment);
  empty.hidden = content.rows.length !== 0;
});

vscode.postMessage({ command: "ready" });
