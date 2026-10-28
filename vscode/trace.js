"use strict";

const path = require("node:path");

function normalizedSourcePath(filePath) {
  const normalized = path.normalize(filePath);
  return process.platform === "win32" ? normalized.toLowerCase() : normalized;
}

function normalizedTracePath(filePath, baseDirectory) {
  return normalizedSourcePath(
    path.isAbsolute(filePath) ? filePath : path.resolve(baseDirectory, filePath),
  );
}

function finiteNumber(value, fallback = 0) {
  return typeof value === "number" && Number.isFinite(value) ? value : fallback;
}

function sourceLocation(args) {
  if (typeof args?.file !== "string" || !Number.isInteger(args.line) ||
      !Number.isInteger(args.column)) {
    return undefined;
  }
  return {
    file: normalizedSourcePath(args.file),
    line: args.line,
    column: args.column,
    endLine: Number.isInteger(args.endLine) ? args.endLine : args.line,
    endColumn: Number.isInteger(args.endColumn) ? args.endColumn : args.column,
  };
}

function interval(event) {
  const start = finiteNumber(event.ts);
  return { start, end: start + Math.max(0, finiteNumber(event.dur)) };
}

function containingRoot(roots, event) {
  const { start, end } = interval(event);
  let low = 0;
  let high = roots.length;
  while (low < high) {
    const middle = Math.floor((low + high) / 2);
    if (roots[middle].start <= start) low = middle + 1;
    else high = middle;
  }
  for (let index = low - 1; index >= 0; --index) {
    const root = roots[index];
    if (root.end >= end) return root;
    if (index === 0 || roots[index - 1].prefixMaxEnd < end) break;
  }
  return undefined;
}

function expressionKey(location, name) {
  return [location.file, location.line, location.column, location.endLine,
    location.endColumn, name].join("\0");
}

function addExpression(groups, occurrence) {
  const key = expressionKey(occurrence.location, occurrence.name);
  let group = groups.get(key);
  if (!group) {
    group = {
      ...occurrence.location,
      name: occurrence.name,
      source: occurrence.source,
      occurrences: [],
    };
    groups.set(key, group);
  }
  group.occurrences.push(occurrence);
  return group;
}

function summarizeExpression(group) {
  const steps = group.occurrences.map((item) => item.steps);
  const totalSteps = steps.reduce((sum, value) => sum + value, 0);
  const foldedSteps = group.occurrences.reduce(
    (sum, item) => sum + (item.folded ? item.steps : 0), 0,
  );
  return {
    ...group,
    count: steps.length,
    foldCount: group.occurrences.filter((item) => item.folded).length,
    recallCount: group.recallCount ?? 0,
    totalSteps,
    replayedSteps: totalSteps + (group.recallCount ?? 0) *
      Math.max(0, ...group.occurrences.filter((item) => item.folded)
        .map((item) => item.steps)),
    foldedSteps,
    minSteps: Math.min(...steps),
    maxSteps: Math.max(...steps),
    averageSteps: totalSteps / steps.length,
    maxDepth: Math.max(...group.occurrences.map((item) => item.maxDepth)),
  };
}

