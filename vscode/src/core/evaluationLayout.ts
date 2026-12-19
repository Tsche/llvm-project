export interface LayoutPoint { x: number; y: number }
export interface GraphLayout { positions: Map<string, LayoutPoint>; width: number; height: number }
export const NODE_WIDTH = 174;
export const NODE_HEIGHT = 52;

// A forest traversal assigns breadth; all acyclic parents constrain depth.
// Cyclic edges remain drawable without recursing or duplicating their nodes.
export function evaluationLayout(nodes: readonly { key: string }[], edges: readonly { from: string; to: string }[], horizontal = false): GraphLayout {
  const children = new Map<string, string[]>(nodes.map((node) => [node.key, []]));
  const incoming = new Set<string>();
  for (const edge of edges) if (edge.from !== edge.to && children.has(edge.from) && children.has(edge.to)) {
    children.get(edge.from)?.push(edge.to); incoming.add(edge.to);
  }
  const positions = new Map<string, LayoutPoint>(), visited = new Set<string>();
  const active = new Set<string>(), forward = new Map<string, string[]>();
  let leaf = 0, maxDepth = 0;
  const breadth = horizontal ? NODE_HEIGHT + 28 : NODE_WIDTH + 24;
  const depthStep = horizontal ? NODE_WIDTH + 72 : NODE_HEIGHT + 46;
  function visit(key: string): number {
    visited.add(key); active.add(key);
    const centers: number[] = [];
    const descendants: string[] = []; forward.set(key, descendants);
    for (const child of children.get(key) ?? []) {
      // Exclude only back edges from rank constraints. Other parents of an
      // already placed node must still constrain its final depth.
      if (active.has(child)) continue;
      descendants.push(child); if (!visited.has(child)) centers.push(visit(child));
    }
    active.delete(key);
    const center = centers.length ? (centers[0] ?? 0) / 2 + (centers[centers.length - 1] ?? 0) / 2 : leaf++ * breadth;
    positions.set(key, horizontal ? { x: 0, y: center } : { x: center, y: 0 });
    return center;
  }
  for (const node of [...nodes.filter((node) => !incoming.has(node.key)), ...nodes]) if (!visited.has(node.key)) visit(node.key);
  const degrees = new Map(nodes.map((node) => [node.key, 0])), ranks = new Map(degrees);
  for (const descendants of forward.values()) for (const child of descendants) degrees.set(child, (degrees.get(child) ?? 0) + 1);
  const queue = nodes.filter((node) => !degrees.get(node.key)).map((node) => node.key);
  for (let index = 0; index < queue.length; ++index) {
    const key = queue[index]; if (key === undefined) continue;
    for (const child of forward.get(key) ?? []) {
      ranks.set(child, Math.max(ranks.get(child) ?? 0, (ranks.get(key) ?? 0) + 1));
      const degree = (degrees.get(child) ?? 0) - 1; degrees.set(child, degree); if (!degree) queue.push(child);
    }
  }
  for (const [key, point] of positions) {
    const depth = ranks.get(key) ?? 0; maxDepth = Math.max(maxDepth, depth);
    if (horizontal) point.x = depth * depthStep; else point.y = depth * depthStep;
  }
  return { positions, width: (horizontal ? maxDepth * depthStep : Math.max(0, leaf - 1) * breadth) + NODE_WIDTH,
    height: (horizontal ? Math.max(0, leaf - 1) * breadth : maxDepth * depthStep) + NODE_HEIGHT };
}
