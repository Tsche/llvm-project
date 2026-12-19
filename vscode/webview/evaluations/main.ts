import { requiredElement } from '../common.js';
import { evaluationGraphState } from '../../src/protocol/evaluationGraph.js';
import type { EvaluationGraphCommand, EvaluationGraphNode, EvaluationGraphState } from '../../src/protocol/evaluationGraph.js';
import { evaluationLayout, NODE_WIDTH, NODE_HEIGHT } from '../../src/core/evaluationLayout.js';
import type { GraphLayout, LayoutPoint } from '../../src/core/evaluationLayout.js';

const api = acquireVsCodeApi();
const element = (id: string): HTMLElement => requiredElement(id, HTMLElement);
const button = (id: string): HTMLButtonElement => requiredElement(id, HTMLButtonElement);
const search = requiredElement('search', HTMLInputElement), viewport = element('viewport');
function svgElement<K extends keyof SVGElementTagNameMap>(tag: K, attributes: Record<string, string> = {}): SVGElementTagNameMap[K] {
  const node = document.createElementNS('http://www.w3.org/2000/svg', tag);
  for (const [key, value] of Object.entries(attributes)) node.setAttribute(key, value);
  return node;
}
function svgGroup(id: string): SVGGElement {
  const node = document.getElementById(id);
  if (!(node instanceof SVGGElement)) throw new Error(`Missing graph ${id}`);
  return node;
}
const svgRoot = document.getElementById('graph');
if (!(svgRoot instanceof SVGSVGElement)) throw new Error('Missing evaluation graph');
const svg = svgRoot, scene = svgGroup('scene'), paths = svgGroup('paths'), nodeLayer = svgGroup('nodes');
const drawnNodes = new Map<string, { element: SVGGElement; signature: string }>();
const drawnEdges = new Map<string, SVGPathElement>();
let state: EvaluationGraphState | undefined;
let layout: GraphLayout = { positions: new Map(), width: 1, height: 1 };
let horizontal = true, scale = 1, offset: LayoutPoint = { x: 0, y: 0 };
let interaction: string | undefined, searchTimer: ReturnType<typeof setTimeout> | undefined;
let drag: { id: number; x: number; y: number; offset: LayoutPoint } | undefined;
const short = (value: string, length: number): string => { const chars = Array.from(value); return chars.length > length ? `${chars.slice(0, length - 1).join('')}…` : value; };
function navigation(command: 'previous' | 'next' | 'back' | 'root' | 'overview' | 'focus' | 'follow'): void {
  if (state) api.postMessage({ command, revision: state.revision });
}
function action(command: 'select' | 'expand' | 'more' | 'reveal' | 'copy' | 'replay', key = state?.focus): void {
  if (!state || !key) return;
  interaction = key;
  // Discriminated unions also keep the shared memory-view commands distinct.
  if (command === 'reveal') api.postMessage({ command: 'reveal', key, revision: state.revision });
  else if (command === 'copy') api.postMessage({ command: 'copy', key, revision: state.revision });
  else if (command === 'replay') api.postMessage({ command: 'replay', key, revision: state.revision });
  else api.postMessage({ command, key, revision: state.revision });
}
function preview(key: string | undefined): void { if (state) api.postMessage({ command: 'preview', key, revision: state.revision }); }
function transform(): void {
  scene.setAttribute('transform', `translate(${offset.x} ${offset.y}) scale(${scale})`);
  element('zoom').textContent = `${Math.round(scale * 100)}%`;
}
function fit(): void {
  const { width, height } = viewport.getBoundingClientRect();
  scale = Math.max(.005, Math.min(1, (width - 42) / layout.width, (height - 48) / layout.height));
  offset = { x: (width - layout.width * scale) / 2, y: (height - layout.height * scale) / 2 };
  transform();
}
function center(): void {
  const at = state?.focus && layout.positions.get(state.focus);
  if (!at) { fit(); return; }
  const { width, height } = viewport.getBoundingClientRect();
  scale = 1; offset = { x: width / 2 - (at.x + NODE_WIDTH / 2), y: height / 2 - (at.y + NODE_HEIGHT / 2) }; transform();
}
function zoom(factor: number, x = viewport.clientWidth / 2, y = viewport.clientHeight / 2): void {
  const next = Math.max(.005, Math.min(2, scale * factor)), ratio = next / scale;
  offset = { x: x - (x - offset.x) * ratio, y: y - (y - offset.y) * ratio }; scale = next; transform();
}
function label(value: string, x: number, y: number, className?: string): SVGTextElement {
  const text = svgElement('text', { x: String(x), y: String(y), ...(className ? { class: className } : {}) });
  text.textContent = value; return text;
}
function nodeButton(node: EvaluationGraphNode, command: 'expand' | 'more', value: string, x: number): SVGGElement {
  const group = svgElement('g', { class: 'node-expand', role: 'button', tabindex: '0', 'data-command': command,
    'aria-label': command === 'more' ? `Show more evaluations within ${node.label}` : `${node.expanded ? 'Collapse' : 'Expand'} ${node.label}`,
    ...(command === 'expand' ? { 'aria-expanded': String(node.expanded) } : {}) });
  group.append(svgElement('rect', { x: String(x - 4), y: '29', width: '28', height: '21', fill: 'transparent' }), label(value, x, 44));
  group.addEventListener('click', (event) => { event.stopPropagation(); action(command, node.key); });
  group.addEventListener('keydown', (event) => { if (event.key === 'Enter' || event.key === ' ') { event.preventDefault(); event.stopPropagation(); action(command, node.key); } });
  return group;
}
function graphNode(node: EvaluationGraphNode): SVGGElement {
  const at = layout.positions.get(node.key) ?? { x: 0, y: 0 };
  const classes = ['graph-node', node.role === 'context' ? 'context' : node.kind === 'Evaluation root' ? 'root' : 'expression',
    node.key === state?.focus ? 'selected' : '', node.role === 'ancestor' ? 'ancestor' : '', node.matches ? 'matches' : '', state?.query && !node.matches && node.key !== state.focus ? 'dimmed' : '', node.reuse ? 'reuse' : '',
    node.origin, node.current ? 'current' : '', node.stackDepth === undefined ? '' : `depth-${node.stackDepth % 8}`];
  const group = svgElement('g', { class: classes.join(' '), transform: `translate(${at.x} ${at.y})`, 'data-node-key': node.key });
  const select = svgElement('g', { role: 'button', tabindex: '0', 'aria-label': `${node.kind}: ${node.label}${node.value === undefined ? '' : ` = ${node.value}`}`, 'aria-pressed': String(node.key === state?.focus), 'data-command': 'select' });
  const title = svgElement('title'); title.textContent = [node.label, node.value === undefined ? node.kind : `= ${node.value}`, node.detail,
    node.origin === 'recalled' ? 'Recorded in a previous evaluation; not yet observed in this run' : '', node.stackDepth === undefined ? '' : `Recorded stack depth ${node.stackDepth}`, node.current ? 'Current breakpoint' : '', node.source].filter(Boolean).join('\n');
  select.append(title, svgElement('rect', { class: 'outline', width: String(NODE_WIDTH), height: String(NODE_HEIGHT), rx: '4' }),
    svgElement('rect', { class: 'accent', x: '0', y: '10', width: '3', height: '31', rx: '1' }), label(short(`${node.current ? '▶ ' : ''}${node.label}`, node.stackDepth === undefined ? 23 : 19), 11, 21));
  if (node.stackDepth !== undefined) select.append(label(`d${node.stackDepth}`, 145, 21, 'node-depth'));
  const summary = node.detail ? node.detail.replace(' occurrences', '×').replace('distinct results', 'results')
    : node.value === undefined ? node.origin === 'folded' ? 'Expand recorded work' : node.kind : `${node.origin === 'recalled' ? 'previous ' : ''}= ${node.value}`;
  select.append(label(short(summary, node.children ? 18 : 25), 11, 42, 'node-result'));
  const selectCommand = node.origin === 'folded' ? 'expand' : node.selectable ? 'select' : 'reveal';
  select.addEventListener('click', () => action(selectCommand, node.key));
  select.addEventListener('keydown', (event) => {
    if (event.key === 'Enter' || event.key === ' ') { event.preventDefault(); action(selectCommand, node.key); }
  });
  group.append(select);
  if (node.children) {
    if (node.expanded && node.hiddenChildren) group.append(nodeButton(node, 'more', `+${node.hiddenChildren}`, 110));
    group.append(nodeButton(node, 'expand', node.expanded ? '−' : `+${node.children}`, 150));
  }
  group.addEventListener('pointerenter', () => preview(node.key));
  group.addEventListener('pointerleave', () => preview(undefined));
  select.addEventListener('focus', () => preview(node.key)); select.addEventListener('blur', () => preview(undefined));
  return group;
}
function draw(): void {
  if (!state) return;
  layout = evaluationLayout(state.nodes, state.edges, horizontal);
  const nodeKeys = new Set(state.nodes.map((node) => node.key)), edgeKeys = new Set<string>();
  for (const [key, value] of drawnNodes) if (!nodeKeys.has(key)) { value.element.remove(); drawnNodes.delete(key); }
  for (const edge of state.edges) {
    const from = layout.positions.get(edge.from), to = layout.positions.get(edge.to); if (!from || !to) continue;
    const x1 = from.x + (horizontal ? NODE_WIDTH : NODE_WIDTH / 2), y1 = from.y + (horizontal ? NODE_HEIGHT / 2 : NODE_HEIGHT);
    const x2 = to.x + (horizontal ? 0 : NODE_WIDTH / 2), y2 = to.y + (horizontal ? NODE_HEIGHT / 2 : 0);
    const d = horizontal ? `M${x1},${y1} C${(x1 + x2) / 2},${y1} ${(x1 + x2) / 2},${y2} ${x2},${y2}`
      : `M${x1},${y1} C${x1},${(y1 + y2) / 2} ${x2},${(y1 + y2) / 2} ${x2},${y2}`;
    const destination = state.nodes.find((node) => node.key === edge.to);
    const key = JSON.stringify([edge.from, edge.to]); edgeKeys.add(key);
    let path = drawnEdges.get(key);
    if (!path) { path = svgElement('path'); path.append(svgElement('title')); drawnEdges.set(key, path); paths.append(path); }
    path.setAttribute('d', d); path.setAttribute('class', destination?.role === 'ancestor' || destination?.role === 'focus' ? 'selected-path' : '');
    const title = path.querySelector('title'); if (title) title.textContent = edge.label;
  }
  for (const [key, path] of drawnEdges) if (!edgeKeys.has(key)) { path.remove(); drawnEdges.delete(key); }
  for (const node of state.nodes) {
    const signature = JSON.stringify([node, state.focus === node.key, !!state.query]), previous = drawnNodes.get(node.key);
    if (!previous || previous.signature !== signature) {
      const next = graphNode(node); if (previous) previous.element.replaceWith(next); else nodeLayer.append(next);
      drawnNodes.set(node.key, { element: next, signature });
    } else {
      const at = layout.positions.get(node.key); if (at) previous.element.setAttribute('transform', `translate(${at.x} ${at.y})`);
    }
  }
}
function render(next: EvaluationGraphState): void {
  const previous = state, oldPoint = interaction && layout.positions.get(interaction);
  const previousCurrent = previous?.current && layout.positions.get(previous.current);
  const active = document.activeElement?.closest<SVGGElement>('[data-node-key]')?.dataset.nodeKey;
  state = next;
  const focus = next.nodes.find((node) => node.key === next.focus);
  element('empty').hidden = !!focus; element('inspector').hidden = !focus;
  element('empty-text').textContent = next.empty; button('back').disabled = !next.hasBack; button('root').disabled = !next.hasRoot;
  button('overview').setAttribute('aria-pressed', String(next.overview));
  button('follow').setAttribute('aria-pressed', String(next.following)); element('trace-status').textContent = next.trace;
  if (!focus) { nodeLayer.replaceChildren(); paths.replaceChildren(); drawnNodes.clear(); drawnEdges.clear(); return; }
  if (document.activeElement !== search) search.value = next.query;
  element('graph-count').textContent = next.query ? `${next.matches} matching recordings · ${next.nodes.length} nodes${next.limited ? ' · limited' : ''}`
    : `${next.nodes.length} nodes${next.limited ? ' · view limit reached' : ''} · hover to preview source`;
  element('focus-kind').textContent = `${focus.kind}${focus.origin === 'recalled' ? ' · previous evaluation' : ''}${focus.stackDepth === undefined ? '' : ` · depth ${focus.stackDepth}`}`;
  element('status').textContent = focus.current ? 'Paused here' : focus.status;
  element('recording-notice').textContent = next.notice;
  element('expression').textContent = focus.label;
  element('result').textContent = focus.value === undefined ? 'No result recorded' : `= ${focus.value}`;
  element('result').classList.toggle('unavailable', focus.value === undefined);
  element('reason').textContent = next.reason; element('reason-detail').textContent = next.reasonDetail; element('purpose').textContent = next.purpose;
  button('source').textContent = focus.source ? `${focus.source} ↗` : 'Source unavailable'; button('source').disabled = !focus.source;
  element('recording').textContent = next.recordings > 1 ? `${next.recording} / ${next.recordings} occurrences${next.outcomes > 1 ? ` · ${next.outcomes} results` : ''}` : 'One recorded occurrence';
  button('previous').disabled = next.recording <= 1; button('next').disabled = next.recording >= next.recordings;
  button('replay').disabled = !next.replay; button('replay').title = next.replayReason; element('replay-note').textContent = next.replayReason;
  button('copy').disabled = focus.value === undefined;
  element('source-status').textContent = next.sourceStatus;
  element('run').textContent = next.run; element('run-detail').textContent = next.runDetail;
  element('notes').replaceChildren(...next.notes.map((note) => { const p = document.createElement('p'); p.textContent = note; return p; }));
  draw();
  if (!previous || previous.anchor !== next.anchor || previous.overview !== next.overview || previous.query !== next.query) {
    fit(); if (scale < .6 && !next.overview && !next.query) center();
  } else if (interaction && oldPoint) {
    const point = layout.positions.get(interaction);
    if (point) { offset.x += (oldPoint.x - point.x) * scale; offset.y += (oldPoint.y - point.y) * scale; }
    transform();
  }
  const current = next.current && layout.positions.get(next.current);
  if (next.following && current && (previous?.current !== next.current || !previousCurrent || current.x !== previousCurrent.x || current.y !== previousCurrent.y)) {
    const width = viewport.clientWidth, height = viewport.clientHeight;
    const x = offset.x + current.x * scale, y = offset.y + current.y * scale;
    if (x < 24 || x + NODE_WIDTH * scale > width - 24) offset.x = width / 2 - (current.x + NODE_WIDTH / 2) * scale;
    if (y < 24 || y + NODE_HEIGHT * scale > height - 24) offset.y = height / 2 - (current.y + NODE_HEIGHT / 2) * scale;
    transform();
  }
  interaction = undefined;
  if (active) for (const node of nodeLayer.querySelectorAll<SVGGElement>('[data-node-key]')) if (node.dataset.nodeKey === active) { node.querySelector<SVGGElement>('[data-command=select]')?.focus(); break; }
}
button('back').onclick = () => navigation('back'); button('root').onclick = () => navigation('root');
button('follow').onclick = () => navigation('follow');
button('overview').onclick = () => navigation(state?.overview && !state.query ? 'focus' : 'overview'); button('focus').onclick = center;
button('previous').onclick = () => navigation('previous'); button('next').onclick = () => navigation('next');
button('source').onclick = () => action('reveal'); button('copy').onclick = () => action('copy'); button('replay').onclick = () => action('replay');
button('source').onpointerenter = () => preview(state?.focus); button('source').onpointerleave = () => preview(undefined);
button('open-editor').onclick = () => api.postMessage({ command: 'openEditor' }); button('debug').onclick = () => api.postMessage({ command: 'debug' });
button('zoom-in').onclick = () => zoom(1.25); button('zoom-out').onclick = () => zoom(.8); button('fit').onclick = fit;
for (const [id, direction] of [['vertical', false], ['horizontal', true]] as const) button(id).onclick = () => {
  horizontal = direction; button('vertical').setAttribute('aria-pressed', String(!direction)); button('horizontal').setAttribute('aria-pressed', String(direction)); draw(); fit();
};
search.oninput = () => { clearTimeout(searchTimer); searchTimer = setTimeout(() => { if (state) api.postMessage({ command: 'search', revision: state.revision, query: search.value }); }, 180); };
svg.addEventListener('wheel', (event) => {
  event.preventDefault();
  if (event.ctrlKey || event.metaKey) { const rect = svg.getBoundingClientRect(); zoom(Math.exp(-event.deltaY * .003), event.clientX - rect.left, event.clientY - rect.top); }
  else { offset.x -= event.deltaX; offset.y -= event.deltaY; transform(); }
}, { passive: false });
svg.addEventListener('pointerdown', (event) => {
  if (event.button !== 0 || (event.target instanceof Element && event.target.closest('[data-node-key]'))) return;
  drag = { id: event.pointerId, x: event.clientX, y: event.clientY, offset: { ...offset } }; svg.setPointerCapture(event.pointerId); svg.classList.add('dragging');
});
svg.addEventListener('pointermove', (event) => { if (drag?.id === event.pointerId) {
  offset = { x: drag.offset.x + event.clientX - drag.x, y: drag.offset.y + event.clientY - drag.y }; transform();
} });
const endDrag = (): void => { drag = undefined; svg.classList.remove('dragging'); };
svg.addEventListener('pointerup', endDrag); svg.addEventListener('pointercancel', endDrag); svg.addEventListener('lostpointercapture', endDrag);
new ResizeObserver(() => { if (state?.focus) { fit(); if (scale < .6 && !state.overview && !state.query) center(); } }).observe(viewport);
addEventListener('message', (event: MessageEvent<unknown>) => { const next = evaluationGraphState(event.data); if (next) render(next); });
addEventListener('blur', () => preview(undefined));
addEventListener('keydown', (event: KeyboardEvent) => {
  if (event.altKey && event.key === 'ArrowLeft') { event.preventDefault(); navigation('back'); return; }
  if (event.target instanceof HTMLInputElement) { if (event.key === 'Escape') { search.value = ''; search.dispatchEvent(new Event('input')); } return; }
  const current = document.activeElement?.closest<SVGGElement>('[data-node-key]'), key = current?.dataset.nodeKey;
  if (!key || !state) return;
  if (event.key === 'ArrowRight') { event.preventDefault(); action('expand', key); return; }
  if (event.key === 'ArrowLeft') { if (state.nodes.find((node) => node.key === key)?.expanded) { event.preventDefault(); action('expand', key); } return; }
  if (event.key !== 'ArrowDown' && event.key !== 'ArrowUp') return;
  const nodes = [...nodeLayer.querySelectorAll<SVGGElement>('[data-node-key]')], index = nodes.indexOf(current);
  const target = nodes[index + (event.key === 'ArrowDown' ? 1 : -1)];
  if (target) { event.preventDefault(); target.querySelector<SVGGElement>('[data-command=select]')?.focus(); }
});
api.postMessage({ command: 'ready' } satisfies EvaluationGraphCommand);
