import { runTool } from "./tools.js";
import { SourceRevisions } from "../core/sourceRevisions.js";
import { normalizedSourcePath } from "../platform/paths.js";
import { object } from "../protocol/inspection.js";
import type { SourceRange } from "../protocol/types.js";
import type { TraceState } from "./views/traceView.js";

import * as vscode from "vscode";
import { ConstexprDisassemblyView } from "./views/disassemblyView.js";
import { ConstexprMemoryView } from "./views/memoryView.js";
import { LiveValues } from "./editor/liveValues.js";
import { FunctionBytecodeView } from "./views/bytecodeView.js";
import { EvaluationExplorer } from "./editor/evaluationExplorer.js";
import { applyEvaluationRootDecorations } from "./editor/decorations.js";
import { applyTraceDecorations, chooseAndOpenTrace, generateTrace } from "./views/traceView.js";
import { DEBUG_TYPE, ExtensionLogger, ConstexprDebugConfigurationProvider,
  ConstexprDebugAdapterDescriptorFactory, ConstexprDebugAdapterTrackerFactory,
  debugCurrentFile } from "./debug/session.js";

function activate(context: vscode.ExtensionContext) {
  const output = vscode.window.createOutputChannel("metadbg");
  const logger = new ExtensionLogger(output);
  const provider = new ConstexprDebugConfigurationProvider(logger);
  const factory = new ConstexprDebugAdapterDescriptorFactory(logger);
  const disassembly = new ConstexprDisassemblyView(context.extensionUri, logger);
  const memory = new ConstexprMemoryView(context.extensionUri, logger);
  const evaluations = new EvaluationExplorer(context, logger);
  const bytecode = new FunctionBytecodeView();
  const liveValues = new LiveValues(logger);
  const evaluationRootDecoration = vscode.window.createTextEditorDecorationType({
    backgroundColor: new vscode.ThemeColor("editor.wordHighlightStrongBackground"),
    border: "1px solid",
    borderColor: new vscode.ThemeColor("editor.wordHighlightStrongBorder"),
    rangeBehavior: vscode.DecorationRangeBehavior.ClosedClosed,
  });
  const evaluationRoots = new Map<string, SourceRange>();
  const refreshEvaluationRoots = () => applyEvaluationRootDecorations(
    vscode.window.visibleTextEditors,
    evaluationRoots,
    evaluationRootDecoration,
    vscode.debug.activeDebugSession?.id,
  );
  const trackerFactory = new ConstexprDebugAdapterTrackerFactory(
    logger,
    (session, root) => {
      if (root) evaluationRoots.set(session.id, root);
      else evaluationRoots.delete(session.id);
      refreshEvaluationRoots();
    },
    (session, stop) => { void memory.refresh(session, stop); bytecode.stopped(session, stop); disassembly.stopped(session, stop); liveValues.stopped(session, stop); evaluations.stopped(session, stop); },
    (session) => { memory.continued(session); bytecode.continued(session); disassembly.continued(session); liveValues.continued(session); evaluations.continued(session); },
    (session, capabilities) => memory.capabilities(session, capabilities),
  );
  const traceCostDecoration = vscode.window.createTextEditorDecorationType({
    rangeBehavior: vscode.DecorationRangeBehavior.ClosedClosed,
  });
  const traceState: TraceState = {
    constexprRevisions: new SourceRevisions(),
    ftimeRevisions: new SourceRevisions(),
    constexprAnalysis: undefined,
    constexprUri: undefined,
    ftimeAnalysis: undefined,
    ftimeUri: undefined,
    refresh: () => {},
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
    vscode.commands.registerCommand("clang-constexpr.showCoverage", () => runTool("coverage", logger)),
    vscode.commands.registerCommand("clang-constexpr.launchLLDB", () => runTool("lldb", logger)),
    output,
    disassembly,
    memory,
    evaluations,
    bytecode,
    liveValues,
    evaluationRootDecoration,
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
      evaluationRoots.delete(session.id);
      disassembly.reset(session);
      memory.reset(session);
      liveValues.started(session);
    }),
    vscode.debug.onDidTerminateDebugSession((session) => {
      if (session.type === DEBUG_TYPE) {
        disassembly.ended(session);
        memory.ended(session);
        bytecode.continued(session); disassembly.continued(session); liveValues.ended(session); evaluations.ended(session);
        evaluationRoots.delete(session.id);
        refreshEvaluationRoots();
      }
    }),
    vscode.debug.onDidReceiveDebugSessionCustomEvent((event) => {
      if (event.session.type !== DEBUG_TYPE) {
        return;
      }
      if (evaluations.event(event)) {
        if (event.event === "clangConstexpr/run" && object(event.body) && event.body.phase === "begin") {
          const session = event.session;
          memory.continued(session); bytecode.continued(session);
          liveValues.started(session, typeof event.body.runId === "string" ? event.body.runId : undefined); evaluations.continued(session);
          evaluationRoots.delete(session.id); refreshEvaluationRoots();
          disassembly.reset(session, typeof event.body.runId === "string" ? event.body.runId : undefined);
        } else if (event.event === "clangConstexpr/run" && object(event.body) && event.body.phase === "modified" && typeof event.body.runId === "string") {
          liveValues.invalidated(event.session, event.body.runId);
          void memory.invalidated(event.session, event.body.runId);
        }
        return;
      }
      if (event.event === "clangConstexpr/opcodes") {
        evaluations.opcodes(event.session, event.body);
        disassembly.append(event.session, event.body);
        return;
      }
    }),
    vscode.debug.onDidChangeActiveDebugSession((session) => { refreshEvaluationRoots(); evaluations.focused(session); }),
    vscode.window.onDidChangeVisibleTextEditors(() => {
      refreshEvaluationRoots();
      traceState.refresh();
    }),
    vscode.workspace.onDidChangeTextDocument((event) => {
      const file = normalizedSourcePath(event.document.uri.fsPath);
      traceState.constexprRevisions.changed(file); traceState.ftimeRevisions.changed(file);
      refreshEvaluationRoots(); traceState.refresh();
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

export { activate, deactivate };
