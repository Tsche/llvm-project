import { sourceDigest } from "../../platform/digest.js";
import type { SourceRevisions } from "../../core/sourceRevisions.js";
import { object } from '../../protocol/inspection.js';
import type { Logger } from '../debug/types.js';
import type { TraceAnalysis, FtimeAnalysis, TraceLine, CompileLine } from '../../core/traceTypes.js';
export interface TraceState {
  constexprRevisions: SourceRevisions;
  ftimeRevisions: SourceRevisions;
  constexprAnalysis: TraceAnalysis | undefined;
  constexprUri: vscode.Uri | undefined;
  ftimeAnalysis: FtimeAnalysis | undefined;
  ftimeUri: vscode.Uri | undefined;
  refresh(): void;
}
interface IncludeCost { spelling: string; durationUs: number; constexprSteps: number; foldedSteps: number }
interface LineCost { constexpr: TraceLine | undefined; compile: CompileLine | undefined; include: IncludeCost | undefined }

import * as fs from "node:fs";
import * as path from "node:path";
import * as childProcess from "node:child_process";
import * as vscode from "vscode";
import { analyzeFtimeTrace, analyzeTrace, detectTraceKind } from "../../core/trace.js";
import { normalizedSourcePath } from "../../platform/paths.js";
import { configurationFor, activeSourceDocument, errorText, offerFailureActions,
        expandAdapterPath, DEFAULT_ADAPTER } from "../debug/session.js";

function formatNumber(value: number) {
  return Number.isInteger(value) ? String(value) : value.toFixed(1);
}

function formatDuration(microseconds: number) {
  return microseconds >= 1000
    ? `${formatNumber(microseconds / 1000)} ms`
    : `${formatNumber(microseconds)} µs`;
}

function inlineCode(value: unknown) {
  return String(value).replaceAll("\\", "\\\\").replaceAll("`", "\\`");
}

function traceColor(value: number, greenLimit: number, redLimit: number) {
  const low = Math.min(greenLimit, redLimit);
  const high = Math.max(greenLimit, redLimit);
  const ratio = high === low ? (value >= high ? 1 : 0) :
    Math.max(0, Math.min(1, (value - low) / (high - low)));
  const hue = Math.round(120 * (1 - ratio));
  return `hsl(${hue}, 72%, 48%)`;
}

function foldedSummary(folded: number, total: number) {
  const percentage = total > 0 ? folded * 100 / total : 0;
  return `${formatNumber(folded)} steps (${formatNumber(percentage)}%)`;
}

