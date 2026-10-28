"use strict";

const fs = require("node:fs");
const os = require("node:os");
const path = require("node:path");
const childProcess = require("node:child_process");
const vscode = require("vscode");
const { ConstexprDisassemblyView } = require("./disassemblyView");
const { ConstexprMemoryView } = require("./memoryView");
const {
  analyzeFtimeTrace,
  analyzeTrace,
  detectTraceKind,
  normalizedSourcePath,
} = require("./trace");

const DEBUG_TYPE = "clang-constexpr";
const CONFIG_SECTION = "clang-constexpr";
const DEFAULT_ADAPTER =
  process.platform === "win32"
    ? "clang-constexpr-debug.exe"
    : "clang-constexpr-debug";

class ExtensionLogger {
  constructor(channel) {
    this.channel = channel;
  }

  write(level, message) {
    this.channel.appendLine(
      `${new Date().toISOString()} [${level}] ${message}`,
    );
  }

  info(message) {
    this.write("info", message);
  }

  error(message) {
    this.write("error", message);
  }

  show() {
    this.channel.show(true);
  }

  dap(direction, message, folder) {
    const trace = configurationFor(folder).get("trace", "off");
    if (trace === "off") {
      return;
    }
    if (trace === "verbose") {
      let body;
      try {
        body = JSON.stringify(message);
      } catch {
        body = "<message could not be serialized>";
      }
      this.write("dap", `${direction} ${body}`);
      return;
    }
    this.write("dap", `${direction} ${describeDAPMessage(message)}`);
  }

  adapterOutput(message) {
    if (message?.type !== "event" || message.event !== "output") {
      return;
    }
    const output = message.body?.output;
    if (typeof output !== "string" || output.length === 0) {
      return;
    }
    const level = message.body?.category === "stderr" ? "error" : "adapter";
    for (const line of output.trimEnd().split("\n")) {
      this.write(level, line);
    }
  }
}

function describeDAPMessage(message) {
  if (!message || typeof message !== "object") {
    return String(message);
  }
  if (message.type === "request") {
    return `request #${message.seq ?? "?"}: ${message.command ?? "<unknown>"}`;
  }
  if (message.type === "response") {
    const outcome = message.success ? "success" : `failure: ${message.message ?? "unknown error"}`;
    return `response #${message.seq ?? "?"} to #${message.request_seq ?? "?"}: ${message.command ?? "<unknown>"} (${outcome})`;
  }
  if (message.type === "event") {
    return `event #${message.seq ?? "?"}: ${message.event ?? "<unknown>"}`;
  }
  return `message: ${message.type ?? "<unknown>"}`;
}

function errorText(error) {
  return error instanceof Error ? error.stack ?? error.message : String(error);
}

function configurationFor(folder) {
  return vscode.workspace.getConfiguration(CONFIG_SECTION, folder?.uri);
}

function activeSourceDocument() {
  const editor = vscode.window.activeTextEditor;
  if (!editor || editor.document.uri.scheme !== "file") {
    return undefined;
  }
  if (editor.document.languageId !== "c" && editor.document.languageId !== "cpp") {
    return undefined;
  }
  return editor.document;
}

function defaultConfiguration(folder, document) {
  const settings = configurationFor(folder);
  const sourcePath = document?.uri.fsPath ?? "${file}";
  const workingDirectory = folder?.uri.fsPath ??
    (document ? path.dirname(document.uri.fsPath) : "${workspaceFolder}");
  const configuredArguments = settings.get("defaultArguments", []);
  const args = configuredArguments.length > 0
    ? configuredArguments
    : document?.languageId === "cpp" ? ["-std=c++20"] : [];

  return {
    type: DEBUG_TYPE,
    request: "launch",
    name: "Debug constexpr in current file",
    program: sourcePath,
    cwd: workingDirectory,
    args,
    stopOnEntry: settings.get("defaultStopOnEntry", false),
    skipStandardLibrary: settings.get("defaultSkipStandardLibrary", false),
    skipTemplateInstantiations:
      settings.get("defaultSkipTemplateInstantiations", false),
    stepGranularity: settings.get("defaultStepGranularity", "expression"),
    opcodeEvents: true,
  };
}

class ConstexprDebugConfigurationProvider {
  constructor(logger) {
    this.logger = logger;
  }

  provideDebugConfigurations(folder) {
    return [defaultConfiguration(folder, activeSourceDocument())];
  }