function analyzeTrace(contents, options = {}) {
  let parsed;
  try {
    parsed = JSON.parse(contents);
  } catch (error) {
    throw new Error(`Invalid JSON: ${error instanceof Error ? error.message : String(error)}`);
  }
  if (!Array.isArray(parsed?.traceEvents)) {
    throw new Error("The file does not contain a Chrome traceEvents array.");
  }

  const events = parsed.traceEvents;
  const rootEvents = events.filter(
    (event) => event?.ph === "X" &&
      (event.cat === "constexpr.evaluation" || event.cat === "constexpr.fold"),
  );
  const templateEvents = events.filter(
    (event) => event?.ph === "X" && event.cat === "constexpr.template",
  );
  const templateRecords = templateEvents.map((event) => ({
    event,
    ...interval(event),
    depth: Math.max(0, finiteNumber(event.args?.depth)),
    subtreeDepth: 1,
    parent: undefined,
  })).sort((left, right) => left.start - right.start || right.end - left.end);
  const templateStack = [];
  for (const record of templateRecords) {
    while (templateStack.length > 0 &&
        record.end > templateStack[templateStack.length - 1].end) {
      templateStack.pop();
    }
    record.parent = templateStack[templateStack.length - 1];
    templateStack.push(record);
  }
  for (let index = templateRecords.length - 1; index >= 0; --index) {
    const record = templateRecords[index];
    if (record.parent) {
      record.parent.subtreeDepth = Math.max(
        record.parent.subtreeDepth,
        record.depth - record.parent.depth + record.subtreeDepth,
      );
    }
  }
  const templateRecordByEvent = new Map(
    templateRecords.map((record) => [record.event, record]),
  );
  if (rootEvents.length === 0 && templateEvents.length === 0) {
    throw new Error("The file contains no constexpr evaluation or template-instantiation events.");
  }

  const roots = rootEvents.map((event) => {
    const bounds = interval(event);
    return {
      event,
      ...bounds,
      id: event.args?.id,
      folded: event.cat === "constexpr.fold",
      maxDepth: 0,
    };
  });
  const rootById = new Map(
    roots.filter((root) => root.id !== undefined).map((root) => [root.id, root]),
  );
  const rootsByThread = new Map();
  for (const root of roots) {
    const threadKey = `${String(root.event.pid)}\0${String(root.event.tid)}`;
    const threadRoots = rootsByThread.get(threadKey) ?? [];
    threadRoots.push(root);
    rootsByThread.set(threadKey, threadRoots);
  }
  for (const threadRoots of rootsByThread.values()) {
    threadRoots.sort((left, right) => left.start - right.start || right.end - left.end);
    let prefixMaxEnd = -Infinity;
    for (const root of threadRoots) {
      prefixMaxEnd = Math.max(prefixMaxEnd, root.end);
      root.prefixMaxEnd = prefixMaxEnd;
    }
  }
  const files = new Map();
  const expressions = new Map();
  const fileStats = new Map();
  const operations = [];

  const addFileSteps = (file, steps, foldedSteps) => {
    const stats = fileStats.get(file) ?? { steps: 0, foldedSteps: 0 };
    stats.steps += steps;
    stats.foldedSteps += foldedSteps;
    fileStats.set(file, stats);
  };

  const lineFor = (location) => {
    let sourceLines = files.get(location.file);
    if (!sourceLines) {
      sourceLines = new Map();
      files.set(location.file, sourceLines);
    }
    let line = sourceLines.get(location.line);
    if (!line) {
      line = { steps: 0, foldedSteps: 0, maxDepth: 0, operations: 0, expressions: [] };
      sourceLines.set(location.line, line);
    }
    return line;
  };

  for (const event of events) {
    if (event?.cat !== "constexpr.operation" || event.ph !== "X") {
      continue;
    }
    const location = sourceLocation(event.args);
    if (!location) {
      continue;
    }
    const steps = Math.max(0, finiteNumber(event.dur, 1));
    const depth = Math.max(0, finiteNumber(event.args.depth));
    const root = rootById.get(event.args.evaluation);
    if (root) {
      root.maxDepth = Math.max(root.maxDepth, depth);
      root.operationSteps = (root.operationSteps ?? 0) + steps;
    }
    addFileSteps(location.file, steps, root?.folded ? steps : 0);
    operations.push({ event, location, steps, depth, root });
    const line = lineFor(location);
    line.steps += steps;
    line.foldedSteps += root?.folded ? steps : 0;
    line.maxDepth = Math.max(line.maxDepth, depth);
    line.operations += 1;
  }

  for (const root of roots) {
    const location = sourceLocation(root.event.args);
    if (!location) {
      continue;
    }
    const unlocatedSteps = Math.max(
      0,
      Math.max(0, finiteNumber(root.event.dur)) - (root.operationSteps ?? 0),
    );
    addFileSteps(location.file, unlocatedSteps, root.folded ? unlocatedSteps : 0);
    const group = addExpression(expressions, {
      location,
      name: root.event.name || root.event.args?.source || "expression",
      source: root.event.args?.source,
      steps: Math.max(0, finiteNumber(root.event.dur)),
      folded: root.folded,
      maxDepth: root.maxDepth,
    });
    root.expressionGroup = group;
  }

  const foldedByRange = new Map();
  for (const root of roots) {
    if (!root.folded || !root.expressionGroup) continue;
    const location = sourceLocation(root.event.args);
    if (!location) continue;
    const key = [location.file, location.line, location.column,
      location.endLine, location.endColumn].join("\0");
    foldedByRange.set(key, root.expressionGroup);
  }
  for (const operation of operations) {
    if (operation.event.args?.action !== "recall") continue;
    const location = operation.location;
    const key = [location.file, location.line, location.column,
      location.endLine, location.endColumn].join("\0");
    const group = foldedByRange.get(key);
    if (group) group.recallCount = (group.recallCount ?? 0) + 1;
  }

  for (const event of templateEvents) {
    const location = sourceLocation(event.args);
    if (!location) continue;
    const record = templateRecordByEvent.get(event);
    const parentLocation = sourceLocation(record?.parent?.event?.args);
    if (parentLocation && parentLocation.file === location.file &&
        parentLocation.line === location.line &&
        parentLocation.column === location.column &&
        parentLocation.endLine === location.endLine &&
        parentLocation.endColumn === location.endColumn) {
      continue;
    }
    const steps = Math.max(1, finiteNumber(event.dur, 1));
    const depth = Math.max(0, finiteNumber(event.args?.depth));
    const subtreeDepth = record?.subtreeDepth ?? 1;
    addFileSteps(location.file, steps, 0);
    const line = lineFor(location);
    line.steps += steps;
    line.maxDepth = Math.max(line.maxDepth, depth + subtreeDepth);
    addExpression(expressions, {
      location,
      name: event.name || "template instantiation",
      source: event.args?.source,
      steps,
      folded: false,
      maxDepth: subtreeDepth,
      templateInstantiation: true,
    });
  }

  const calls = events.filter(
    (event) => event?.cat === "constexpr.call" && event.ph === "X",
  ).map((event) => {
    const bounds = interval(event);
    const threadKey = `${String(event.pid)}\0${String(event.tid)}`;
    return {
      event,
      ...bounds,
      depth: Math.max(0, finiteNumber(event.args?.depth)),
      maxDepth: 1,
      root: containingRoot(rootsByThread.get(threadKey) ?? [], event),
      parent: undefined,
    };
  });

  const callStacks = new Map();
  for (const call of calls) {
    const threadKey = `${String(call.event.pid)}\0${String(call.event.tid)}`;
    let stack = callStacks.get(threadKey) ?? [];
    while (stack.length > 0 &&
        (call.start < stack[stack.length - 1].start || call.end > stack[stack.length - 1].end)) {
      stack.pop();
    }
    call.parent = stack[stack.length - 1];
    stack.push(call);
    callStacks.set(threadKey, stack);
  }
  for (let index = calls.length - 1; index >= 0; --index) {
    const call = calls[index];
    if (call.parent) {
      call.parent.maxDepth = Math.max(
        call.parent.maxDepth,
        call.depth - call.parent.depth + call.maxDepth,
      );
    }
  }

  const callsByThreadAndDepth = new Map();
  calls.forEach((call, index) => {
    call.index = index;
    const key = `${String(call.event.pid)}\0${String(call.event.tid)}\0${call.depth}`;
    const depthCalls = callsByThreadAndDepth.get(key) ?? [];
    depthCalls.push(call);
    callsByThreadAndDepth.set(key, depthCalls);
  });
  for (const depthCalls of callsByThreadAndDepth.values()) {
    depthCalls.sort((left, right) => left.start - right.start || left.end - right.end);
    let prefixMaxEnd = -Infinity;
    for (const call of depthCalls) {
      prefixMaxEnd = Math.max(prefixMaxEnd, call.end);
      call.prefixMaxEnd = prefixMaxEnd;
    }
  }
  for (const operation of operations) {
    const event = operation.event;
    const key = `${String(event.pid)}\0${String(event.tid)}\0${operation.depth}`;
    const depthCalls = callsByThreadAndDepth.get(key) ?? [];
    const call = containingRoot(depthCalls, event);
    const visitKey = call
      ? `call:${call.index}`
      : `evaluation:${String(event.args.evaluation)}:depth:${operation.depth}`;
    const line = lineFor(operation.location);
    line._visits ??= new Map();
    line._visits.set(visitKey, (line._visits.get(visitKey) ?? 0) + operation.steps);
  }

  for (const call of calls) {
    const location = sourceLocation(call.event.args);
    if (!location) {
      continue;
    }
    // The outermost call is already represented by its evaluation event. Its
    // source range can be narrower than the evaluation range, so time is the
    // reliable identity here.
    const duplicateRoot = call.root && call.start === call.root.start &&
      call.end === call.root.end;
    if (duplicateRoot) {
      continue;
    }
    addExpression(expressions, {
      location,
      name: call.event.name || "call",
      source: "CallExpr",
      steps: Math.max(0, finiteNumber(call.event.dur)),
      folded: call.root?.folded === true,
      maxDepth: call.maxDepth,
    });
  }

  for (const group of expressions.values()) {
    const summary = summarizeExpression(group);
    lineFor(summary).expressions.push(summary);
  }
  for (const sourceLines of files.values()) {
    for (const line of sourceLines.values()) {
      line.expressions.sort((left, right) => left.column - right.column);
      line.expressionSteps = line.expressions.reduce(
        (sum, expression) => sum + expression.totalSteps, 0,
      );
      line.expressionFoldedSteps = line.expressions.reduce(
        (sum, expression) => sum + expression.foldedSteps, 0,
      );
      line.costSteps = line.expressions.length > 0 ? line.expressionSteps : line.steps;
      line.replayedCostSteps = line.expressions.length > 0
        ? line.expressions.reduce((sum, expression) => sum + expression.replayedSteps, 0)
        : line.steps;
      line.costFoldedSteps = line.expressions.length > 0
        ? line.expressionFoldedSteps
        : line.foldedSteps;
      line.costMaxDepth = Math.max(
        line.maxDepth,
        ...line.expressions.map((expression) => expression.maxDepth),
      );
      const expressionVisits = line.expressions.flatMap(
        (expression) => expression.occurrences.map((occurrence) => occurrence.steps),
      );
      line.visitSteps = expressionVisits.length > 0
        ? expressionVisits
        : [...(line._visits?.values() ?? [])];
      line.visitKind = expressionVisits.length > 0 ? "expression evaluations" : "line visits";
      line.visitCount = line.visitSteps.length;
      line.averageSteps = line.visitCount > 0
        ? line.visitSteps.reduce((sum, steps) => sum + steps, 0) / line.visitCount
        : 0;
      line.minSteps = line.visitCount > 0 ? Math.min(...line.visitSteps) : 0;
      line.maxSteps = line.visitCount > 0 ? Math.max(...line.visitSteps) : 0;
      const replayedVisits = line.expressions.flatMap((expression) => [
        ...expression.occurrences.map((occurrence) => occurrence.steps),
        ...Array(expression.recallCount).fill(
          Math.max(0, ...expression.occurrences.filter((item) => item.folded)
            .map((item) => item.steps)),
        ),
      ]).filter((steps) => steps > 0);
      line.replayedAverageSteps = replayedVisits.length > 0
        ? replayedVisits.reduce((sum, steps) => sum + steps, 0) / replayedVisits.length
        : line.averageSteps;
      delete line._visits;
    }
  }

  return {
    files,
    evaluationCount: roots.length,
    foldedEvaluationCount: roots.filter((root) => root.folded).length,
    templateInstantiationCount: templateEvents.length,
    fileStats,
  };
}