function traceHover(line: LineCost, lineNumber: number, colorDescription: string) {
  const markdown = new vscode.MarkdownString(undefined, true);
  markdown.appendMarkdown(`**Recorded Clang trace cost — line ${lineNumber}**\n\n`);
  markdown.appendText("Recorded source positions; this trace does not verify the current source revision.\n\n");
  markdown.appendMarkdown(`Color: **${colorDescription}**\n\n`);
  const constexprLine = line.constexpr;
  if (constexprLine) {
    markdown.appendMarkdown(
      `Constexpr: **${formatNumber(constexprLine.costSteps)} total steps** · folded: ${foldedSummary(constexprLine.costFoldedSteps, constexprLine.costSteps)} · maximum depth: **${formatNumber(constexprLine.costMaxDepth)}**\n\n`,
    );
    if (constexprLine.visitCount > 1) {
      markdown.appendMarkdown(
        `${constexprLine.visitCount} ${constexprLine.visitKind} · min/average/max: **${formatNumber(constexprLine.minSteps)} / ${formatNumber(constexprLine.averageSteps)} / ${formatNumber(constexprLine.maxSteps)} steps**\n\n`,
      );
    }
    if (constexprLine.expressions.length > 0) {
      if (constexprLine.operations > 0) {
        markdown.appendMarkdown(
          `Bytecode spelled directly here: ${formatNumber(constexprLine.steps)} steps; inclusive expression costs are shown below.\n\n`,
        );
      }
      markdown.appendMarkdown("**Expressions starting here**\n\n");
      for (const expression of constexprLine.expressions) {
        const range = expression.endLine === expression.line
          ? `${expression.line}:${expression.column}-${expression.endColumn}`
          : `${expression.line}:${expression.column}-${expression.endLine}:${expression.endColumn}`;
        markdown.appendMarkdown(`\`${inlineCode(expression.name)}\` (${range})  \n`);
        const folded = expression.foldedSteps > 0
          ? ` · folded: ${foldedSummary(expression.foldedSteps, expression.totalSteps)}`
          : "";
        const foldUses = expression.foldCount > 0
          ? ` · ${expression.foldCount} fold computation${expression.foldCount === 1 ? "" : "s"}, ${expression.recallCount} range-matched recall${expression.recallCount === 1 ? "" : "s"}`
          : "";
        if (expression.count === 1) {
          markdown.appendMarkdown(
            `**${formatNumber(expression.totalSteps)} steps**${folded}${foldUses} · maximum depth ${formatNumber(expression.maxDepth)}\n\n`,
          );
        } else {
          markdown.appendMarkdown(
            `${expression.count} evaluations · **${formatNumber(expression.totalSteps)} total** · min/average/max: **${formatNumber(expression.minSteps)} / ${formatNumber(expression.averageSteps)} / ${formatNumber(expression.maxSteps)} steps**${folded}${foldUses} · maximum depth ${formatNumber(expression.maxDepth)}\n\n`,
          );
        }
        const correlated = line.compile?.compileEvents.filter(
          (event) => event.column === expression.column &&
            event.endLine === expression.endLine &&
            event.endColumn === expression.endColumn &&
            event.name.startsWith("Evaluate"),
        ) ?? [];
        if (correlated.length > 0) {
          const time = correlated.reduce((sum, event) => sum + event.totalUs, 0);
          markdown.appendMarkdown(
            `Correlated compiler evaluation time at the same source range: **${formatDuration(time)}**\n\n`,
          );
        }
      }
    } else {
      markdown.appendMarkdown(`${constexprLine.operations} traced bytecode operations occurred here.\n\n`);
    }
  }
  if (line.compile) {
    markdown.appendMarkdown(`**Compiler wall time at this source location: ${formatDuration(line.compile.compileTimeUs)}**\n\n`);
    for (const event of line.compile.compileEvents) {
      if (event.count === 1) {
        markdown.appendMarkdown(`\`${inlineCode(event.name)}\`: ${formatDuration(event.totalUs)}\n\n`);
      } else {
        markdown.appendMarkdown(
          `\`${inlineCode(event.name)}\`: ${event.count} occurrences · ${formatDuration(event.totalUs)} total · min/average/max ${formatDuration(event.minUs)} / ${formatDuration(event.averageUs)} / ${formatDuration(event.maxUs)}\n\n`,
        );
      }
    }
  }
  if (line.include) {
    markdown.appendMarkdown(
      `**Include:** \`${inlineCode(line.include.spelling)}\`  \n` +
      `Frontend time: **${formatDuration(line.include.durationUs)}** · correlated constexpr work in this header tree: **${formatNumber(line.include.constexprSteps)} steps** (${formatNumber(line.include.foldedSteps)} folded)`,
    );
  }
  return markdown;
}

function includeLines(document: vscode.TextDocument, ftimeAnalysis: FtimeAnalysis | undefined, constexprAnalysis: TraceAnalysis | undefined) {
  const result = new Map<number, IncludeCost>();
  if (!ftimeAnalysis) return result;
  for (let index = 0; index < document.lineCount; ++index) {
    const text = document.lineAt(index).text;
    const match = /^\s*#\s*include\s*[<"]([^>"]+)[>"]/.exec(text);
    if (!match?.[1]) continue;
    const spelling = match[1].replaceAll("\\", "/");
    const include = ftimeAnalysis.directIncludes.find((candidate) => {
      const file = candidate.file.replaceAll("\\", "/");
      return file === spelling || file.endsWith(`/${spelling}`);
    });
    if (!include) continue;
    let constexprSteps = 0;
    let foldedSteps = 0;
    for (const file of include.descendantFiles) {
      const stats = constexprAnalysis?.fileStats.get(file);
      constexprSteps += stats?.steps ?? 0;
      foldedSteps += stats?.foldedSteps ?? 0;
    }
    result.set(index + 1, {
      spelling,
      durationUs: include.durationUs,
      constexprSteps,
      foldedSteps,
    });
  }
  return result;
}