  resolveDebugConfiguration(folder, config) {
    if (!config.type && !config.request && !config.name) {
      config = defaultConfiguration(folder, activeSourceDocument());
    }

    config.type ??= DEBUG_TYPE;
    config.request ??= "launch";
    config.name ??= "Debug constexpr";

    if (config.request !== "launch") {
      this.logger.error(`Unsupported debug request: ${String(config.request)}`);
      vscode.window.showErrorMessage(
        "metadbg supports launch configurations only.",
      );
      return undefined;
    }

    if (!config.program) {
      const document = activeSourceDocument();
      if (!document) {
        this.logger.error("No source file was supplied and no saved C/C++ editor is active.");
        vscode.window.showErrorMessage(
          "Set 'program' to a C or C++ source file, or open one before starting the debugger.",
        );
        return undefined;
      }
      config.program = document.uri.fsPath;
    }

    const settings = configurationFor(folder);
    if (config.cwd === undefined) {
      const document = activeSourceDocument();
      config.cwd = folder?.uri.fsPath ??
        (path.isAbsolute(config.program)
          ? path.dirname(config.program)
          : document && path.dirname(document.uri.fsPath));
    }
    if (config.args === undefined) {
      const configuredArguments = settings.get("defaultArguments", []);
      config.args = configuredArguments.length > 0
        ? configuredArguments
        : activeSourceDocument()?.languageId === "cpp" ? ["-std=c++20"] : [];
    }
    config.stopOnEntry ??= settings.get("defaultStopOnEntry", false);
    config.skipStandardLibrary ??=
      settings.get("defaultSkipStandardLibrary", false);
    config.skipTemplateInstantiations ??=
      settings.get("defaultSkipTemplateInstantiations", false);
    config.stepGranularity ??= settings.get("defaultStepGranularity", "expression");
    config.opcodeEvents ??= true;
    this.logger.info(
      `Resolved launch configuration: program=${JSON.stringify(config.program)}, cwd=${JSON.stringify(config.cwd)}, arguments=${Array.isArray(config.args) ? config.args.length : "invalid"}, stopOnEntry=${String(config.stopOnEntry)}, skipStandardLibrary=${String(config.skipStandardLibrary)}, skipTemplateInstantiations=${String(config.skipTemplateInstantiations)}`,
    );
    return config;
  }

  async resolveDebugConfigurationWithSubstitutedVariables(_folder, config) {
    if (typeof config.program !== "string" || config.program.length === 0) {
      this.logger.error("Launch validation failed: 'program' is not a source-file path.");
      vscode.window.showErrorMessage(
        "The clang-constexpr launch property 'program' must be a source-file path.",
      );
      return undefined;
    }
    if (!Array.isArray(config.args) || config.args.some((arg) => typeof arg !== "string")) {
      this.logger.error("Launch validation failed: 'args' is not an array of strings.");
      vscode.window.showErrorMessage(
        "The clang-constexpr launch property 'args' must be an array of strings.",
      );
      return undefined;
    }
    if (config.cwd !== undefined && typeof config.cwd !== "string") {
      this.logger.error("Launch validation failed: 'cwd' is not a path.");
      vscode.window.showErrorMessage(
        "The clang-constexpr launch property 'cwd' must be a path.",
      );
      return undefined;
    }
    if (typeof config.stopOnEntry !== "boolean") {
      this.logger.error("Launch validation failed: 'stopOnEntry' is not a boolean.");
      vscode.window.showErrorMessage(
        "The clang-constexpr launch property 'stopOnEntry' must be a boolean.",
      );
      return undefined;
    }
    if (typeof config.skipStandardLibrary !== "boolean") {
      this.logger.error("Launch validation failed: 'skipStandardLibrary' is not a boolean.");
      vscode.window.showErrorMessage(
        "The clang-constexpr launch property 'skipStandardLibrary' must be a boolean.",
      );
      return undefined;
    }
    if (typeof config.skipTemplateInstantiations !== "boolean") {
      this.logger.error("Launch validation failed: 'skipTemplateInstantiations' is not a boolean.");
      vscode.window.showErrorMessage(
        "The clang-constexpr launch property 'skipTemplateInstantiations' must be a boolean.",
      );
      return undefined;
    }
    if (config.stepGranularity !== "expression" &&
        config.stepGranularity !== "opcode") {
      this.logger.error("Launch validation failed: 'stepGranularity' is invalid.");
      vscode.window.showErrorMessage(
        "The clang-constexpr launch property 'stepGranularity' must be 'expression' or 'opcode'.",
      );
      return undefined;
    }
    if (typeof config.opcodeEvents !== "boolean") {
      vscode.window.showErrorMessage(
        "The clang-constexpr launch property 'opcodeEvents' must be a boolean.",
      );
      return undefined;
    }
    return config;
  }
}