function parseFtimeLocation(detail, baseDirectory) {
  if (typeof detail !== "string") return undefined;
  const match = /^<?(.+):(\d+):(\d+)(?:,\s*(?:line:(\d+):)?col:(\d+))?/.exec(detail);
  if (!match) return undefined;
  const line = Number(match[2]);
  const column = Number(match[3]);
  return {
    file: normalizedTracePath(match[1], baseDirectory),
    line,
    column,
    endLine: match[4] ? Number(match[4]) : line,
    endColumn: match[5] ? Number(match[5]) : column,
  };
}

function summarizeCompileEvents(events) {
  const durations = events.map((event) => event.durationUs);
  const totalUs = durations.reduce((sum, duration) => sum + duration, 0);
  return {
    name: events[0].name,
    count: events.length,
    totalUs,
    minUs: Math.min(...durations),
    maxUs: Math.max(...durations),
    averageUs: totalUs / durations.length,
    column: Math.min(...events.map((event) => event.location.column)),
    endLine: events[0].location.endLine,
    endColumn: events[0].location.endColumn,
  };
}

function analyzeFtimeTrace(contents, baseDirectory) {
  let parsed;
  try {
    parsed = JSON.parse(contents);
  } catch (error) {
    throw new Error(`Invalid JSON: ${error instanceof Error ? error.message : String(error)}`);
  }
  if (!Array.isArray(parsed?.traceEvents)) {
    throw new Error("The file does not contain a Chrome traceEvents array.");
  }
  const events = parsed.traceEvents;
  if (!events.some((event) => event?.name === "ExecuteCompiler") ||
      events.some((event) => String(event?.cat ?? "").startsWith("constexpr."))) {
    throw new Error("The file is not a Clang -ftime-trace trace.");
  }

  const files = new Map();
  const compileGroups = new Map();
  for (const event of events) {
    if (event?.ph !== "X" || String(event.name).startsWith("Total ")) continue;
    const location = parseFtimeLocation(event.args?.detail, baseDirectory);
    if (!location) continue;
    const compileEvent = {
      name: event.name || "compiler activity",
      durationUs: Math.max(0, finiteNumber(event.dur)),
      location,
    };
    const key = [location.file, location.line, location.column, location.endLine,
      location.endColumn, compileEvent.name].join("\0");
    const group = compileGroups.get(key) ?? [];
    group.push(compileEvent);
    compileGroups.set(key, group);
  }
  for (const eventsAtLocation of compileGroups.values()) {
    const first = eventsAtLocation[0];
    let sourceLines = files.get(first.location.file);
    if (!sourceLines) {
      sourceLines = new Map();
      files.set(first.location.file, sourceLines);
    }
    let line = sourceLines.get(first.location.line);
    if (!line) {
      line = { compileTimeUs: 0, compileEvents: [] };
      sourceLines.set(first.location.line, line);
    }
    const summary = summarizeCompileEvents(eventsAtLocation);
    line.compileTimeUs += summary.totalUs;
    line.compileEvents.push(summary);
  }
  for (const sourceLines of files.values()) {
    for (const line of sourceLines.values()) {
      line.compileEvents.sort((left, right) => left.column - right.column);
    }
  }

  const pendingSources = new Map();
  const includes = [];
  for (const event of events) {
    if (event?.name !== "Source" || (event.ph !== "b" && event.ph !== "e")) continue;
    const key = `${String(event.pid)}\0${String(event.tid)}\0${String(event.id)}`;
    const pending = pendingSources.get(key) ?? [];
    if (event.ph === "b" && typeof event.args?.detail === "string") {
      pending.push(event);
      pendingSources.set(key, pending);
    } else if (pending.length > 0) {
      const begin = pending.pop();
      includes.push({
        file: normalizedTracePath(begin.args.detail, baseDirectory),
        start: finiteNumber(begin.ts),
        end: finiteNumber(event.ts),
        durationUs: Math.max(0, finiteNumber(event.ts) - finiteNumber(begin.ts)),
        parent: undefined,
        children: [],
      });
    }
  }
  includes.sort((left, right) => left.start - right.start || right.end - left.end);
  const stack = [];
  for (const include of includes) {
    while (stack.length > 0 && include.end > stack[stack.length - 1].end) stack.pop();
    include.parent = stack[stack.length - 1];
    if (include.parent) include.parent.children.push(include);
    stack.push(include);
  }
  const collectDescendants = (include, result = new Set()) => {
    result.add(include.file);
    for (const child of include.children) collectDescendants(child, result);
    return result;
  };
  const directIncludes = includes.filter((include) => !include.parent);
  for (const include of directIncludes) {
    include.descendantFiles = collectDescendants(include);
  }
  return { files, includes, directIncludes };
}

function detectTraceKind(contents) {
  let parsed;
  try {
    parsed = JSON.parse(contents);
  } catch {
    return undefined;
  }
  if (!Array.isArray(parsed?.traceEvents)) return undefined;
  if (parsed.traceEvents.some(
    (event) => event?.cat === "constexpr.evaluation" ||
      event?.cat === "constexpr.fold" || event?.cat === "constexpr.template",
  )) return "constexpr";
  if (parsed.traceEvents.some((event) => event?.name === "ExecuteCompiler")) return "ftime";
  return undefined;
}

module.exports = {
  analyzeFtimeTrace,
  analyzeTrace,
  detectTraceKind,
  normalizedSourcePath,
};