function applyTraceDecorations(editors: readonly vscode.TextEditor[], state: TraceState, decorationType: vscode.TextEditorDecorationType) {
  for (const editor of editors) {
    const file = normalizedSourcePath(editor.document.uri.fsPath), digest = sourceDigest(editor.document.getText());
    const constexprCurrent = state.constexprRevisions.allows(file, digest, editor.document.isDirty);
    const ftimeCurrent = state.ftimeRevisions.allows(file, digest, editor.document.isDirty);
    const settings = configurationFor(
      vscode.workspace.getWorkspaceFolder(editor.document.uri),
    );
    const metric = settings.get<string>("traceColorMetric", "steps");
    const aggregation = settings.get<string>("traceCostAggregation", "average");
    const replayFoldRecalls =
      settings.get<string>("traceFoldRecallWeight", "once") === "reevaluate";
    const greenLimit = metric === "maximumDepth"
      ? settings.get("traceDepthGreenThreshold", 1)
      : settings.get("traceStepGreenThreshold", 1);
    const redLimit = metric === "maximumDepth"
      ? settings.get("traceDepthRedThreshold", 12)
      : metric === "compileTime"
        ? settings.get("traceCompileTimeRedThreshold", 10000)
      : settings.get("traceStepRedThreshold", 100);
    const effectiveGreenLimit = metric === "compileTime"
      ? settings.get("traceCompileTimeGreenThreshold", 100)
      : greenLimit;
    const sourcePath = normalizedSourcePath(editor.document.uri.fsPath);
    const constexprLines = constexprCurrent ? state.constexprAnalysis?.files.get(sourcePath) : undefined;
    const compileLines = ftimeCurrent ? state.ftimeAnalysis?.files.get(sourcePath) : undefined;
    const includes = includeLines(
      editor.document,
      ftimeCurrent ? state.ftimeAnalysis : undefined,
      constexprCurrent ? state.constexprAnalysis : undefined,
    );
    const lineNumbers = new Set([
      ...(constexprLines?.keys() ?? []),
      ...(compileLines?.keys() ?? []),
      ...includes.keys(),
    ]);
    const decorations = [];
    for (const lineNumber of lineNumbers) {
      const line = {
        constexpr: constexprLines?.get(lineNumber),
        compile: compileLines?.get(lineNumber),
        include: includes.get(lineNumber),
      };
      if (lineNumber < 1 || lineNumber > editor.document.lineCount) {
        continue;
      }
      let value;
      let colorDescription;
      if (metric === "maximumDepth") {
        value = line.constexpr?.costMaxDepth ?? 0;
        colorDescription = `maximum stack depth (${formatNumber(value)})`;
      } else if (metric === "compileTime") {
        const compileTotal = line.include?.durationUs ??
          line.compile?.compileTimeUs ?? 0;
        const compileCount = line.compile?.compileEvents.reduce(
          (sum, event) => sum + event.count, 0,
        ) ?? 1;
        value = aggregation === "average"
          ? compileTotal / Math.max(1, compileCount)
          : compileTotal;
        colorDescription = `${aggregation} compiler time (${formatDuration(value)})`;
      } else {
        const total = replayFoldRecalls
          ? line.constexpr?.replayedCostSteps ?? line.include?.constexprSteps ?? 0
          : line.constexpr?.costSteps ?? line.include?.constexprSteps ?? 0;
        value = aggregation === "average"
          ? (replayFoldRecalls
            ? line.constexpr?.replayedAverageSteps
            : line.constexpr?.averageSteps) ?? total
          : total;
        colorDescription = `${aggregation} constexpr steps (${formatNumber(value)}; range-matched recalls ${replayFoldRecalls ? "weighted by fold steps" : "use recorded weight"})`;
      }
      decorations.push({
        range: new vscode.Range(lineNumber - 1, 0, lineNumber - 1, 0),
        hoverMessage: traceHover(line, lineNumber, colorDescription),
        renderOptions: {
          before: {
            contentText: " ",
            backgroundColor: traceColor(value, effectiveGreenLimit, redLimit),
            width: "0.3em",
            height: "100%",
            margin: "0 0.55em 0 0",
          },
        },
      });
    }
    editor.setDecorations(decorationType, decorations);
  }
}