function expandAdapterPath(value, folder) {
  let result = value || DEFAULT_ADAPTER;
  if (result === "~" || result.startsWith(`~${path.sep}`)) {
    result = path.join(os.homedir(), result.slice(2));
  }
  if (folder) {
    result = result.replaceAll("${workspaceFolder}", folder.uri.fsPath);
  }
  result = result.replaceAll(/\$\{env:([^}]+)\}/g, (_match, name) => process.env[name] ?? "");
  if (looksLikePath(result) && !path.isAbsolute(result)) {
    result = path.resolve(folder?.uri.fsPath ?? process.cwd(), result);
  }
  return result;
}

function looksLikePath(command) {
  return path.isAbsolute(command) || command.includes("/") || command.includes("\\");
}

class ConstexprDebugAdapterDescriptorFactory {
  constructor(logger) {
    this.logger = logger;
  }

  async createDebugAdapterDescriptor(session) {
    const configuredPath = session.configuration.debugAdapterPath ??
      configurationFor(session.workspaceFolder).get("debugAdapterPath", DEFAULT_ADAPTER);
    if (typeof configuredPath !== "string" || configuredPath.trim().length === 0) {
      this.logger.error("The configured debug adapter path is empty or is not a string.");
      throw new Error(
        "clang-constexpr.debugAdapterPath must name the clang-constexpr-debug executable.",
      );
    }

    const command = expandAdapterPath(configuredPath, session.workspaceFolder);
    if (looksLikePath(command)) {
      try {
        await fs.promises.access(
          command,
          process.platform === "win32" ? fs.constants.F_OK : fs.constants.X_OK,
        );
      } catch {
        this.logger.error(`Debug adapter is not executable: ${command}`);
        this.logger.show();
        throw new Error(
          `The clang constexpr debug adapter is not executable: ${command}`,
        );
      }
    }

    const options = {};
    if (session.workspaceFolder) {
      options.cwd = session.workspaceFolder.uri.fsPath;
    }
    const resolution = looksLikePath(command)
      ? "configured path"
      : "executable name resolved through PATH";
    this.logger.info(
      `Starting adapter: command=${JSON.stringify(command)}, args=["--dap"], cwd=${JSON.stringify(options.cwd)}, resolution=${resolution}`,
    );
    return new vscode.DebugAdapterExecutable(command, ["--dap"], options);
  }
}

class ConstexprDebugAdapterTrackerFactory {
  constructor(logger, onEvaluationRoot, onStopped, onContinued) {
    this.logger = logger;
    this.onEvaluationRoot = onEvaluationRoot;
    this.onStopped = onStopped;
    this.onContinued = onContinued;
  }

  createDebugAdapterTracker(session) {
    const label = `${session.name} (${session.id})`;
    let disconnectRequested = false;
    let terminated = false;
    let exitCode;
    let hitBreakpoint = false;
    return {
      onWillStartSession: () =>
        this.logger.info(`Debug session starting: ${label}`),
      onWillReceiveMessage: (message) => {
        if (message?.type === "request" && message.command === "disconnect") {
          disconnectRequested = true;
        }
        if (message?.type === "request" &&
            ["continue", "next", "stepIn", "stepOut"].includes(message.command)) {
          this.onEvaluationRoot(session, undefined);
          this.onContinued(session);
        }
        this.logger.dap("client -> adapter", message, session.workspaceFolder);
      },
      onDidSendMessage: (message) => {
        this.logger.adapterOutput(message);
        this.logger.dap("adapter -> client", message, session.workspaceFolder);
        if (message?.type !== "event") {
          return;
        }
        if (message.event === "stopped" && message.body?.reason === "breakpoint") {
          hitBreakpoint = true;
        }
        if (message.event === "stopped") {
          this.onEvaluationRoot(session,
            message.body?.clangConstexprEvaluationRoot);
          this.onStopped(session);
        } else if (message.event === "exited") {
          exitCode = message.body?.exitCode;
        } else if (message.event === "terminated") {
          this.onEvaluationRoot(session, undefined);
          terminated = true;
          if (exitCode === 0 && !hitBreakpoint && !disconnectRequested) {
            void vscode.window.showInformationMessage(
              "Clang constexpr evaluation completed without hitting a breakpoint.",
            );
          }
        }
      },
      onWillStopSession: () =>
        this.logger.info(`Debug session stopping: ${label}`),
      onError: (error) => {
        if (terminated || disconnectRequested) {
          this.logger.info(
            `Ignoring debug transport shutdown for ${label}: ${error instanceof Error ? error.message : String(error)}`,
          );
          return;
        }
        this.logger.error(`Debug adapter error for ${label}: ${errorText(error)}`);
        this.logger.show();
      },
      onExit: (code, signal) => {
        const message = `Debug adapter exited for ${label}: code=${String(code)}, signal=${String(signal)}`;
        if (code !== undefined && code !== 0) {
          this.logger.error(message);
          this.logger.show();
        } else {
          this.logger.info(message);
        }
      },
    };
  }
}