async function loadTraceFile(traceUri: vscode.Uri, state: TraceState, logger: Logger) {
  let contents;
  let kind;
  try {
    contents = await fs.promises.readFile(traceUri.fsPath, "utf8");
    kind = detectTraceKind(contents);
    if (kind === "constexpr") {
      state.constexprAnalysis = analyzeTrace(contents);
      state.constexprUri = traceUri;
    } else if (kind === "ftime") {
      state.ftimeAnalysis = analyzeFtimeTrace(contents, path.dirname(traceUri.fsPath));
      state.ftimeUri = traceUri;
    } else {
      throw new Error("The file is neither a clang-constexpr-debug trace nor a Clang -ftime-trace trace.");
    }
  } catch (error) {
    await offerFailureActions(
      `Could not load Clang trace: ${error instanceof Error ? error.message : String(error)}`,
      logger,
    );
    return undefined;
  }
  if (kind === "constexpr") state.constexprRevisions.clear();
  else state.ftimeRevisions.clear();
  state.refresh();
  if (kind === "constexpr" && state.constexprAnalysis) {
    const analysis = state.constexprAnalysis;
    logger.info(
      `Loaded constexpr trace ${traceUri.fsPath}: ${analysis.evaluationCount} evaluations (${analysis.foldedEvaluationCount} folded), ${analysis.templateInstantiationCount} template instantiations, ${analysis.files.size} source files`,
    );
  } else if (state.ftimeAnalysis) {
    const analysis = state.ftimeAnalysis;
    logger.info(
      `Loaded Clang time trace ${traceUri.fsPath}: ${analysis.includes.length} includes, ${analysis.files.size} source files with located compiler events`,
    );
  }
  return kind;
}

async function openInSpeedscope(traceUri: vscode.Uri, logger: Logger) {
  const folder = vscode.workspace.getWorkspaceFolder(traceUri);
  const configuredPath = configurationFor(folder).get("speedscopePath", "speedscope");
  if (typeof configuredPath !== "string" || configuredPath.trim().length === 0) {
    await offerFailureActions("clang-constexpr.speedscopePath must name the speedscope executable.", logger);
    return;
  }
  const command = expandAdapterPath(configuredPath, folder);
  logger.info(`Opening trace in speedscope: command=${JSON.stringify(command)}, trace=${JSON.stringify(traceUri.fsPath)}`);
  let child;
  try {
    child = childProcess.spawn(command, [traceUri.fsPath], {
      cwd: folder?.uri.fsPath ?? path.dirname(traceUri.fsPath),
      detached: process.platform !== "win32",
      stdio: "ignore",
    });
  } catch (error) {
    await offerFailureActions(`Could not start speedscope: ${error instanceof Error ? error.message : String(error)}`, logger);
    return;
  }
  child.once("error", (error) => {
    logger.error(`Could not start speedscope: ${errorText(error)}`);
    void vscode.window.showErrorMessage(
      "Could not start speedscope. Install it with 'npm install -g speedscope' or configure clang-constexpr.speedscopePath.",
      "Show Logs",
    ).then((action) => action === "Show Logs" && logger.show());
  });
  child.unref();
}

async function chooseAndOpenTrace(state: TraceState, logger: Logger) {
  const selected = await vscode.window.showOpenDialog({
    canSelectMany: true,
    filters: { "Chrome trace JSON": ["json"] },
    openLabel: "Open Clang Trace(s)",
  });
  for (const traceUri of selected ?? []) {
    if (await loadTraceFile(traceUri, state, logger)) {
      await openInSpeedscope(traceUri, logger);
    }
  }
}

function runTraceGenerator(command: string, args: string[], cwd: string, logger: Logger, token: vscode.CancellationToken): Promise<boolean> {
  return new Promise<boolean>((resolve, reject) => {
    logger.info(`Generating constexpr trace: command=${JSON.stringify(command)}, args=${JSON.stringify(args)}, cwd=${JSON.stringify(cwd)}`);
    const child = childProcess.spawn(command, args, { cwd, windowsHide: true });
    let stdout = "";
    let stderr = "";
    child.stdout.on("data", (chunk) => { stdout += chunk.toString(); });
    child.stderr.on("data", (chunk) => { stderr += chunk.toString(); });
    const cancellation = token.onCancellationRequested(() => child.kill());
    child.once("error", (error) => {
      cancellation.dispose();
      reject(error);
    });
    child.once("close", (code, signal) => {
      cancellation.dispose();
      if (stdout.trim()) {
        for (const line of stdout.trimEnd().split("\n")) logger.info(line);
      }
      if (stderr.trim()) {
        for (const line of stderr.trimEnd().split("\n")) logger.error(line);
      }
      if (token.isCancellationRequested) {
        resolve(false);
      } else if (code === 0) {
        resolve(true);
      } else {
        reject(new Error(`clang-constexpr-debug exited with code ${String(code)}${signal ? ` (${signal})` : ""}`));
      }
    });
  });
}