async function offerFailureActions(message, logger) {
  logger.error(message);
  const action = await vscode.window.showErrorMessage(
    message,
    "Show Logs",
    "Open Adapter Setting",
  );
  if (action === "Show Logs") {
    logger.show();
  } else if (action === "Open Adapter Setting") {
    await vscode.commands.executeCommand(
      "workbench.action.openSettings",
      "clang-constexpr.debugAdapterPath",
    );
  }
}

async function debugCurrentFile(logger) {
  const document = activeSourceDocument();
  if (!document) {
    await offerFailureActions(
      "Open a saved C or C++ source file before running the constexpr debugger.",
      logger,
    );
    return;
  }

  const folder = vscode.workspace.getWorkspaceFolder(document.uri);
  logger.info(`Starting current-file debug command for ${document.uri.fsPath}`);
  let started;
  try {
    started = await vscode.debug.startDebugging(
      folder,
      defaultConfiguration(folder, document),
    );
  } catch (error) {
    logger.error(`Debug startup threw an exception: ${errorText(error)}`);
    await offerFailureActions(
      `The Clang constexpr debug session could not be started: ${error instanceof Error ? error.message : String(error)}`,
      logger,
    );
    return;
  }
  if (!started) {
    await offerFailureActions(
      "The Clang constexpr debug session could not be started.",
      logger,
    );
  }
}

function applyInlineResultDecorations(editors, results, decorationType) {
  for (const editor of editors) {
    const sourceResults = results.get(
      normalizedSourcePath(editor.document.uri.fsPath),
    );
    const decorations = [];
    if (sourceResults) {
      for (const [line, resultsOnLine] of sourceResults) {
        if (line < 1 || line > editor.document.lineCount) {
          continue;
        }
        const lineResults = [...resultsOnLine.values()].sort(
          (left, right) => left.column - right.column,
        );
        const displayedByValue = new Map();
        const displayPriority = { folded: 1, evaluation: 2, staticAssert: 3 };
        for (const result of lineResults) {
          if (!(result.kind in displayPriority)) {
            continue;
          }
          const displayKey = `${result.expression}\0${result.value}`;
          const previous = displayedByValue.get(displayKey);
          if (!previous ||
              displayPriority[result.kind] > displayPriority[previous.kind]) {
            displayedByValue.set(displayKey, result);
          }
        }
        const displayedResults = [...displayedByValue.values()].sort(
          (left, right) => left.column - right.column,
        );
        if (displayedResults.length === 0) {
          continue;
        }
        const contentText = displayedResults
          .map((result) => result.kind === "folded"
            ? `${result.expression} could be folded to ${result.value}`
            : `${result.expression} evaluated to ${result.value}`)
          .join("  ·  ");
        const hasFalse = displayedResults.some(
          (result) => result.kind !== "folded" && result.value === "false",
        );
        const hasTrue = displayedResults.some(
          (result) => result.kind !== "folded" && result.value === "true",
        );
        const color = hasFalse
          ? "rgba(248, 81, 73, 0.95)"
          : hasTrue
            ? "rgba(46, 160, 67, 0.95)"
            : new vscode.ThemeColor("editorCodeLens.foreground");
        const hoverPriority = {
          folded: 1,
          conditional: 2,
          call: 3,
          evaluation: 4,
          staticAssert: 5,
        };
        const hoverByValue = new Map();
        for (const result of lineResults) {
          const hoverKey = `${result.expression}\0${result.value}`;
          const previous = hoverByValue.get(hoverKey);
          if (!previous ||
              (hoverPriority[result.kind] ?? 0) >
                (hoverPriority[previous.kind] ?? 0)) {
            hoverByValue.set(hoverKey, result);
          }
        }
        decorations.push({
          range: editor.document.lineAt(line - 1).range,
          hoverMessage: [...hoverByValue.values()].map((result) => {
            if (result.kind === "call") {
              return `${result.expression} returned ${result.value}`;
            }
            if (result.kind === "folded") {
              return `${result.expression} could be folded to ${result.value}`;
            }
            return `${result.expression} evaluated to ${result.value}`;
          }).join("\n\n"),
          renderOptions: { after: { contentText, color } },
        });
      }
    }
    editor.setDecorations(decorationType, decorations);
  }
}

function applyEvaluationRootDecorations(editors, roots, decorationType) {
  for (const editor of editors) {
    const sourcePath = normalizedSourcePath(editor.document.uri.fsPath);
    const decorations = [];
    for (const root of roots.values()) {
      if (normalizedSourcePath(root?.source?.path ?? "") !== sourcePath ||
          !Number.isInteger(root?.line) || !Number.isInteger(root?.column) ||
          !Number.isInteger(root?.endLine) ||
          !Number.isInteger(root?.endColumn)) continue;
      decorations.push(new vscode.Range(
        root.line - 1, root.column - 1,
        root.endLine - 1, root.endColumn - 1,
      ));
    }
    editor.setDecorations(decorationType, decorations);
  }
}

function formatNumber(value) {
  return Number.isInteger(value) ? String(value) : value.toFixed(1);
}

function formatDuration(microseconds) {
  return microseconds >= 1000
    ? `${formatNumber(microseconds / 1000)} ms`
    : `${formatNumber(microseconds)} µs`;
}

function inlineCode(value) {
  return String(value).replaceAll("\\", "\\\\").replaceAll("`", "\\`");
}

function traceColor(value, greenLimit, redLimit) {
  const low = Math.min(greenLimit, redLimit);
  const high = Math.max(greenLimit, redLimit);
  const ratio = high === low ? (value >= high ? 1 : 0) :
    Math.max(0, Math.min(1, (value - low) / (high - low)));
  const hue = Math.round(120 * (1 - ratio));
  return `hsl(${hue}, 72%, 48%)`;
}

function foldedSummary(folded, total) {
  const percentage = total > 0 ? folded * 100 / total : 0;
  return `${formatNumber(folded)} steps (${formatNumber(percentage)}%)`;
}