async function generateTrace(state: TraceState, logger: Logger) {
  const document = activeSourceDocument();
  if (!document) {
    await offerFailureActions("Open a saved C or C++ source file before generating a constexpr trace.", logger);
    return;
  }
  if (document.isDirty && !await document.save()) {
    await offerFailureActions("Save the source file before generating a constexpr trace.", logger);
    return;
  }
  const parsed = path.parse(document.uri.fsPath);
  const outputUri = await vscode.window.showSaveDialog({
    defaultUri: vscode.Uri.file(path.join(parsed.dir, `${parsed.name}.constexpr-trace.json`)),
    filters: { "Chrome trace JSON": ["json"] },
    saveLabel: "Generate Clang Traces",
  });
  if (!outputUri) {
    return;
  }
  const output = path.parse(outputUri.fsPath);
  const ftimeBase = output.base.endsWith(".constexpr-trace.json")
    ? `${output.base.slice(0, -".constexpr-trace.json".length)}.ftime-trace.json`
    : `${output.name}.ftime-trace.json`;
  const ftimeUri = vscode.Uri.file(path.join(output.dir, ftimeBase));
  const folder = vscode.workspace.getWorkspaceFolder(document.uri);
  const settings = configurationFor(folder);
  const configuredPath = settings.get("debugAdapterPath", DEFAULT_ADAPTER);
  if (typeof configuredPath !== "string" || configuredPath.trim().length === 0) {
    await offerFailureActions(
      "clang-constexpr.debugAdapterPath must name the clang-constexpr-debug executable.",
      logger,
    );
    return;
  }
  const command = expandAdapterPath(configuredPath, folder);
  const clangArguments = settings.get<string[]>("defaultArguments", []);
  if (!Array.isArray(clangArguments) ||
      clangArguments.some((argument) => typeof argument !== "string")) {
    await offerFailureActions(
      "clang-constexpr.defaultArguments must be an array of strings.",
      logger,
    );
    return;
  }
  let effectiveArguments = clangArguments.length > 0
    ? clangArguments
    : document.languageId === "cpp" ? ["-std=c++20"] : [];
  effectiveArguments = effectiveArguments.filter(
    (argument) => !argument.startsWith("-ftime-trace"),
  );
  const ftimeGranularity = settings.get("ftimeTraceGranularity", 0);
  if (!Number.isInteger(ftimeGranularity) || ftimeGranularity < 0) {
    await offerFailureActions(
      "clang-constexpr.ftimeTraceGranularity must be a non-negative integer.",
      logger,
    );
    return;
  }
  effectiveArguments.push(
    `-ftime-trace=${ftimeUri.fsPath}`,
    `-ftime-trace-granularity=${ftimeGranularity}`,
  );
  if (settings.get("ftimeTraceVerbose", true)) {
    effectiveArguments.push("-ftime-trace-verbose");
  }
  try {
    await fs.promises.access(ftimeUri.fsPath, fs.constants.F_OK);
    const overwrite = await vscode.window.showWarningMessage(
      `The companion time trace already exists: ${ftimeUri.fsPath}`,
      { modal: true },
      "Overwrite",
    );
    if (overwrite !== "Overwrite") return;
  } catch (error) {
    if (!object(error) || error.code !== "ENOENT") {
      await offerFailureActions(
        `Could not check the companion time-trace path: ${errorText(error)}`,
        logger,
      );
      return;
    }
  }
  const cwd = folder?.uri.fsPath ?? parsed.dir;
  const args = [`--output=${outputUri.fsPath}`, document.uri.fsPath, "--", ...effectiveArguments];
  let generated;
  try {
    generated = await vscode.window.withProgress({
      location: vscode.ProgressLocation.Notification,
      title: `Generating Clang traces for ${parsed.base}`,
      cancellable: true,
    }, (_progress, token) => runTraceGenerator(command, args, cwd, logger, token));
  } catch (error) {
    await offerFailureActions(
      `Constexpr trace generation failed: ${error instanceof Error ? error.message : String(error)}`,
      logger,
    );
    return;
  }
  if (!generated || !await loadTraceFile(outputUri, state, logger)) {
    return;
  }
  if (!await loadTraceFile(ftimeUri, state, logger)) {
    return;
  }
  if (settings.get("openSpeedscopeAfterGeneration", true)) {
    await openInSpeedscope(outputUri, logger);
    await openInSpeedscope(ftimeUri, logger);
  }
}

export { applyTraceDecorations, chooseAndOpenTrace, generateTrace };