function traceHover(line, lineNumber, colorDescription) {
  const markdown = new vscode.MarkdownString(undefined, true);
  markdown.appendMarkdown(`**Clang trace cost — line ${lineNumber}**\n\n`);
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
          ? ` · ${expression.foldCount} fold computation${expression.foldCount === 1 ? "" : "s"}, ${expression.recallCount} cached recall${expression.recallCount === 1 ? "" : "s"}`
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

function includeLines(document, ftimeAnalysis, constexprAnalysis) {
  const result = new Map();
  if (!ftimeAnalysis) return result;
  for (let index = 0; index < document.lineCount; ++index) {
    const text = document.lineAt(index).text;
    const match = /^\s*#\s*include\s*[<"]([^>"]+)[>"]/.exec(text);
    if (!match) continue;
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

function applyTraceDecorations(editors, state, decorationType) {
  for (const editor of editors) {
    const settings = configurationFor(
      vscode.workspace.getWorkspaceFolder(editor.document.uri),
    );
    const metric = settings.get("traceColorMetric", "steps");
    const aggregation = settings.get("traceCostAggregation", "average");
    const replayFoldRecalls =
      settings.get("traceFoldRecallWeight", "once") === "reevaluate";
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
    const constexprLines = state.constexprAnalysis?.files.get(sourcePath);
    const compileLines = state.ftimeAnalysis?.files.get(sourcePath);
    const includes = includeLines(
      editor.document,
      state.ftimeAnalysis,
      state.constexprAnalysis,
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
        colorDescription = `${aggregation} constexpr steps (${formatNumber(value)}; cached folds ${replayFoldRecalls ? "weighted as reevaluation" : "counted once"})`;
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

async function loadTraceFile(traceUri, state, logger) {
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
  state.refresh();
  if (kind === "constexpr") {
    const analysis = state.constexprAnalysis;
    logger.info(
      `Loaded constexpr trace ${traceUri.fsPath}: ${analysis.evaluationCount} evaluations (${analysis.foldedEvaluationCount} folded), ${analysis.templateInstantiationCount} template instantiations, ${analysis.files.size} source files`,
    );
  } else {
    const analysis = state.ftimeAnalysis;
    logger.info(
      `Loaded Clang time trace ${traceUri.fsPath}: ${analysis.includes.length} includes, ${analysis.files.size} source files with located compiler events`,
    );
  }
  return kind;
}

async function openInSpeedscope(traceUri, logger) {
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

async function chooseAndOpenTrace(state, logger) {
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

function runTraceGenerator(command, args, cwd, logger, token) {
  return new Promise((resolve, reject) => {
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

async function generateTrace(state, logger) {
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
  const clangArguments = settings.get("defaultArguments", []);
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
    if (error?.code !== "ENOENT") {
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

function activate(context) {
  const output = vscode.window.createOutputChannel("metadbg");
  const logger = new ExtensionLogger(output);
  const provider = new ConstexprDebugConfigurationProvider(logger);
  const factory = new ConstexprDebugAdapterDescriptorFactory(logger);
  const disassembly = new ConstexprDisassemblyView(context.extensionUri, logger);
  const memory = new ConstexprMemoryView(context.extensionUri, logger);
  const evaluationRootDecoration = vscode.window.createTextEditorDecorationType({
    backgroundColor: new vscode.ThemeColor("editor.wordHighlightStrongBackground"),
    border: "1px solid",
    borderColor: new vscode.ThemeColor("editor.wordHighlightStrongBorder"),
    rangeBehavior: vscode.DecorationRangeBehavior.ClosedClosed,
  });
  const evaluationRoots = new Map();
  const refreshEvaluationRoots = () => applyEvaluationRootDecorations(
    vscode.window.visibleTextEditors,
    evaluationRoots,
    evaluationRootDecoration,
  );
  const trackerFactory = new ConstexprDebugAdapterTrackerFactory(
    logger,
    (session, root) => {
      if (root) evaluationRoots.set(session.id, root);
      else evaluationRoots.delete(session.id);
      refreshEvaluationRoots();
    },
    (session) => void memory.refresh(session),
    (session) => memory.continued(session),
  );
  const inlineResultDecoration = vscode.window.createTextEditorDecorationType({
    after: {
      margin: "0 0 0 1.5em",
      fontStyle: "italic",
    },
  });
  const traceCostDecoration = vscode.window.createTextEditorDecorationType({
    rangeBehavior: vscode.DecorationRangeBehavior.ClosedClosed,
  });
  const inlineResults = new Map();
  const refreshDecorations = () => applyInlineResultDecorations(
    vscode.window.visibleTextEditors,
    inlineResults,
    inlineResultDecoration,
  );
  const traceState = {
    constexprAnalysis: undefined,
    constexprUri: undefined,
    ftimeAnalysis: undefined,
    ftimeUri: undefined,
  };
  traceState.refresh = () => applyTraceDecorations(
    vscode.window.visibleTextEditors,
    traceState,
    traceCostDecoration,
  );

  logger.info("metadbg extension activated.");
  logger.info(
    "Configure the adapter with the 'clang-constexpr.debugAdapterPath' setting; the default executable name is resolved through PATH.",
  );

  context.subscriptions.push(
    output,
    disassembly,
    memory,
    evaluationRootDecoration,
    inlineResultDecoration,
    traceCostDecoration,
    vscode.debug.registerDebugConfigurationProvider(DEBUG_TYPE, provider),
    vscode.debug.registerDebugAdapterDescriptorFactory(DEBUG_TYPE, factory),
    vscode.debug.registerDebugAdapterTrackerFactory(DEBUG_TYPE, trackerFactory),
    vscode.window.registerWebviewViewProvider(
      "clang-constexpr.disassembly",
      disassembly,
      { webviewOptions: { retainContextWhenHidden: true } },
    ),
    vscode.window.registerWebviewViewProvider(
      "clang-constexpr.memory",
      memory,
      { webviewOptions: { retainContextWhenHidden: true } },
    ),
    vscode.commands.registerCommand(
      "clang-constexpr.debugCurrentFile",
      () => debugCurrentFile(logger),
    ),
    vscode.commands.registerCommand("clang-constexpr.showOutput", () =>
      logger.show(),
    ),
    vscode.commands.registerCommand(
      "clang-constexpr.generateTrace",
      () => generateTrace(traceState, logger),
    ),
    vscode.commands.registerCommand(
      "clang-constexpr.openTrace",
      () => chooseAndOpenTrace(traceState, logger),
    ),
    vscode.commands.registerCommand("clang-constexpr.openSettings", () =>
      vscode.commands.executeCommand(
        "workbench.action.openSettings",
        "@ext:tsche.metadbg",
      ),
    ),
    vscode.commands.registerCommand(
      "clang-constexpr.toggleStepGranularity",
      () => disassembly.toggle(),
    ),
    vscode.commands.registerCommand(
      "clang-constexpr.showDisassembly",
      () => vscode.commands.executeCommand("clang-constexpr.disassembly.focus"),
    ),
    vscode.debug.onDidStartDebugSession((session) => {
      if (session.type !== DEBUG_TYPE) {
        return;
      }
      inlineResults.clear();
      evaluationRoots.delete(session.id);
      disassembly.reset(session);
      memory.reset(session);
      refreshDecorations();
    }),
    vscode.debug.onDidTerminateDebugSession((session) => {
      if (session.type === DEBUG_TYPE) {
        disassembly.ended(session);
        memory.ended(session);
        evaluationRoots.delete(session.id);
        refreshEvaluationRoots();
      }
    }),
    vscode.debug.onDidReceiveDebugSessionCustomEvent((event) => {
      if (event.session.type !== DEBUG_TYPE) {
        return;
      }
      if (event.event === "clangConstexpr/opcodes") {
        disassembly.append(event.session, event.body);
        return;
      }
      if (event.event !== "clangConstexpr/inlineResult") return;
      const sourcePath = event.body?.source?.path;
      const line = event.body?.line;
      const column = event.body?.column;
      const value = event.body?.value;
      const kind = event.body?.kind;
      const label = event.body?.label;
      const expression = event.body?.expression;
      if (typeof sourcePath !== "string" || !Number.isInteger(line) ||
          !Number.isInteger(column) || typeof value !== "string" ||
          typeof kind !== "string" || typeof label !== "string" ||
          typeof expression !== "string") {
        logger.error("Ignored an invalid constexpr inline result event.");
        return;
      }
      const key = normalizedSourcePath(sourcePath);
      let sourceResults = inlineResults.get(key);
      if (!sourceResults) {
        sourceResults = new Map();
        inlineResults.set(key, sourceResults);
      }
      let resultsOnLine = sourceResults.get(line);
      if (!resultsOnLine) {
        resultsOnLine = new Map();
        sourceResults.set(line, resultsOnLine);
      }
      if (kind !== "folded") {
        for (const [resultKey, result] of resultsOnLine) {
          if (result.kind === "folded" &&
              (kind === "evaluation" || kind === "staticAssert" ||
               result.column === column || result.expression === expression)) {
            resultsOnLine.delete(resultKey);
          }
        }
      }
      resultsOnLine.set(`${kind}:${column}:${label}`, {
        column,
        value,
        kind,
        label,
        expression,
      });
      refreshDecorations();
    }),
    vscode.window.onDidChangeVisibleTextEditors(() => {
      refreshDecorations();
      refreshEvaluationRoots();
      traceState.refresh();
    }),
    vscode.workspace.onDidChangeConfiguration((event) => {
      if (event.affectsConfiguration("clang-constexpr.traceColorMetric") ||
          event.affectsConfiguration("clang-constexpr.traceStepGreenThreshold") ||
          event.affectsConfiguration("clang-constexpr.traceStepRedThreshold") ||
          event.affectsConfiguration("clang-constexpr.traceDepthGreenThreshold") ||
          event.affectsConfiguration("clang-constexpr.traceDepthRedThreshold") ||
          event.affectsConfiguration("clang-constexpr.traceCompileTimeGreenThreshold") ||
          event.affectsConfiguration("clang-constexpr.traceCompileTimeRedThreshold") ||
          event.affectsConfiguration("clang-constexpr.traceCostAggregation") ||
          event.affectsConfiguration("clang-constexpr.traceFoldRecallWeight")) {
        traceState.refresh();
      }
    }),
  );
}

function deactivate() {}

module.exports = { activate, deactivate };
